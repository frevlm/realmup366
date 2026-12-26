#include "upstream.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <curl/curl.h>
#include <openssl/evp.h>

#include "xml_parser.hpp"

namespace up366::collector {
namespace {

constexpr auto kStudentOrigin = "https://student.up366.cn";
constexpr auto kCurrentUser = "https://user-api.up366.cn/client/user/currentuser";
constexpr auto kServiceTicket = "https://sso.up366.cn/v1/serviceTicket";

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

  HttpResp post_form(const std::string& url,
                     const std::string& body,
                     const std::string& origin,
                     const std::string& cookie, bool native_login = false) {
    HttpResp r;
    curl_easy_reset(curl_);
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
#if defined(_WIN32) && defined(CURLSSLOPT_NATIVE_CA)
    curl_easy_setopt(curl_, CURLOPT_SSL_OPTIONS, CURLSSLOPT_NATIVE_CA);
    curl_easy_setopt(curl_, CURLOPT_CAINFO, static_cast<const char*>(nullptr));
#endif
    curl_easy_setopt(curl_, CURLOPT_ACCEPT_ENCODING, "");
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline_ - std::chrono::steady_clock::now()).count();
    if (remaining <= 0) throw UpstreamError(504, "天学网请求超时，请稍后重试");
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT_MS, static_cast<long>(std::min(remaining, decltype(remaining){25000})));
    curl_easy_setopt(curl_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(curl_, CURLOPT_USERAGENT,
                     "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");

    curl_easy_setopt(curl_, CURLOPT_COOKIE, cookie.c_str());
    if (native_login) curl_easy_setopt(curl_, CURLOPT_COOKIEFILE, "");
    curl_easy_setopt(curl_, CURLOPT_POST, 1L);
    curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));

    struct curl_slist* hlist = nullptr;
    std::vector<std::string> headers = {
        "Content-Type: application/x-www-form-urlencoded; charset=UTF-8",
        "X-Requested-With: XMLHttpRequest",
        "Accept: application/json, text/plain, */*",
        "Origin: " + origin,
        "Referer: " + origin + "/",
    };
    if (url.starts_with("https://sso.up366.cn/") || url.starts_with("https://user-api.up366.cn/"))
      headers.emplace_back("Custom-Agent: student-web-6.12.1");
    for (const auto& h : headers) hlist = curl_slist_append(hlist, h.c_str());
    if (hlist) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, hlist);

    r.result = curl_easy_perform(curl_);
    curl_slist_free_all(hlist);
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &r.status);
    return r;
  }

  std::string escape(const std::string& value) {
    char* encoded = curl_easy_escape(curl_, value.c_str(), static_cast<int>(value.size()));
    if (!encoded) throw std::runtime_error("curl_easy_escape failed");
    std::string result(encoded);
    curl_free(encoded);
    return result;
  }

  std::string take_student_cookie() {
    curl_slist* cookies = nullptr;
    const auto status = curl_easy_getinfo(curl_, CURLINFO_COOKIELIST, &cookies);
    const std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> list(cookies, curl_slist_free_all);
    if (status != CURLE_OK || curl_easy_setopt(curl_, CURLOPT_COOKIELIST, "ALL") != CURLE_OK)
      throw UpstreamError(502, "无法读取天学网登录会话");
    std::string result;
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
      if ((domain != ".up366.cn" && domain != "up366.cn") || subdomains != "TRUE" || path != "/" ||
          name.empty() || value.empty()) continue;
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
                           const std::string& origin, const json& upstream) {
  const auto& result = upstream_result(upstream);
  if (cookie.empty() || !result.contains("code") || (result["code"] != -21 && result["code"] != -22) ||
      !upstream.contains("data")) return {};
  const auto endpoint = text_field(upstream["data"], "serverTicketUrl");
  if (endpoint != kServiceTicket && endpoint != "http://sso.up366.cn/v1/serviceTicket") return {};

  const auto response = client.post_form(kServiceTicket, "service=" + client.escape(service), origin, cookie);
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
          const std::string& form, const std::string& origin, const std::string& error,
          json::value_t data_type = json::value_t::object) {
  auto response = client.post_form(url, form, origin, cookie);
  auto body = json::parse(response.body, nullptr, false);
  if (response.result == CURLE_OK && response.status == 200) {
    const auto ticket = service_ticket(client, cookie, url, origin, body);
    if (!ticket.empty()) {
      response = client.post_form(url + (url.find('?') == std::string::npos ? "?" : "&") +
          "ticket=" + client.escape(ticket), form, origin, cookie);
      body = json::parse(response.body, nullptr, false);
    }
  }
  if (is_auth_failure(response, body))
    throw UpstreamError(424, "天学网会话已失效，请重新登录天学网");
  if (response.status == 429)
    throw UpstreamError(429, "天学网请求过于频繁，请稍后重试");
  const auto& result = upstream_result(body);
  if (response.result != CURLE_OK || response.status != 200 || !result.contains("code") ||
      result["code"] != 0 || !body.contains("data") || body["data"].type() != data_type)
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
  const auto user = post(client, cookie, kCurrentUser, "", kStudentOrigin, "无法确认天学网会话");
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
                             "https://student.up366.cn", "读取天学网作业列表失败");
  require_list(response["data"], "finishedList");
  return response["data"]["finishedList"];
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
                             const std::string& captcha_token) {
  CurlClient client;
  const auto timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  const auto prepared = login_response(client.post_form("https://sso.up366.cn/v1/tickets/restlogout",
      "randomKey=" + std::to_string(timestamp), kStudentOrigin, "", true));
  if (upstream_result(prepared)["code"] != 0)
    throw UpstreamError(502, "无法初始化天学网登录，请稍后重试");

  // Match the student portal's wire format. The site's local passwords use Argon2.
  const auto proof = md5_hex(md5_hex(password) + "fa&s*l%$k!fq$k!ld@fjlk");
  const auto form = "username=" + client.escape(username) + "&password=" + proof +
      "&token=" + client.escape(captcha_token);
  const auto login = login_response(client.post_form("https://sso.up366.cn/v2/tickets-v3",
      form, kStudentOrigin, "", true));
  const auto code = upstream_result(login)["code"].get<int>();
  if (code == -27) throw UpstreamError(401, "天学网账号或密码有误");
  if (code == -29 || code == -31) throw UpstreamError(429, "天学网限制了登录次数，请稍后重试");
  if (code != 0 && code != -26)
    throw UpstreamError(422, "天学网拒绝了登录，请重新完成滑块验证后重试");

  auto cookie = client.take_student_cookie();
  if (cookie.empty()) throw UpstreamError(502, "天学网未返回可用的登录会话");
  const auto user = post(client, cookie, kCurrentUser, "", kStudentOrigin, "无法确认天学网学生身份");
  const auto uid = integer_field(user["data"], "uid");
  if (integer_field(user["data"], "utype") != 102 || uid <= 0)
    throw UpstreamError(403, "请使用天学网学生账号登录");
  return {uid, std::move(cookie)};
}

json list_courses(const StudentSession& session) {
  CurlClient client;
  verify(client, session);
  const auto response = post(client, session.cookie, "https://course-api.up366.cn/client/course/list-of-student/v2",
                             "status=1&pager.pageSize=999", "https://student.up366.cn", "读取天学网课程失败");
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
                              "courseId=" + course_param + "&beginTime=" + date_param(earliest, -padding) +
                                  "&endTime=" + date_param(latest, padding),
                              "https://student.up366.cn", "读取天学网作业标题失败", json::value_t::array);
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
                           form, "https://report1.up366.cn", "拉取天学网作业详情失败");
  auto payload = parse_report_v2(report, task_id, "",
      "https://report1.up366.cn/#/report1-html/studytask-student-general-pc?" + query);
  if (!payload) throw UpstreamError(422, "这份作业没有可导入的结构化试卷");
  return std::move(*payload);
}

} // namespace up366::collector
