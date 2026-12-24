#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unordered_set>
#include <vector>

#include <curl/curl.h>
#include "json.hpp"
#include "xml_parser.hpp"

using json = nlohmann::json;

namespace {

std::string env_s(const char* k, const std::string& d = "") {
  const char* v = std::getenv(k);
  return (v && *v) ? v : d;
}

int env_i(const char* k, int d) {
  std::string s = env_s(k);
  if (s.empty()) return d;
  try {
    size_t idx = 0;
    int v = std::stoi(s, &idx);
    return idx == s.size() ? v : d;
  } catch (...) {
    return d;
  }
}

struct HttpResp {
  long status = 0;
  std::string body;
  std::string err;
};

size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
  auto* buf = static_cast<std::string*>(userdata);
  buf->append(ptr, size * nmemb);
  return size * nmemb;
}

class CurlClient {
 public:
  CurlClient() {
    curl_ = curl_easy_init();
    if (!curl_) throw std::runtime_error("curl_easy_init failed");
  }
  ~CurlClient() {
    if (curl_) curl_easy_cleanup(curl_);
  }
  CurlClient(const CurlClient&) = delete;
  CurlClient& operator=(const CurlClient&) = delete;

  HttpResp request(const std::string& method,
                   const std::string& url,
                   const std::string& body,
                   const std::vector<std::string>& headers,
                   const std::string& cookie = "") {
    HttpResp r;
    curl_easy_reset(curl_);
    curl_easy_setopt(curl_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl_, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl_, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl_, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(curl_, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl_, CURLOPT_WRITEDATA, &r.body);
    curl_easy_setopt(curl_, CURLOPT_USERAGENT,
                     "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");

    if (!cookie.empty()) curl_easy_setopt(curl_, CURLOPT_COOKIE, cookie.c_str());
    if (method == "POST") {
      curl_easy_setopt(curl_, CURLOPT_POST, 1L);
      curl_easy_setopt(curl_, CURLOPT_POSTFIELDS, body.c_str());
      curl_easy_setopt(curl_, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    }

    struct curl_slist* hlist = nullptr;
    for (const auto& h : headers) hlist = curl_slist_append(hlist, h.c_str());
    if (hlist) curl_easy_setopt(curl_, CURLOPT_HTTPHEADER, hlist);

    CURLcode rc = curl_easy_perform(curl_);
    if (hlist) curl_slist_free_all(hlist);
    if (rc != CURLE_OK) {
      r.err = curl_easy_strerror(rc);
      return r;
    }
    curl_easy_getinfo(curl_, CURLINFO_RESPONSE_CODE, &r.status);
    return r;
  }

  HttpResp post_form(const std::string& url,
                     const std::string& form_body,
                     const std::string& origin,
                     const std::string& cookie) {
    return request("POST", url, form_body,
                   {
                       "Content-Type: application/x-www-form-urlencoded; charset=UTF-8",
                       "X-Requested-With: XMLHttpRequest",
                       "Accept: application/json, text/plain, */*",
                       "Origin: " + origin,
                       "Referer: " + origin + "/",
                   },
                   cookie);
  }

  HttpResp post_json(const std::string& url, const json& payload, const std::string& api_key) {
    std::vector<std::string> h = {"Content-Type: application/json", "Accept: application/json"};
    if (!api_key.empty()) h.push_back("X-API-Key: " + api_key);
    return request("POST", url, payload.dump(), h);
  }

  HttpResp get_json(const std::string& url, const std::string& api_key) {
    std::vector<std::string> h = {"Accept: application/json"};
    if (!api_key.empty()) h.push_back("X-API-Key: " + api_key);
    return request("GET", url, "", h);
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

struct TaskItem {
  int64_t course_id = 0;
  std::string study_task_id;
  int64_t study_date = 0;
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
    throw std::runtime_error("Session file not found: " + path);
  if ((st.st_mode & 0077) != 0)
    std::cerr << "[up366-collector] WARN: session file permissions should be 0600: " << path << '\n';
  std::ifstream ifs(path);
  if (!ifs) throw std::runtime_error("Failed opening session file: " + path);
  std::ostringstream os; os << ifs.rdbuf();
  json cfg = json::parse(os.str(), nullptr, false);
  if (!cfg.is_object() || !cfg.contains("cookie") || !cfg["cookie"].is_string())
    throw std::runtime_error("Session file must be JSON containing a string \"cookie\" field");
  std::string cookie = cfg["cookie"].get<std::string>();
  if (cookie.empty() || cookie.find_first_of("\r\n") != std::string::npos)
    throw std::runtime_error("Session file must contain a nonempty, single-line Cookie header value");
  return cookie;
}

void update_progress(CurlClient& cli,
                     const std::string& api_base,
                     const std::string& api_key,
                     int64_t& run_id,
                     const std::string& status,
                     int total,
                     int processed,
                     int synced,
                     int skipped,
                     int failed,
                     const std::string& current_item,
                     const std::string& message = "") {
  json body = {
      {"status", status},
      {"total", total},
      {"processed", processed},
      {"synced", synced},
      {"skipped", skipped},
      {"failed", failed},
      {"currentItem", current_item},
      {"message", message},
  };
  if (run_id > 0) body["id"] = run_id;
  auto r = cli.post_json(api_base + "/api/sync/progress", body, api_key);
  if (r.err.empty() && r.status >= 200 && r.status < 300) {
    json j = json::parse(r.body, nullptr, false);
    if (j.is_object() && j.contains("id") && j["id"].is_number_integer()) {
      run_id = j["id"].get<int64_t>();
      return;
    }
  }
  std::cerr << "[up366-collector] progress update failed, HTTP " << r.status << '\n';
}

bool upstream_ok(const json& response) {
  const auto& result = upstream_result(response);
  return result.contains("code") && result["code"] == 0 &&
         response.contains("data") && response["data"].is_object();
}

json parse_json_resp(const HttpResp& r) {
  if (!r.err.empty() || r.status < 200 || r.status >= 300) return json::object();
  json j = json::parse(r.body, nullptr, false);
  return j.is_object() ? std::move(j) : json::object();
}

} // namespace

int collect() {
  std::string session_file = env_s("UP366_SESSION_FILE", "/opt/up366/session.json");
  std::string api_base = env_s("UP366_API_BASE", "http://127.0.0.1:18366");
  while (!api_base.empty() && api_base.back() == '/') api_base.pop_back();
  std::string api_key = env_s("UP366_API_KEY");
  int limit = std::max(0, env_i("UP366_SYNC_LIMIT", 0));
  int delay_ms = std::clamp(env_i("UP366_REQUEST_DELAY_MS", 250), 0, 10000);
  bool force_resync = env_s("UP366_FORCE_RESYNC") == "1";

  CurlClient cli;
  int64_t run_id = 0;
  auto fail = [&](const std::string& item, const std::string& message) {
    std::cerr << "[up366-collector] " << message << '\n';
    update_progress(cli, api_base, api_key, run_id, "failed", 0, 0, 0, 0, 1, item, message);
    return 1;
  };
  std::string cookie;
  try {
    cookie = load_cookie(session_file);
  } catch (const std::exception& e) {
    return fail("auth", e.what());
  }

  // 1. Validate session and resolve uid (never log uid or cookie).
  auto user_r = cli.post_form("https://user-api.up366.cn/client/user/currentuser",
                              "", "https://student.up366.cn", cookie);
  json user_j = parse_json_resp(user_r);
  if (is_auth_failure(user_r, user_j))
    return fail("auth", "UP366 会话已失效，请重新登录并更新 session.json");
  if (!upstream_ok(user_j) || !user_j["data"].contains("uid") || !user_j["data"]["uid"].is_number_integer())
    return fail("auth", "无法确认 UP366 会话（HTTP " + std::to_string(user_r.status) + "）");
  int64_t uid = user_j["data"]["uid"].get<int64_t>();

  // 2. Fetch student courses.
  auto course_r = cli.post_form("https://course-api.up366.cn/client/course/list-of-student/v2",
                                "status=1&pager.pageSize=999", "https://student.up366.cn", cookie);
  json course_j = parse_json_resp(course_r);
  if (!upstream_ok(course_j) || !course_j["data"].contains("list") || !course_j["data"]["list"].is_array())
    return fail("courses", "拉取课程列表失败（HTTP " + std::to_string(course_r.status) + "）");

  std::vector<int64_t> course_ids;
  for (const auto& c : course_j["data"]["list"]) {
    if (c.is_object() && c.contains("courseId") && c["courseId"].is_number_integer())
      course_ids.push_back(c["courseId"].get<int64_t>());
  }

  // 3. Gather completed tasks across all courses (deduped by studyTaskId).
  std::unordered_set<std::string> seen_tasks;
  std::vector<TaskItem> tasks;
  for (int64_t cid : course_ids) {
    auto fin_r = cli.post_form("https://studytask-api.up366.cn/client/student/all/course/finish/job/v2",
                               "courseId=" + std::to_string(cid) + "&version=",
                               "https://student.up366.cn", cookie);
    json fin_j = parse_json_resp(fin_r);
    if (!upstream_ok(fin_j) || !fin_j["data"].contains("finishedList") || !fin_j["data"]["finishedList"].is_array())
      return fail("tasks", "拉取已完成任务失败（HTTP " + std::to_string(fin_r.status) + "）");
    for (const auto& f : fin_j["data"]["finishedList"]) {
      if (!f.is_object() || !f.contains("studyTaskId") || !f["studyTaskId"].is_string()) continue;
      std::string stid = f["studyTaskId"].get<std::string>();
      if (stid.empty() || !seen_tasks.insert(stid).second) continue;
      TaskItem t;
      t.study_task_id = std::move(stid);
      t.course_id = f.contains("courseId") && f["courseId"].is_number_integer() ? f["courseId"].get<int64_t>() : cid;
      if (f.contains("studyDate") && f["studyDate"].is_number_integer()) t.study_date = f["studyDate"].get<int64_t>();
      tasks.push_back(std::move(t));
    }
    if (delay_ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
  }
  std::sort(tasks.begin(), tasks.end(), [](const TaskItem& a, const TaskItem& b) {
    return a.study_date > b.study_date;
  });

  auto keys_r = cli.get_json(api_base + "/api/sync/keys", api_key);
  json keys_j = parse_json_resp(keys_r);
  if (!keys_j.contains("keys") || !keys_j["keys"].is_array())
    return fail("backend", "读取已同步题目失败（HTTP " + std::to_string(keys_r.status) + "）");
  std::unordered_set<std::string> known_keys;
  for (const auto& k : keys_j["keys"]) {
    if (k.is_object() && k.contains("sourceKey") && k["sourceKey"].is_string())
      known_keys.insert(k["sourceKey"].get<std::string>());
  }

  std::vector<TaskItem> pending;
  int skipped = 0;
  for (const auto& t : tasks) {
    if (!force_resync && (known_keys.contains(t.study_task_id) || known_keys.contains("up366:" + t.study_task_id)))
      ++skipped;
    else if (limit == 0 || static_cast<int>(pending.size()) < limit)
      pending.push_back(t);
  }

  int processed = skipped, synced = 0, failed = 0;
  int total = processed + static_cast<int>(pending.size());
  std::cout << "[up366-collector] courses=" << course_ids.size() << " finished=" << tasks.size()
            << " already_synced=" << skipped << " pending=" << pending.size() << std::endl;
  auto progress = [&](const std::string& status, const std::string& item, const std::string& message = "") {
    update_progress(cli, api_base, api_key, run_id, status, total, processed, synced, skipped, failed, item, message);
  };
  progress("running", "", "启动同步");

  std::string stop_reason;
  auto last_progress = std::chrono::steady_clock::now();
  for (const auto& task : pending) {
    const auto& id = task.study_task_id;
    auto source_key = known_keys.contains(id) || !known_keys.contains("up366:" + id) ? id : "up366:" + id;
    auto course_id = std::to_string(task.course_id);
    std::string encoded_id = cli.escape(id);
    std::string form = "courseId=" + course_id + "&studyTaskId=" + encoded_id +
                       "&uid=" + std::to_string(uid) + "&batchId=&resetQuestionNo2=0";
    auto fetch = [&] {
      return cli.post_form("https://user-report-api.up366.cn/client/user/study-task/task-test/report-v2",
                           form, "https://report1.up366.cn", cookie);
    };
    auto response = fetch();
    if (!response.err.empty() || response.status >= 500) {
      std::this_thread::sleep_for(std::chrono::milliseconds(800));
      response = fetch();
    }

    const auto report = parse_json_resp(response);
    ++processed;
    if (is_auth_failure(response, report) || response.status == 429) {
      ++failed;
      stop_reason = response.status == 429 ? "上游限流，采集提前结束" : "UP366 会话已失效，请重新登录并更新 session.json";
      break;
    }

    std::string title;
    if (!upstream_ok(report)) {
      ++failed;
      std::cerr << "[up366-collector] report request failed, HTTP " << response.status;
      const auto& result = upstream_result(report);
      if (result.contains("code") && result["code"].is_number_integer())
        std::cerr << ", UP366 code " << result["code"];
      std::cerr << '\n';
    } else {
      const auto& data = report["data"];
      if (data.contains("studyTaskName") && data["studyTaskName"].is_string())
        title = data["studyTaskName"].get<std::string>();
      std::string url = "https://report1.up366.cn/#/report1-html/studytask-student-general-pc?courseId=" +
                        course_id + "&studyTaskId=" + encoded_id;
      auto payload = up366::collector::parse_report_v2(report, source_key, title, url);
      if (!payload) {
        const auto paper = data.find("paperInfo");
        if (paper != data.end() && paper->is_object() && paper->empty()) ++skipped;
        else {
          ++failed;
          std::cerr << "[up366-collector] report has no recognized questions\n";
        }
      } else {
        auto upload = cli.post_json(api_base + "/api/reports?regen=0", *payload, api_key);
        if (upload.err.empty() && upload.status == 201) ++synced;
        else {
          ++failed;
          std::cerr << "[up366-collector] upload failed, HTTP " << upload.status << '\n';
        }
      }
    }

    auto now = std::chrono::steady_clock::now();
    if (processed == total || now - last_progress >= std::chrono::seconds(1)) {
      progress("running", title);
      last_progress = now;
    }
    if (delay_ms > 0 && processed < total) std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
  }

  // Also refresh after a no-op scan to recover an interrupted previous run.
  auto exports = cli.post_json(api_base + "/api/admin/reformat?exportsOnly=1", json::object(), api_key);
  bool export_failed = !exports.err.empty() || exports.status != 200;
  std::string summary = "新增 " + std::to_string(synced) + "，跳过 " + std::to_string(skipped) +
                        "，失败 " + std::to_string(failed);
  if (!stop_reason.empty()) summary += "。" + stop_reason;
  if (export_failed) summary += "。生成导出文件失败（HTTP " + std::to_string(exports.status) + "）";
  progress(failed || export_failed ? "failed" : "done", "", summary);
  std::cout << "[up366-collector] " << summary << std::endl;
  return failed || export_failed ? 1 : 0;
}

int main() {
  if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
    std::cerr << "[up366-collector] curl_global_init failed\n";
    return 1;
  }
  int status = 1;
  try {
    status = collect();
  } catch (const std::exception& e) {
    std::cerr << "[up366-collector] fatal: " << e.what() << '\n';
  }
  curl_global_cleanup();
  return status;
}
