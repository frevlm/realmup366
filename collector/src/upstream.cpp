#include "upstream.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <curl/curl.h>

#include "xml_parser.hpp"

namespace up366::collector {
namespace {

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
                     const std::string& cookie) {
    HttpResp r;
    curl_easy_reset(curl_);
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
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
    curl_easy_setopt(curl_, CURLOPT_POST, 1L);
    curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));

    struct curl_slist* hlist = nullptr;
    const std::vector<std::string> headers = {
        "Content-Type: application/x-www-form-urlencoded; charset=UTF-8",
        "X-Requested-With: XMLHttpRequest",
        "Accept: application/json, text/plain, */*",
        "Origin: " + origin,
        "Referer: " + origin + "/",
    };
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

 private:
  CURL* curl_ = nullptr;
  const std::chrono::steady_clock::time_point deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(50);
};

const json& upstream_result(const json& response) {
  static const json empty = json::object();
  const auto result = response.find("result");
  return result != response.end() && result->is_object() ? *result : empty;
}

bool is_auth_failure(const HttpResp& resp, const json& j) {
  if (resp.status == 401 || resp.status == 403 || (resp.status >= 300 && resp.status < 400)) return true;
  const auto& result = upstream_result(j);
  if (!result.contains("code") || !result["code"].is_number_integer()) return false;
  int code = result["code"].get<int>();
  if (code == -21 || code == 401 || code == 403 || code == 10001 || code == 10002) return true;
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
  const auto response = client.post_form(url, form, origin, cookie);
  auto body = json::parse(response.body, nullptr, false);
  if (is_auth_failure(response, body))
    throw UpstreamError(424, "天学网会话已失效，请更新绑定的 Cookie");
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

std::string text_field(const json& item, const char* key) {
  const auto it = item.find(key);
  return it != item.end() && it->is_string() ? it->get<std::string>() : "";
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
  const auto user = post(client, cookie, "https://user-api.up366.cn/client/user/currentuser", "",
                         "https://student.up366.cn", "无法确认天学网会话");
  const auto uid = integer_field(user["data"], "uid");
  if (uid <= 0) throw UpstreamError(424, "无法识别天学网学生账号，请检查 Cookie");
  return uid;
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
