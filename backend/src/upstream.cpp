#include "upstream.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <curl/curl.h>
#include <zlib.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include "web_request.hpp"
#include "xml_parser.hpp"

namespace up366::collector {
namespace {

constexpr auto kCurrentUser = "https://user-api.up366.cn/client/user/currentuser";
constexpr auto kServiceTicket = "https://sso.up366.cn/v1/serviceTicket";
constexpr auto kLoginUrlPath = "/v2/tickets-v3";
constexpr auto kCurrentUserPath = "/client/user/currentuser";

std::string lowercase_ascii(std::string_view input) {
  std::string out(input);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string trim_trailing_slash(std::string_view origin) {
  while (!origin.empty() && origin.back() == '/') origin.remove_suffix(1);
  return std::string(origin);
}

std::string host_from_origin(std::string_view origin) {
  const auto scheme_end = origin.find("://");
  if (scheme_end != std::string_view::npos) origin.remove_prefix(scheme_end + 3);
  const auto path_start = origin.find('/');
  if (path_start != std::string_view::npos) origin = origin.substr(0, path_start);
  if (!origin.empty() && origin.front() == '[') {
    const auto bracket_end = origin.find(']');
    if (bracket_end != std::string_view::npos) return lowercase_ascii(origin.substr(1, bracket_end - 1));
  }
  const auto colon = origin.rfind(':');
  if (colon != std::string_view::npos) origin = origin.substr(0, colon);
  return lowercase_ascii(origin);
}

std::string random_hex(size_t byte_count, bool uppercase) {
  std::vector<unsigned char> bytes(byte_count);
  if (RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) != 1)
    throw UpstreamError(502, "无法初始化天学网登录请求，请稍后重试");
  const char* digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
  std::string out;
  out.reserve(byte_count * 2);
  for (unsigned char b : bytes) {
    out += digits[b >> 4];
    out += digits[b & 0x0f];
  }
  return out;
}

std::string gzip(const std::string& in) {
  z_stream z{};
  if (deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
    throw std::runtime_error("deflateInit2 failed");
  std::string out(deflateBound(&z, in.size()), '\0');
  z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.data()));
  z.avail_in = static_cast<uInt>(in.size());
  z.next_out = reinterpret_cast<Bytef*>(out.data());
  z.avail_out = static_cast<uInt>(out.size());
  const auto rc = deflate(&z, Z_FINISH);
  out.resize(z.total_out);
  deflateEnd(&z);
  if (rc != Z_STREAM_END) throw std::runtime_error("deflate failed");
  return out;
}

struct HttpResp {
  long status = 0;
  std::string body;
  CURLcode result = CURLE_OK;
};

size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* buf = static_cast<std::string*>(userdata);
  if (size * nmemb > 16 * 1024 * 1024 - buf->size()) return 0;
  buf->append(ptr, size * nmemb);
  return size * nmemb;
}

class CurlClient {
 public:
  CurlClient() {
    static const struct CurlRuntime {
      CurlRuntime() {
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
          throw std::runtime_error("curl_global_init failed");
      }
      ~CurlRuntime() { curl_global_cleanup(); }
    } runtime;
    curl_ = curl_easy_init();
    if (!curl_) throw std::runtime_error("curl_easy_init failed");
  }
  ~CurlClient() {
    if (curl_) curl_easy_cleanup(curl_);
  }
  CurlClient(const CurlClient&) = delete;
  CurlClient& operator=(const CurlClient&) = delete;

  HttpResp post_raw(const std::string& url,
                    const std::string& body,
                    const std::vector<std::string>& headers,
                    const std::string& cookie,
                    bool desktop_transport,
                    bool cookie_jar) {
    HttpResp r;
    curl_easy_reset(curl_);
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
#if defined(_WIN32) && defined(CURLSSLOPT_NATIVE_CA)
    curl_easy_setopt(curl_, CURLOPT_SSL_OPTIONS, CURLSSLOPT_NATIVE_CA);
    curl_easy_setopt(curl_, CURLOPT_CAINFO, static_cast<const char*>(nullptr));
#endif
    curl_easy_setopt(curl_, CURLOPT_ACCEPT_ENCODING, "");
    if (desktop_transport) configure_student_desktop_transport(curl_);
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline_ - std::chrono::steady_clock::now()).count();
    if (remaining <= 0) throw UpstreamError(504, "天学网请求超时，请稍后重试");
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT_MS, static_cast<long>(std::min(remaining, decltype(remaining){25000})));
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &r.body);
    if (!desktop_transport) {
      curl_easy_setopt(curl_, CURLOPT_USERAGENT,
                       "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
    }

    curl_easy_setopt(curl_, CURLOPT_COOKIE, cookie.c_str());
    if (cookie_jar) curl_easy_setopt(curl_, CURLOPT_COOKIEFILE, "");
    curl_easy_setopt(curl_, CURLOPT_POST, 1L);
    curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));

    struct curl_slist* hlist = nullptr;
    for (const auto& h : headers) hlist = curl_slist_append(hlist, h.c_str());
    if (hlist) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, hlist);

    r.result = curl_easy_perform(curl_);
    curl_slist_free_all(hlist);
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &r.status);
    return r;
  }

  HttpResp post_form(const std::string& url,
                     const std::string& body,
                     FormContext context,
                     const std::string& cookie,
                     const DesktopAuth* auth = nullptr,
                     bool gzip_json = false) {
    const std::string request_id = auth ? random_hex(16, false) : std::string{};
    auto headers = form_headers(context, auth, request_id);
    if (gzip_json) {
      // The correction submit takes a gzipped JSON body.
      headers[0] = "Content-Type: application/json;charset=UTF-8";
      headers.emplace_back("Content-Encoding: gzip");
    }
    return post_raw(url, gzip_json ? gzip(body) : body, headers, cookie,
                    context == FormContext::StudentDesktop, false);
  }

  HttpResp post_native_login(const std::string& url,
                             const std::string& body,
                             const DesktopAuth& auth) {
    return post_raw(url, body, native_login_headers(auth.client_id, random_hex(16, false)),
                    "", true, true);
  }

  std::string escape(const std::string& value) {
    char* encoded = curl_easy_escape(curl_, value.c_str(), static_cast<int>(value.size()));
    if (!encoded) throw std::runtime_error("curl_easy_escape failed");
    std::string result(encoded);
    curl_free(encoded);
    return result;
  }

  std::string take_student_cookie(std::string_view allowed_host = {}) {
    curl_slist* cookies = nullptr;
    const auto status = curl_easy_getinfo(curl_, CURLINFO_COOKIELIST, &cookies);
    const std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> list(cookies, curl_slist_free_all);
    if (status != CURLE_OK || curl_easy_setopt(curl_, CURLOPT_COOKIELIST, "ALL") != CURLE_OK)
      throw UpstreamError(502, "无法读取天学网登录会话");
    const std::string override_host = lowercase_ascii(allowed_host);
    std::vector<std::pair<std::string, std::string>> pairs;
    for (auto* item = list.get(); item; item = item->next) {
      std::istringstream row(item->data);
      std::string domain, subdomains, path, secure, expires, name, value;
      std::getline(row, domain, '\t');
      std::getline(row, subdomains, '\t');
      std::getline(row, path, '\t');
      std::getline(row, secure, '\t');
      std::getline(row, expires, '\t');
      std::getline(row, name, '\t');
      std::getline(row, value);
      constexpr std::string_view http_only = "#HttpOnly_";
      if (domain.starts_with(http_only)) domain.erase(0, http_only.size());
      domain = lowercase_ascii(domain);
      const bool domain_allowed = domain == ".up366.cn" || domain == "up366.cn" ||
                                  domain == "sso.up366.cn" ||
                                  (!override_host.empty() && domain == override_host);
      if (!domain_allowed || path != "/" || name.empty() || value.empty()) continue;
      if (name.find_first_of(";\r\n=") != std::string::npos ||
          value.find_first_of(";\r\n") != std::string::npos) continue;
      auto existing = std::find_if(pairs.begin(), pairs.end(),
                                   [&](const auto& pair) { return pair.first == name; });
      if (existing != pairs.end()) existing->second = std::move(value);
      else pairs.emplace_back(std::move(name), std::move(value));
    }
    std::string result;
    for (const auto& [name, value] : pairs) {
      if (!result.empty()) result += "; ";
      result += name + '=' + value;
    }
    return result;
  }

 private:
  CURL* curl_ = nullptr;
  const std::chrono::steady_clock::time_point deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(50);
};

const json& upstream_result(const json& response) {
  static const json empty = json::object();
  const auto result = response.find("result");
  return result != response.end() && result->is_object() ? *result : empty;
}

std::string text_field(const json& item, const char* key) {
  const auto it = item.find(key);
  return it != item.end() && it->is_string() ? it->get<std::string>() : "";
}

std::string service_ticket(CurlClient& client, const std::string& cookie, const std::string& service,
                           FormContext context, const json& upstream,
                           const DesktopAuth* auth = nullptr) {
  const auto& result = upstream_result(upstream);
  if (cookie.empty() || !result.contains("code") || (result["code"] != -21 && result["code"] != -22) ||
      !upstream.contains("data")) return {};
  const auto endpoint = text_field(upstream["data"], "serverTicketUrl");
  if (endpoint != kServiceTicket && endpoint != "http://sso.up366.cn/v1/serviceTicket") return {};

  const auto response = client.post_form(kServiceTicket, "service=" + client.escape(service), context, cookie, auth);
  if (response.result == CURLE_OPERATION_TIMEDOUT)
    throw UpstreamError(504, "天学网请求超时，请稍后重试");
  if (response.status == 429) throw UpstreamError(429, "天学网请求过于频繁，请稍后重试");
  if (response.result != CURLE_OK || response.status >= 500)
    throw UpstreamError(502, "天学网服务票据暂时不可用，请稍后重试");
  auto body = json::parse(response.body, nullptr, false);
  if (response.status != 200 || !body.contains("data")) return {};
  return text_field(body["data"], "serverTicket");
}

bool is_auth_failure(const HttpResp& resp, const json& j) {
  if (resp.status == 401 || resp.status == 403 || (resp.status >= 300 && resp.status < 400)) return true;
  const auto& result = upstream_result(j);
  if (!result.contains("code") || !result["code"].is_number_integer()) return false;
  int code = result["code"].get<int>();
  if (code == -21 || code == -22 || code == -23 || code == -25 ||
      code == 401 || code == 403 || code == 10001 || code == 10002) return true;
  if (!result.contains("msg") || !result["msg"].is_string()) return false;
  std::string msg = result["msg"].get<std::string>();
  if (msg.find("登录") != std::string::npos || msg.find("登陆") != std::string::npos ||
      msg.find("login") != std::string::npos ||
      msg.find("auth") != std::string::npos || msg.find("captcha") != std::string::npos ||
      msg.find("验证") != std::string::npos) {
    return code != 0;
  }
  return false;
}

json post(CurlClient& client, const std::string& cookie, const std::string& url,
          const std::string& form, FormContext context, const std::string& error,
          json::value_t data_type = json::value_t::object,
          const DesktopAuth* auth = nullptr, bool gzip_json = false) {
  auto response = client.post_form(url, form, context, cookie, auth, gzip_json);
  auto body = json::parse(response.body, nullptr, false);
  if (response.result == CURLE_OK && response.status == 200) {
    const auto ticket = service_ticket(client, cookie, url, context, body, auth);
    if (!ticket.empty()) {
      response = client.post_form(url + (url.find('?') == std::string::npos ? "?" : "&") +
          "ticket=" + client.escape(ticket), form, context, cookie, auth, gzip_json);
      body = json::parse(response.body, nullptr, false);
    }
  }
  if (is_auth_failure(response, body))
    throw UpstreamError(424, "天学网会话已失效，请重新登录天学网");
  if (response.status == 429)
    throw UpstreamError(429, "天学网请求过于频繁，请稍后重试");
  const auto& result = upstream_result(body);
  if (response.result != CURLE_OK || response.status != 200 || !result.contains("code") ||
      result["code"] != 0 || !body.contains("data") ||
      (data_type != json::value_t::discarded && body["data"].type() != data_type))
    throw UpstreamError(502, error);
  return body;
}

int64_t integer_field(const json& item, const char* key) {
  const auto it = item.find(key);
  return it != item.end() && it->is_number_integer() ? it->get<int64_t>() : 0;
}

void require_list(const json& data, const char* key) {
  if (!data.contains(key) || !data[key].is_array())
    throw UpstreamError(502, "天学网返回的列表格式有误");
}

std::string id_field(const json& item, const char* key) {
  if (auto id = text_field(item, key); !id.empty()) return id;
  const auto id = integer_field(item, key);
  return id > 0 ? std::to_string(id) : "";
}

std::string date_param(int64_t timestamp, std::chrono::days padding) {
  using namespace std::chrono;
  const auto seconds_since_epoch = timestamp >= 1'000'000'000'000 ? timestamp / 1000 : timestamp;
  // The student portal's calendar uses China Standard Time (UTC+8).
  const year_month_day date{floor<days>(sys_seconds{seconds{seconds_since_epoch}} + hours{8}) + padding};
  std::ostringstream formatted;
  formatted << std::setfill('0') << std::setw(4) << int(date.year()) << '-'
            << std::setw(2) << unsigned(date.month()) << '-' << std::setw(2) << unsigned(date.day());
  return formatted.str();
}

int64_t identify(CurlClient& client, const std::string& cookie) {
  const auto user = post(client, cookie, kCurrentUser, "", FormContext::StudentDesktop, "无法确认天学网会话");
  const auto uid = integer_field(user["data"], "uid");
  if (uid <= 0) throw UpstreamError(424, "无法识别天学网学生账号，请检查 Cookie");
  return uid;
}

std::string md5_hex(const std::string& value) {
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int size = 0;
  if (EVP_Digest(value.data(), value.size(), digest, &size, EVP_md5(), nullptr) != 1)
    throw UpstreamError(502, "无法提交天学网密码，请稍后重试");
  constexpr auto hex = "0123456789abcdef";
  std::string result;
  result.reserve(size * 2);
  for (unsigned int i = 0; i < size; ++i) {
    result += hex[digest[i] >> 4];
    result += hex[digest[i] & 15];
  }
  return result;
}

json login_response(const HttpResp& response) {
  if (response.result == CURLE_OPERATION_TIMEDOUT)
    throw UpstreamError(504, "天学网登录超时，请稍后重试");
  if (response.status == 429) throw UpstreamError(429, "天学网请求过于频繁，请稍后重试");
  auto body = json::parse(response.body, nullptr, false);
  if (response.result != CURLE_OK || response.status != 200 || !upstream_result(body).contains("code") ||
      !upstream_result(body)["code"].is_number_integer())
    throw UpstreamError(502, "天学网登录服务暂时不可用，请稍后重试");
  return body;
}

void verify(CurlClient& client, const StudentSession& session) {
  if (identify(client, session.cookie) != session.uid)
    throw UpstreamError(424, "天学网会话与绑定账号不一致，请更新 Cookie");
}

json finished(CurlClient& client, const std::string& cookie, int64_t course_id) {
  const auto response = post(client, cookie, "https://studytask-api.up366.cn/client/student/all/course/finish/job/v2",
                             "courseId=" + std::to_string(course_id) + "&version=",
                             FormContext::StudentDesktop, "读取天学网作业列表失败");
  require_list(response["data"], "finishedList");
  return response["data"]["finishedList"];
}

constexpr auto kCorrectionApi = "https://error-notebook-api.up366.cn/client/personalmistake/correction/";

// Letters of a choice answer in order, or a blank's text with case and spacing evened out.
std::string normalized(const std::string& text, bool choice) {
  std::string out;
  for (unsigned char c : text) {
    if (choice) {
      if (std::isalpha(c)) out += static_cast<char>(std::toupper(c));
    } else if (std::isspace(c)) {
      if (!out.empty() && out.back() != ' ') out += ' ';
    } else {
      out += static_cast<char>(std::tolower(c));
    }
  }
  if (choice) std::sort(out.begin(), out.end());
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string cdata(const std::string& text) {
  std::string out = "<![CDATA[";
  for (size_t at = 0;;) {
    const auto end = text.find("]]>", at);
    out += text.substr(at, end == std::string::npos ? end : end - at);
    if (end == std::string::npos) break;
    out += "]]]]><![CDATA[>";
    at = end + 3;
  }
  return out + "]]>";
}

std::string mark_data(const std::string& id, double score, bool right, const std::string* answer) {
  std::ostringstream xml;
  xml << "<mark_data id=\"" << id << "\"><score>" << score << "</score><result>" << (right ? 1 : 2)
      << "</result><teacher_marked>0</teacher_marked>";
  if (answer) xml << "<user_answer>" << cdata(*answer) << "</user_answer>";
  xml << "</mark_data>";
  return xml.str();
}

bool matches_course(const json& item, const std::string& course) {
  const auto item_course = id_field(item, "courseId");
  return item_course.empty() || item_course == course;
}

} // namespace

int64_t current_student_uid(const std::string& cookie) {
  CurlClient client;
  return identify(client, cookie);
}

StudentSession login_student(const std::string& username, const std::string& password,
                             const DesktopEndpoints& endpoints) {
  CurlClient client;
  const std::string sso_origin = trim_trailing_slash(endpoints.sso_origin);
  const std::string user_origin = trim_trailing_slash(endpoints.user_origin);
  if (sso_origin.empty() || user_origin.empty())
    throw UpstreamError(500, "天学网登录地址配置无效");

  DesktopAuth auth{random_hex(16, true), ""};
  const auto timestamp = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count());

  // Match the Windows PC client's native /v2/tickets-v3 login protocol.
  // The site's own local account passwords use Argon2.
  const auto proof = desktop_login_password_hash(password, md5_hex);
  const auto ut = desktop_login_ut(username, proof, timestamp, md5_hex);
  const auto form = "username=" + client.escape(username) + "&password=" + proof + "&ut=" + ut;
  const auto login = login_response(client.post_native_login(sso_origin + kLoginUrlPath, form, auth));
  const auto code = upstream_result(login)["code"].get<int>();
  if (code == -27) throw UpstreamError(401, "天学网账号或密码有误");
  if (code == -29 || code == -31) throw UpstreamError(429, "天学网限制了登录次数，请稍后重试");
  if (code != 0 && code != -26)
    throw UpstreamError(422, "天学网拒绝了登录，请稍后重试");

  const auto data_it = login.find("data");
  if (data_it == login.end() || !data_it->is_object())
    throw UpstreamError(502, "天学网未返回可用的登录票据");
  auth.tgt = text_field(*data_it, "tgt");
  if (auth.tgt.empty()) throw UpstreamError(502, "天学网未返回可用的登录票据");
  if (const auto utype_it = data_it->find("uType");
      utype_it != data_it->end() && utype_it->is_number_integer() && utype_it->get<int64_t>() != 102)
    throw UpstreamError(403, "请使用天学网学生账号登录");

  auto cookie = client.take_student_cookie(host_from_origin(sso_origin));
  if (cookie.empty()) throw UpstreamError(502, "天学网未返回可用的登录会话");
  const auto user = post(client, cookie, user_origin + kCurrentUserPath, "",
                         FormContext::StudentDesktop, "无法确认天学网学生身份",
                         json::value_t::object, &auth);
  const auto uid = integer_field(user["data"], "uid");
  const auto user_type = user["data"].contains("utype")
      ? integer_field(user["data"], "utype")
      : integer_field(user["data"], "uType");
  if (user_type != 102 || uid <= 0)
    throw UpstreamError(403, "请使用天学网学生账号登录");
  return {uid, std::move(cookie)};
}

json list_courses(const StudentSession& session) {
  CurlClient client;
  verify(client, session);
  const auto response = post(client, session.cookie, "https://course-api.up366.cn/client/course/list-of-student/v2",
                             "status=1&pager.pageSize=999", FormContext::StudentDesktop, "读取天学网课程失败");
  require_list(response["data"], "list");
  json items = json::array();
  std::unordered_set<int64_t> seen;
  for (const auto& item : response["data"]["list"]) {
    const auto id = integer_field(item, "courseId");
    if (id <= 0 || !seen.insert(id).second) continue;
    const auto name = text_field(item, "courseName");
    items.push_back({{"id", id}, {"name", name.empty() ? "课程 " + std::to_string(id) : name}});
  }
  return {{"items", std::move(items)}};
}

json list_assignments(const StudentSession& session, int64_t course_id, int limit, int offset) {
  CurlClient client;
  verify(client, session);
  struct Assignment {
    std::string id;
    std::string title;
    int64_t study_date;
  };
  std::vector<Assignment> assignments;
  std::unordered_set<std::string> seen;
  const auto course_param = std::to_string(course_id);
  for (const auto& item : finished(client, session.cookie, course_id)) {
    if (!matches_course(item, course_param)) continue;
    auto id = id_field(item, "studyTaskId");
    if (id.empty() || !seen.insert(id).second) continue;
    auto title = text_field(item, "studyTaskName");
    if (title.empty()) title = text_field(item, "jobName");
    if (title.empty()) title = text_field(item, "title");
    assignments.push_back({std::move(id), std::move(title), integer_field(item, "studyDate")});
  }
  std::sort(assignments.begin(), assignments.end(), [](const Assignment& a, const Assignment& b) {
    if (a.study_date != b.study_date) return a.study_date > b.study_date;
    return a.id < b.id;
  });

  const auto start = std::min(static_cast<size_t>(offset), assignments.size());
  const auto end = std::min(start + static_cast<size_t>(limit), assignments.size());
  int64_t earliest = 0, latest = 0;
  for (size_t i = start; i < end; ++i) {
    const auto& task = assignments[i];
    if (!task.title.empty() || task.study_date <= 0) continue;
    if (!earliest || task.study_date < earliest) earliest = task.study_date;
    latest = std::max(latest, task.study_date);
  }

  std::unordered_map<std::string, std::string> titles;
  if (earliest) {
    // Completion dates can differ from the dates used in the course catalog.
    constexpr auto padding = std::chrono::days{7};
    const auto catalog = post(client, session.cookie, "https://studytask-api.up366.cn/client/student/all/course/range/job",
                              "beginTime=" + date_param(earliest, -padding) +
                                  "&endTime=" + date_param(latest, padding) + "&courseId=" + course_param,
                              FormContext::StudentDesktop, "读取天学网作业标题失败", json::value_t::array);
    for (const auto& item : catalog["data"]) {
      auto id = id_field(item, "jobId");
      auto title = text_field(item, "jobName");
      if (!id.empty() && !title.empty()) titles.try_emplace(std::move(id), std::move(title));
    }
  }

  json items = json::array();
  for (size_t i = start; i < end; ++i) {
    const auto& task = assignments[i];
    auto title = task.title;
    if (title.empty()) {
      const auto match = titles.find(task.id);
      title = match != titles.end() ? match->second : "未命名作业";
    }
    items.push_back({{"id", task.id}, {"title", std::move(title)}, {"studyDate", task.study_date}});
  }
  return {{"items", std::move(items)}, {"total", assignments.size()}};
}

json fetch_assignment(const StudentSession& session, int64_t course_id, const std::string& task_id) {
  CurlClient client;
  verify(client, session);
  const auto course = std::to_string(course_id);
  const auto tasks = finished(client, session.cookie, course_id);
  if (std::none_of(tasks.begin(), tasks.end(), [&](const auto& item) {
        return matches_course(item, course) && id_field(item, "studyTaskId") == task_id;
      }))
    throw UpstreamError(404, "当前天学网账号没有这份已完成作业");

  const auto query = "courseId=" + course + "&studyTaskId=" + client.escape(task_id);
  const auto form = query + "&uid=" + std::to_string(session.uid) + "&batchId=&resetQuestionNo2=0";
  const auto report = post(client, session.cookie, "https://user-report-api.up366.cn/client/user/study-task/task-test/report-v2",
                           form, FormContext::ReportWeb, "拉取天学网作业详情失败");
  auto payload = parse_report_v2(report, task_id, "",
      "https://report1.up366.cn/#/report1-html/studytask-student-general-pc?" + query);
  if (!payload) throw UpstreamError(422, "这份作业没有可导入的结构化试卷");
  return std::move(*payload);
}

json draw_correction(const StudentSession& session, int count) {
  CurlClient client;
  verify(client, session);
  const auto drawn = post(client, session.cookie, std::string(kCorrectionApi) + "draw",
                          "studentId=" + std::to_string(session.uid) + "&questionCount=" + std::to_string(count),
                          FormContext::StudentDesktop, "抽取天学网错题失败", json::value_t::discarded);
  const auto& data = drawn["data"];
  const auto batch = data.is_object() ? text_field(data, "batchId") : "";
  if (batch.empty()) return nullptr;  // nothing left to correct
  const auto paper = text_field(data, "paperData"), answers = text_field(data, "answerData");
  return {{"batchId", batch}, {"paperData", paper}, {"answerData", answers},
          {"questions", parse_correction_paper(paper, answers)}};
}

json submit_correction(const StudentSession& session, const json& drawn, const json& answers, int64_t seconds) {
  // Marks each answer against the standard one and sends it the way the PC client's 错题订正 page does.
  std::string marks = "<elements>", given_xml = "<elements>";
  json rows = json::array(), results = json::array();
  double total = 0;
  for (const auto& q : drawn["questions"]) {
    const auto id = q["id"].get<std::string>(), type = q["type"].get<std::string>();
    if (id.find_first_of("\"<>&") != std::string::npos) continue;
    const bool choice = type == "1" || type == "2";
    const auto it = answers.find(id);
    const auto mine = [&](size_t i) {
      return it != answers.end() && it->is_array() && i < it->size() && (*it)[i].is_string()
          ? (*it)[i].get<std::string>() : std::string{};
    };
    const double full = q["score"].get<double>();
    double got = 0;
    bool all_right = true;
    std::string key_text;
    json blanks = json::array();
    marks += "<element id=\"" + id + "\">";
    given_xml += "<element id=\"" + id + "\"><answers>";
    if (choice) {
      const auto user = normalized(mine(0), true);
      key_text = q["answers"][0]["text"].get<std::string>();
      all_right = !user.empty() && user == normalized(key_text, true);
      got = all_right ? full : 0;
      marks += mark_data("1", got, all_right, nullptr);
      given_xml += user;
    } else {
      size_t i = 0;
      for (const auto& key : q["answers"]) {
        const auto blank = key["id"].get<std::string>(), user = mine(i++), text = key["text"].get<std::string>();
        if (blank.find_first_of("\"<>&") != std::string::npos) continue;
        const bool right = !user.empty() && normalized(user, false) == normalized(text, false);
        const double score = right ? key["score"].get<double>() : 0;
        all_right = all_right && right;
        got += score;
        key_text += (key_text.empty() ? "" : "；") + text;
        marks += mark_data(blank, score, right, &user);
        given_xml += "<answer id=\"" + blank + "\">" + cdata(user) + "</answer>";
        blanks.push_back({{"elementId", id + "-" + blank}, {"elementType", 2},
                          {"elementAttr", {{"question_id", id}, {"question_type", std::stoi(type)},
                                           {"order", std::atoi(blank.c_str())}, {"user_score", score},
                                           {"user_answer", user}, {"timestamp", 0}, {"answer", text},
                                           {"score", key["score"]}, {"result", right ? 1 : 2}}}});
      }
    }
    marks += "</element>";
    given_xml += "</answers></element>";
    total += got;
    rows.push_back({{"elementId", id}, {"elementType", 1},
                    {"elementAttr", {{"question_id", id}, {"question_type", std::stoi(type)}, {"order", 1},
                                     {"user_score", got}, {"user_answer", choice ? normalized(mine(0), true) : ""},
                                     {"answer", ""}, {"score", full}, {"result", all_right ? 1 : 2},
                                     {"timestamp", 0}, {"record_url", ""}, {"duration", 0}, {"wrongnote_flag", 1},
                                     {"recForm", 1}, {"comment", ""}, {"comment_ai", ""}, {"pic_url", ""},
                                     {"ocrTids", ""}, {"tScore", nullptr}}}});
    for (auto& blank : blanks) rows.push_back(std::move(blank));
    results.push_back({{"id", id}, {"right", all_right}, {"answer", key_text}});
  }
  if (results.empty()) throw UpstreamError(422, "这批错题没有可提交的选择题或填空题");
  marks += "</elements>";
  given_xml += "</elements>";

  CurlClient client;
  verify(client, session);
  const auto batch = drawn["batchId"].get<std::string>();
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  const json task = {
      {"uid", std::to_string(session.uid)}, {"killStudyTask", 0}, {"batchId", batch}, {"bookId", ""},
      {"studyTaskId", ""}, {"courseId", -1}, {"taskId", ""}, {"chapterId", ""}, {"paperId", ""},
      {"bookType", nullptr}, {"seconds", std::max<int64_t>(seconds, 1)}, {"percent", 100}, {"score", total},
      {"testId", batch},
      {"extendParams", {{"batchId", batch}, {"paperDataXml", drawn["paperData"]},
                        {"answerDataXml", drawn["answerData"]},
                        {"xmlResult", {{"answerdata", given_xml}, {"markdatao", marks}}}}},
      {"taskNo", 1}, {"qstJson", std::move(rows)}, {"deviceType", ""}, {"clientId", random_hex(16, true)},
      {"studyDate", now}, {"wrongnoteFlag", "PRODUCT"}};
  const auto tasks = json::array({task}).dump();
  const auto r = md5_hex(std::to_string(now));
  const auto ut = r.substr(0, 10) + md5_hex(md5_hex(tasks) + "submitTaskToken-pc-987654" + r) + r.substr(10);
  post(client, session.cookie, "https://study-api.up366.cn/client/task/score/gzip/submit",
       json{{"tasksJson", tasks}, {"ut", ut}, {"submitType", 11}}.dump(), FormContext::StudentDesktop,
       "提交天学网订正失败", json::value_t::discarded, nullptr, true);
  // Read the batch back: 1 means still marking, 2 means marked.
  const auto status = post(client, session.cookie, std::string(kCorrectionApi) + "status",
                           "batchId=" + client.escape(batch) + "&uid=" + std::to_string(session.uid),
                           FormContext::StudentDesktop, "读取天学网订正结果失败", json::value_t::discarded);
  return {{"results", std::move(results)},
          {"status", status["data"].is_object() ? integer_field(status["data"], "status") : 0}};
}

} // namespace up366::collector
