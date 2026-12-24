#include "upstream.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/stat.h>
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
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 25L);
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
};

const json& upstream_result(const json& response) {
  static const json empty = json::object();
  const auto result = response.find("result");
  return result != response.end() && result->is_object() ? *result : empty;
}

bool is_auth_failure(const HttpResp& resp, const json& j) {
  if (resp.status == 401 || resp.status == 403) return true;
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

std::string load_cookie(const std::string& path) {
  struct stat st{};
  if (stat(path.c_str(), &st) != 0)
    throw up366::collector::UpstreamError(503, "请先在服务器配置天学网会话");
  if ((st.st_mode & 0077) != 0)
    std::cerr << "[up366-collector] WARN: session file permissions should be 0600: " << path << '\n';
  std::ifstream ifs(path);
  if (!ifs) throw up366::collector::UpstreamError(503, "无法读取天学网会话文件");
  std::ostringstream os; os << ifs.rdbuf();
  json cfg = json::parse(os.str(), nullptr, false);
  if (!cfg.is_object() || !cfg.contains("cookie") || !cfg["cookie"].is_string())
    throw up366::collector::UpstreamError(503, "天学网会话文件格式有误");
  std::string cookie = cfg["cookie"].get<std::string>();
  if (cookie.empty() || cookie.find_first_of("\r\n") != std::string::npos)
    throw up366::collector::UpstreamError(503, "天学网会话文件格式有误");
  return cookie;
}

json post(CurlClient& client, const std::string& cookie, const std::string& url,
          const std::string& form, const std::string& origin, const std::string& error) {
  const auto response = client.post_form(url, form, origin, cookie);
  auto body = json::parse(response.body, nullptr, false);
  if (is_auth_failure(response, body))
    throw UpstreamError(503, "天学网会话已失效，请更新服务器上的 session.json");
  if (response.status == 429)
    throw UpstreamError(429, "天学网请求过于频繁，请稍后重试");
  const auto& result = upstream_result(body);
  if (response.result != CURLE_OK || response.status != 200 || !result.contains("code") ||
      result["code"] != 0 || !body.contains("data") || !body["data"].is_object())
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

} // namespace

json list_courses(const std::string& session_file) {
  const auto cookie = load_cookie(session_file);
  CurlClient client;
  const auto response = post(client, cookie, "https://course-api.up366.cn/client/course/list-of-student/v2",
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

json list_assignments(const std::string& session_file, int64_t course_id, int limit, int offset) {
  const auto cookie = load_cookie(session_file);
  CurlClient client;
  const auto response = post(client, cookie, "https://studytask-api.up366.cn/client/student/all/course/finish/job/v2",
                             "courseId=" + std::to_string(course_id) + "&version=",
                             "https://student.up366.cn", "读取天学网作业列表失败");
  require_list(response["data"], "finishedList");
  struct Assignment {
    std::string id;
    std::string title;
    int64_t study_date;
  };
  std::vector<Assignment> assignments;
  std::unordered_set<std::string> seen;
  for (const auto& item : response["data"]["finishedList"]) {
    auto id = text_field(item, "studyTaskId");
    const auto numeric_id = integer_field(item, "studyTaskId");
    if (id.empty() && numeric_id > 0) id = std::to_string(numeric_id);
    if (id.empty() || !seen.insert(id).second) continue;
    auto title = text_field(item, "studyTaskName");
    if (title.empty()) title = text_field(item, "jobName");
    if (title.empty()) title = text_field(item, "title");
    if (title.empty()) title = "作业 " + id;
    assignments.push_back({std::move(id), std::move(title), integer_field(item, "studyDate")});
  }
  std::sort(assignments.begin(), assignments.end(), [](const Assignment& a, const Assignment& b) {
    if (a.study_date != b.study_date) return a.study_date > b.study_date;
    return a.id < b.id;
  });

  json items = json::array();
  for (size_t i = static_cast<size_t>(offset); i < assignments.size() && items.size() < static_cast<size_t>(limit); ++i) {
    const auto& task = assignments[i];
    items.push_back({{"id", task.id}, {"title", task.title}, {"studyDate", task.study_date}});
  }
  return {{"items", std::move(items)}, {"total", assignments.size()}};
}

json fetch_assignment(const std::string& session_file, int64_t course_id, const std::string& task_id) {
  const auto cookie = load_cookie(session_file);
  CurlClient client;
  const auto user = post(client, cookie, "https://user-api.up366.cn/client/user/currentuser", "",
                         "https://student.up366.cn", "无法确认天学网会话");
  const auto uid = integer_field(user["data"], "uid");
  if (uid <= 0) throw UpstreamError(502, "无法确认天学网会话");

  const auto query = "courseId=" + std::to_string(course_id) + "&studyTaskId=" + client.escape(task_id);
  const auto form = query + "&uid=" + std::to_string(uid) + "&batchId=&resetQuestionNo2=0";
  const auto report = post(client, cookie, "https://user-report-api.up366.cn/client/user/study-task/task-test/report-v2",
                           form, "https://report1.up366.cn", "拉取天学网作业详情失败");
  auto payload = parse_report_v2(report, task_id, "作业 " + task_id,
      "https://report1.up366.cn/#/report1-html/studytask-student-general-pc?" + query);
  if (!payload) throw UpstreamError(422, "这份作业没有可导入的结构化试卷");
  return std::move(*payload);
}

} // namespace up366::collector
