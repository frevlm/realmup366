#include <cctype>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <charconv>
#include <cstdlib>
#include <iostream>
#include <string>

#include <pg/migrate.hpp>

#include "accounts.hpp"
#include "db_queries.hpp"
#include "formatter.hpp"
#include "httplib.h"
#include "schema_sql.hpp"
#include "upstream.hpp"

using up366::json;

namespace {

std::string env(const char* name, const std::string& fallback = "") {
  const char* value = std::getenv(name);
  return value && *value ? value : fallback;
}

template <class Int>
std::optional<Int> parse_int(const std::string& text) {
  Int value{};
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  return error == std::errc{} && end == text.data() + text.size() ? std::optional<Int>(value) : std::nullopt;
}

// Percent-encodes everything but RFC 3986 unreserved characters, for filename*=UTF-8''.
std::string encode_filename(const std::string& name) {
  std::string out;
  for (unsigned char c : name) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
    else out += '%', out += "0123456789ABCDEF"[c >> 4], out += "0123456789ABCDEF"[c & 15];
  }
  return out;
}

void send(httplib::Response& response, int status, const json& body) {
  response.status = status;
  response.set_content(body.dump(), "application/json; charset=utf-8");
}

template <class F>
void guarded(httplib::Response& response, F&& fn) {
  try {
    fn();
  } catch (const up366::collector::UpstreamError& e) {
    send(response, e.status, {{"error", e.what()}});
  } catch (const std::exception& e) {
    std::cerr << "[up366-server] " << e.what() << '\n';
    send(response, 500, {{"error", "服务暂时不可用，请稍后重试"}});
  }
}

} // namespace

int main(int argc, char** argv) {
  const auto dsn = env("UP366_PG_DSN");
  if (dsn.empty()) {
    std::cerr << "UP366_PG_DSN is required\n";
    return 1;
  }
  pg::pool pool({.dsn = dsn, .max_conns = 6, .acquire_timeout = std::chrono::seconds{15}, .transact_attempts = 3});
  const auto migrate = [&] {
    pg::migrate(pool, {.migrations = {{"0011_one_schema", up366::kSchemaSql},
                                      {"0012_realtudy_accounts", up366::kRealtudySql}}});
  };

  if (argc == 3 && std::string_view(argv[1]) == "--grant-admin") {
    migrate();
    pg::conn c(pool);
    const bool granted = db::set_admin_by_username(c, argv[2]) == 1;
    (granted ? std::cout : std::cerr) << (granted ? "Administrator access enabled\n" : "The account must already exist and be enabled\n");
    return granted ? 0 : 1;
  }
  if (argc != 1) {
    std::cerr << "Usage: up366-server [--grant-admin USERNAME]\n";
    return 1;
  }
  const auto port = parse_int<int>(env("UP366_PORT", "18366"));
  if (!port || *port < 1 || *port > 65535) {
    std::cerr << "Invalid UP366_PORT\n";
    return 1;
  }
  // Accounts come from realtudy, and wrong answers go there.
  const up366::Realtudy realtudy{env("REALTUDY_SITE", "https://study.revlm.com"), env("REALTUDY_URL"), env("REALTUDY_KEY")};
  if (realtudy.url.empty() || realtudy.key.empty()) {
    std::cerr << "REALTUDY_URL and REALTUDY_KEY are required\n";
    return 1;
  }
  up366::Accounts accounts(pool, env("UP366_COOKIE_KEY"), realtudy);
  migrate();

  // A minute after start and then every 6 hours, each bound UP366 account's new finished
  // assignments send their wrong choice and fill-in questions to its realtudy user.
  std::jthread realtudy_push([&](std::stop_token stop) {
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    for (auto wait = std::chrono::minutes(1); !wake.wait_for(lock, stop, wait, [] { return false; }) &&
         !stop.stop_requested(); wait = std::chrono::hours(6)) {
      const auto bindings = [&] { pg::conn c(pool); return db::realtudy_bindings(c); }();
      for (const auto& binding : bindings) {
        try {
          const auto session = accounts.up366_session({binding.account_id, "", false}, binding.up366_uid);
          for (const auto& course : up366::collector::list_courses(session)["items"]) {
            const auto course_id = course["id"].get<int64_t>();
            for (const auto& task : up366::collector::list_assignments(session, course_id, 20, 0)["items"]) {
              const auto task_id = task["id"].get<std::string>();
              if (stop.stop_requested()) return;
              const db::was_pushed_params pushed{.up366_uid = binding.up366_uid, .study_task_id = task_id};
              if (pg::conn c(pool); db::was_pushed(c, pushed)) continue;
              const auto items = up366::realtudy_items(up366::collector::fetch_assignment(session, course_id, task_id));
              if (!items.empty()) {
                httplib::Client client(realtudy.url);
                client.set_read_timeout(300);
                const auto res = client.Post("/api/up366/items", {{"Authorization", "Bearer " + realtudy.key}},
                                             json{{"user", binding.realtudy_id}, {"items", items}}.dump(),
                                             "application/json");
                if (!res || res->status != 200) throw std::runtime_error("realtudy did not take the items");
              }
              pg::conn c(pool);
              db::mark_pushed(c, {.up366_uid = binding.up366_uid, .study_task_id = task_id});
            }
          }
        } catch (const std::exception& e) {
          std::cerr << "[up366-server] realtudy push for UID " << binding.up366_uid << " stopped: " << e.what() << '\n';
        }
      }
    }
  });

  httplib::Server svr;
  svr.set_payload_max_length(4 * 1024 * 1024);
  svr.set_default_headers({{"X-Content-Type-Options", "nosniff"}, {"Cache-Control", "no-store"}});
  accounts.mount(svr);

  // Runs fn with the signed-in account, or answers 401.
  const auto signed_in = [&](const httplib::Request& req, httplib::Response& res, auto&& fn) {
    guarded(res, [&] {
      const auto account = accounts.authenticate(req);
      if (!account) return send(res, 401, {{"error", "请先登录"}, {"code", "session_required"}});
      fn(*account);
    });
  };

  svr.Get("/api/health", [&](const httplib::Request&, httplib::Response& res) {
    guarded(res, [&] {
      pg::conn c(pool);
      db::ping(c);
      send(res, 200, {{"status", "ok"}});
    });
  });

  // Answers this account's copy of a UP366 list from the last 7 days, or pulls a new one and keeps it.
  // ?refresh=1 first drops every list kept for that UP366 account.
  const auto cached_list = [&](const httplib::Request& req, httplib::Response& res, const up366::Account& account,
                               int64_t uid, const std::string& name, auto&& pull) {
    const auto prefix = "list:" + std::to_string(uid) + ":";
    {
      pg::conn c(pool);
      if (req.get_param_value("refresh") == "1") db::delete_cached(c, {.account_id = account.id, .prefix = prefix});
      else if (const auto row = db::cached_body(c, {.account_id = account.id, .cache_key = prefix + name}))
        return res.set_content(row->body.text, "application/json; charset=utf-8");
    }
    const json body = pull(accounts.up366_session(account, uid));
    pg::conn c(pool);
    db::save_report(c, {.account_id = account.id, .cache_key = prefix + name, .body = pg::jsonb{body.dump()}});
    send(res, 200, body);
  };

  svr.Get("/api/up366/courses", [&](const httplib::Request& req, httplib::Response& res) {
    signed_in(req, res, [&](const up366::Account& account) {
      cached_list(req, res, account, accounts.binding_uid(account, req), "courses", up366::collector::list_courses);
    });
  });

  svr.Get("/api/up366/assignments", [&](const httplib::Request& req, httplib::Response& res) {
    signed_in(req, res, [&](const up366::Account& account) {
      const auto course = parse_int<int64_t>(req.get_param_value("courseId"));
      const auto limit = parse_int<int>(req.has_param("limit") ? req.get_param_value("limit") : "20");
      const auto offset = parse_int<int>(req.has_param("offset") ? req.get_param_value("offset") : "0");
      if (!course || *course <= 0 || !limit || *limit < 1 || *limit > 50 || !offset || *offset < 0)
        return send(res, 400, {{"error", "无效的课程或分页参数"}});
      cached_list(req, res, account, accounts.binding_uid(account, req),
                  std::to_string(*course) + ":" + std::to_string(*limit) + ":" + std::to_string(*offset),
                  [&](const auto& session) { return up366::collector::list_assignments(session, *course, *limit, *offset); });
    });
  });

  // Pulls one finished homework from UP366, or reuses this week's copy, and answers its report ID.
  svr.Post("/api/up366/assignments/import", [&](const httplib::Request& req, httplib::Response& res) {
    if (!up366::account_write_allowed(req)) return send(res, 403, {{"error", "请求来源无效"}});
    signed_in(req, res, [&](const up366::Account& account) {
      const auto uid = accounts.binding_uid(account, req);
      const auto course = parse_int<int64_t>(req.get_param_value("courseId"));
      const auto task = req.get_param_value("studyTaskId");
      if (!course || *course <= 0 || task.empty() || task.size() > 256 || task.find('\0') != std::string::npos)
        return send(res, 400, {{"error", "无效的课程或作业编号"}});
      const auto key = std::to_string(uid) + ":" + std::to_string(*course) + ":" + task;
      {
        pg::conn c(pool);
        db::delete_expired(c);
        if (const auto row = db::cached_report_id(c, {.account_id = account.id, .cache_key = key}))
          return send(res, 200, {{"id", row->id}});
      }
      const auto report = up366::collector::fetch_assignment(accounts.up366_session(account, uid), *course, task);
      pg::conn c(pool);
      send(res, 200, {{"id", db::save_report(c, {.account_id = account.id, .cache_key = key,
                                                   .body = pg::jsonb{report.dump()}}).id}});
    });
  });

  svr.Get("/api/up366/wrong-questions", [&](const httplib::Request& req, httplib::Response& res) {
    signed_in(req, res, [&](const up366::Account& account) {
      send(res, 200, up366::collector::list_wrong_questions(accounts.up366_session(account, accounts.binding_uid(account, req))));
    });
  });

  svr.Post("/api/up366/corrections", [&](const httplib::Request& req, httplib::Response& res) {
    if (!up366::account_write_allowed(req)) return send(res, 403, {{"error", "请求来源无效"}});
    signed_in(req, res, [&](const up366::Account& account) {
      const auto id = req.get_param_value("questionId");
      if (id.empty() || id.size() > 64 || id.find_first_of("\"<>&") != std::string::npos)
        return send(res, 400, {{"error", "无效的题目编号"}});
      send(res, 200, up366::collector::correct_wrong_question(
                         accounts.up366_session(account, accounts.binding_uid(account, req)), id));
    });
  });

  const auto report_body = [&](const httplib::Request& req, const up366::Account& account) {
    const auto id = parse_int<int64_t>(req.matches[1].str());
    pg::conn c(pool);
    const auto row = id ? db::report_body(c, {.id = *id, .account_id = account.id}) : std::nullopt;
    return row ? std::optional<std::string>(row->body.text) : std::nullopt;
  };

  svr.Get(R"(/api/reports/(\d+))", [&](const httplib::Request& req, httplib::Response& res) {
    signed_in(req, res, [&](const up366::Account& account) {
      const auto body = report_body(req, account);
      if (!body) return send(res, 404, {{"error", "Not found"}});
      res.set_content(*body, "application/json; charset=utf-8");
    });
  });

  svr.Get(R"(/api/reports/(\d+)/export)", [&](const httplib::Request& req, httplib::Response& res) {
    signed_in(req, res, [&](const up366::Account& account) {
      const auto body = report_body(req, account);
      if (!body) return send(res, 404, {{"error", "Not found"}});
      const auto format = req.has_param("format") ? req.get_param_value("format") : "md";
      const auto file = up366::export_report(json::parse(*body), format, req.get_param_value("scope") == "wrong");
      if (!file) return send(res, 400, {{"error", "Bad format"}});
      res.set_header("Content-Disposition", "attachment; filename=\"export." + format + "\"; filename*=UTF-8''" +
                                                encode_filename(file->name));
      res.set_content(file->body, file->mime + "; charset=utf-8");
    });
  });

  const auto host = env("UP366_HOST", "127.0.0.1");
  std::cout << "[up366-server] http://" << host << ":" << *port << std::endl;
  svr.listen(host, *port);
  return 0;
}
