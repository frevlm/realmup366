#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <csignal>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_set>

#include "accounts.hpp"
#include "db.hpp"
#include "formatter.hpp"
#include "httplib.h"
#include "json.hpp"
#include "upstream.hpp"

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

httplib::Server* g_svr = nullptr;
std::chrono::steady_clock::time_point g_t0;
void on_sig(int) { if (g_svr) g_svr->stop(); }

std::string env_s(const char* k, const std::string& d = "") {
  const char* v = std::getenv(k);
  return (v && *v) ? v : d;
}

std::string lower_ascii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

void cors(httplib::Response& r) {
  r.set_header("Access-Control-Allow-Origin", "*");
  r.set_header("Access-Control-Allow-Methods", "GET, POST, PATCH, DELETE, OPTIONS");
  r.set_header("Access-Control-Allow-Headers", "Content-Type, Authorization, X-API-Key");
}

void send_j(httplib::Response& r, int st, const json& b) {
  cors(r);
  r.status = st;
  r.set_content(b.dump(), "application/json; charset=utf-8");
}

void send_err(httplib::Response& r, const std::exception& e, int fallback = 500) {
  send_j(r, fallback, {{"error", e.what()}});
}

bool ok_auth(const httplib::Request& req, const std::string& key) {
  if (key.empty()) return false;
  const auto matches = [&](std::string_view candidate) {
    return candidate.size() == key.size() && sodium_memcmp(candidate.data(), key.data(), key.size()) == 0;
  };
  if (matches(req.get_header_value("X-API-Key"))) return true;
  const auto authorization = req.get_header_value("Authorization");
  return authorization.starts_with("Bearer ") && matches(std::string_view(authorization).substr(7));
}

bool bparam(const httplib::Request& r, const char* k, bool def) {
  if (!r.has_param(k)) return def;
  auto v = r.get_param_value(k);
  return (v == "1" || v == "true") ? true : ((v == "0" || v == "false") ? false : def);
}

std::optional<int> parse_int(const std::string& s) {
  try {
    size_t idx = 0;
    int v = std::stoi(s, &idx);
    return idx == s.size() ? std::optional<int>(v) : std::nullopt;
  } catch (...) { return std::nullopt; }
}

std::optional<int64_t> parse_i64(const std::string& s) {
  try {
    size_t idx = 0;
    int64_t v = std::stoll(s, &idx);
    return idx == s.size() ? std::optional<int64_t>(v) : std::nullopt;
  } catch (...) { return std::nullopt; }
}

std::string uenc(const std::string& s) {
  std::ostringstream o;
  static const char h[] = "0123456789ABCDEF";
  for (unsigned char c : s) {
    if (std::isalnum(c) || std::string("-_.~").find(static_cast<char>(c)) != std::string::npos) o << static_cast<char>(c);
    else o << '%' << h[(c >> 4) & 15] << h[c & 15];
  }
  return o.str();
}

std::string mime_of(const std::string& e) {
  if (e == ".html") return "text/html; charset=utf-8";
  if (e == ".js") return "application/javascript; charset=utf-8";
  if (e == ".css") return "text/css; charset=utf-8";
  if (e == ".svg") return "image/svg+xml";
  if (e == ".png") return "image/png";
  if (e == ".json") return "application/json; charset=utf-8";
  return "application/octet-stream";
}

// Safely resolves `rel` under `base_dir`, preventing prefix-bypass traversal (/exports vs /exports2).
std::optional<fs::path> resolve_under(const fs::path& base_dir, const std::string& rel) {
  try {
    fs::path base = fs::weakly_canonical(base_dir);
    fs::path target = fs::weakly_canonical(base / rel);
    std::string bs = base.generic_string();
    if (!bs.empty() && bs.back() != '/') bs.push_back('/');
    std::string ts = target.generic_string();
    if (ts.rfind(bs, 0) != 0) return std::nullopt;
    return target;
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

void write_file_atomic(const fs::path& p, const std::string& content) {
  fs::create_directories(p.parent_path());
  fs::path tmp = p;
  tmp += ".tmp";
  bool ok = false;
  {
    std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
    if (ofs) {
      ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
      ofs.flush();
      ok = ofs.good();
    }
  }
  if (!ok) {
    std::error_code ec;
    fs::remove(tmp, ec);
    throw std::runtime_error("Failed writing artifact: " + p.string());
  }
  fs::rename(tmp, p);
}

void regen_artifacts(up366::Database& db, const fs::path& exp_dir) {
  static std::mutex export_mutex;
  const std::lock_guard lock(export_mutex);
  fs::create_directories(exp_dir);
  auto all_q = db.list_formatted_questions("", false, "");
  write_file_atomic(exp_dir / "formatted_all.json", all_q.dump(2));
  write_file_atomic(exp_dir / "formatted_all.md", up366::export_questions_md(all_q, "UP366 格式化题目汇总"));
  write_file_atomic(exp_dir / "formatted_all.html", up366::export_questions_html(all_q, "UP366 格式化题目汇总"));
  write_file_atomic(exp_dir / "formatted_all.tsv", up366::export_questions_tsv(all_q, "UP366 格式化题目汇总"));

  auto wrong_q = db.list_formatted_questions("", true, "");
  write_file_atomic(exp_dir / "wrong-book.json", wrong_q.dump(2));
  write_file_atomic(exp_dir / "wrong-book.md", up366::export_questions_md(wrong_q, "UP366 错题汇总"));
  write_file_atomic(exp_dir / "wrong-book.html", up366::export_questions_html(wrong_q, "UP366 错题汇总"));
  write_file_atomic(exp_dir / "wrong-book.tsv", up366::export_questions_tsv(wrong_q, "UP366 错题汇总"));

  std::unordered_set<std::string> keep;
  auto ov = db.get_overview();
  for (const auto& k : ov.value("kinds", json::array())) {
    std::string kind = k.value("kind", "generic");
    std::string label = up366::kind_label_of(kind);
    auto kq = db.list_formatted_questions(kind, false, "");
    std::string jf = "kind_" + kind + ".json";
    std::string mf = "kind_" + kind + ".md";
    write_file_atomic(exp_dir / jf, kq.dump(2));
    write_file_atomic(exp_dir / mf, up366::export_questions_md(kq, "UP366 · " + label));
    keep.insert(jf);
    keep.insert(mf);
  }

  std::error_code ec;
  for (const auto& e : fs::directory_iterator(exp_dir, ec)) {
    if (!e.is_regular_file()) continue;
    std::string fn = e.path().filename().string();
    std::string ext = e.path().extension().string();
    if (fn.rfind("kind_", 0) == 0 && (ext == ".json" || ext == ".md") && !keep.count(fn))
      fs::remove(e.path(), ec);
  }
}

template <class F>
void run_guarded(httplib::Response& r, F&& fn) {
  try {
    fn();
  } catch (const pg::backlog_full& e) {
    send_err(r, e, 503);
  } catch (const up366::collector::UpstreamError& e) {
    send_err(r, e, e.status);
  } catch (const std::invalid_argument& e) {
    send_err(r, e, 400);
  } catch (const pg::error& e) {
    send_err(r, e, 500);
  } catch (const std::exception& e) {
    send_err(r, e, 500);
  }
}

} // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::string_view(argv[1]) == "--grant-admin") {
    const auto dsn = env_s("UP366_PG_DSN");
    if (dsn.empty()) {
      std::cerr << "UP366_PG_DSN is required\n";
      return 1;
    }
    try {
      up366::Database db(dsn);
      db.migrate();
      const auto username = lower_ascii(argv[2]);
      const auto result = db.grant_admin(username);
      if (result == up366::AccountChange::ok) {
        std::cout << "Administrator access enabled for " << username << '\n';
        return 0;
      }
      std::cerr << "The account must already exist and be enabled\n";
    } catch (const std::exception&) {
      std::cerr << "Could not grant administrator access. Check UP366_PG_DSN and database availability.\n";
    }
    return 1;
  }
  if (argc != 1) {
    std::cerr << "Usage: up366-server [--grant-admin USERNAME]\n";
    return 1;
  }

  std::string host = env_s("UP366_HOST", "127.0.0.1");
  auto port_opt = parse_int(env_s("UP366_PORT", "18366"));
  if (!port_opt || *port_opt < 1 || *port_opt > 65535) {
    std::cerr << "Invalid UP366_PORT\n";
    return 1;
  }
  int port = *port_opt;
  std::string dsn = env_s("UP366_PG_DSN");
  std::string static_dir = env_s("UP366_STATIC_DIR", "/opt/up366/dist");
  fs::path exp_dir = env_s("UP366_EXPORT_DIR", "/opt/up366/data/exports");
  std::string key = env_s("UP366_API_KEY");
  if (key.empty()) {
    std::cerr << "UP366_API_KEY is required\n";
    return 1;
  }
  const auto cookie_key = env_s("UP366_COOKIE_KEY");
  if (cookie_key.size() != 64 || cookie_key.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
    std::cerr << "UP366_COOKIE_KEY must be 64 hexadecimal characters\n";
    return 1;
  }
  std::array<std::mutex, 32> assignment_import;
  if (dsn.empty()) { std::cerr << "UP366_PG_DSN is required\n"; return 1; }

  up366::Database db(dsn);
  up366::Accounts accounts(db, cookie_key);
  db.migrate();
  std::jthread cache_cleanup([&db](std::stop_token stop) {
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    while (!stop.stop_requested()) {
      try {
        db.delete_expired_assignment_cache();
        db.delete_expired_sessions();
      } catch (const std::exception& e) {
        std::cerr << "[up366-server] assignment cache cleanup failed: " << e.what() << '\n';
      }
      wake.wait_for(lock, stop, std::chrono::minutes(1), [] { return false; });
    }
  });
  try {
    regen_artifacts(db, exp_dir);
  } catch (const std::exception& e) {
    std::cerr << "[up366-server] startup artifact regen failed: " << e.what() << std::endl;
  }

  g_t0 = std::chrono::steady_clock::now();
  httplib::Server svr;
  g_svr = &svr;
  svr.set_payload_max_length(4 * 1024 * 1024);
  std::signal(SIGINT, on_sig);
  std::signal(SIGTERM, on_sig);

  accounts.mount(svr);
  svr.set_default_headers({{"X-Content-Type-Options", "nosniff"}});
  svr.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& r) {
    if (req.path == "/api" || req.path.starts_with("/api/"))
      r.set_header("Cache-Control", "no-store");
    return httplib::Server::HandlerResponse::Unhandled;
  });

  svr.Options(R"(.*)", [](const httplib::Request&, httplib::Response& r) { cors(r); r.status = 204; });

  svr.Get("/api/health", [&](const httplib::Request& req, httplib::Response& r) {
    run_guarded(r, [&] {
      auto st = db.get_stats();
      if (!ok_auth(req, key)) return send_j(r, 200, {{"status", "ok"}});
      auto up = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_t0).count();
      send_j(r, 200, {
          {"status", "ok"}, {"runtime", "C++20"}, {"dbDriver", "frevlm/libpg"}, {"uptimeSec", up},
          {"stats", {{"reports", st.report_count}, {"sections", st.section_count}, {"questions", st.question_count},
                     {"wrongQuestions", st.wrong_count}, {"events", st.event_count}, {"views", st.view_total}, {"exports", st.export_total}}},
          {"pool", {{"open", st.pool.open}, {"idle", st.pool.idle}, {"waiting", st.pool.waiting}, {"borrows", st.pool.borrows}}},
          {"writeback", {{"backlog", st.writeback.backlog}, {"committed", st.writeback.committed}, {"lost", st.writeback.lost}, {"replays", st.writeback.replays}}},
      });
    });
  });

  svr.Post("/api/admin/flush", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] { db.flush(); send_j(r, 200, {{"flushed", true}}); });
  });

  svr.Post("/api/admin/reformat", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] {
      auto count = req.get_param_value("exportsOnly") == "1" ? 0 : db.reformat_all();
      regen_artifacts(db, exp_dir);
      send_j(r, 200, {{"reformatted", count}});
    });
  });

  svr.Get("/api/up366/courses", [&](const httplib::Request& req, httplib::Response& r) {
    run_guarded(r, [&] {
      const auto account = accounts.authenticate(req);
      if (!account) return send_j(r, 401, {{"error", "请先登录"}});
      const auto uid = accounts.binding_uid(*account, req);
      send_j(r, 200, up366::collector::list_courses(accounts.upstream_session(*account, uid)));
    });
  });

  svr.Get("/api/up366/assignments", [&](const httplib::Request& req, httplib::Response& r) {
    run_guarded(r, [&] {
      const auto account = accounts.authenticate(req);
      if (!account) return send_j(r, 401, {{"error", "请先登录"}});
      const auto course = parse_i64(req.get_param_value("courseId"));
      const auto limit = parse_int(req.has_param("limit") ? req.get_param_value("limit") : "20");
      const auto offset = parse_int(req.has_param("offset") ? req.get_param_value("offset") : "0");
      if (!course || *course <= 0 || !limit || *limit < 1 || *limit > 50 || !offset || *offset < 0)
        return send_j(r, 400, {{"error", "无效的课程或分页参数"}});
      const auto uid = accounts.binding_uid(*account, req);
      send_j(r, 200, up366::collector::list_assignments(accounts.upstream_session(*account, uid), *course, *limit, *offset));
    });
  });

  svr.Post("/api/up366/assignments/import", [&](const httplib::Request& req, httplib::Response& r) {
    if (!up366::account_write_allowed(req)) return send_j(r, 403, {{"error", "请求来源无效"}});
    run_guarded(r, [&] {
      const auto account = accounts.authenticate(req);
      if (!account) return send_j(r, 401, {{"error", "请先登录"}});
      const auto uid = accounts.binding_uid(*account, req);
      const auto course = parse_i64(req.get_param_value("courseId"));
      const auto task = req.get_param_value("studyTaskId");
      if (!course || *course <= 0 || task.empty() || task.size() > 256 || task.find('\0') != std::string::npos)
        return send_j(r, 400, {{"error", "无效的课程或作业编号"}});
      const auto cache_key = "up366-cache:binding:" + std::to_string(account->id) + ":" +
                             std::to_string(uid) + ":" + std::to_string(*course) + ":" + task;
      if (const auto id = db.cached_report_id(account->id, cache_key)) return send_j(r, 200, {{"id", *id}});
      const std::unique_lock lock(assignment_import[account->id % assignment_import.size()], std::try_to_lock);
      if (!lock.owns_lock()) return send_j(r, 409, {{"error", "有作业正在拉取，请稍后重试"}});
      if (const auto id = db.cached_report_id(account->id, cache_key)) return send_j(r, 200, {{"id", *id}});
      auto report = up366::collector::fetch_assignment(accounts.upstream_session(*account, uid), *course, task);
      send_j(r, 200, {{"id", db.upsert_report(report, account->id, cache_key)}});
    });
  });

  svr.Get("/api/reports", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] {
      int limit = 50, offset = 0;
      if (req.has_param("limit")) {
        auto v = parse_int(req.get_param_value("limit"));
        if (!v) return send_j(r, 400, {{"error", "Invalid limit"}});
        limit = *v;
      }
      if (req.has_param("offset")) {
        auto v = parse_int(req.get_param_value("offset"));
        if (!v) return send_j(r, 400, {{"error", "Invalid offset"}});
        offset = *v;
      }
      send_j(r, 200, db.list_reports(req.get_param_value("q"), limit, offset));
    });
  });

  svr.Post("/api/reports", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_j(r, 400, {{"error", "Invalid JSON"}});
    run_guarded(r, [&] {
      auto id = db.upsert_report(body);
      bool auto_export = req.get_param_value("regen") != "0";
      if (auto_export) regen_artifacts(db, exp_dir);
      send_j(r, 201, {{"id", id}, {"autoExported", auto_export}, {"report", db.get_report(id).value_or(json::object())}});
    });
  });

  svr.Post("/api/reports/import-html", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    bool is_json_ct = lower_ascii(req.get_header_value("Content-Type")).find("json") != std::string::npos;
    json body = json::parse(req.body, nullptr, false);
    if (is_json_ct && !body.is_object()) return send_j(r, 400, {{"error", "Invalid JSON"}});
    std::string html = body.is_object()
        ? (body.contains("html") && body["html"].is_string() ? body["html"].get<std::string>() : "")
        : req.body;
    if (html.empty()) return send_j(r, 400, {{"error", "Empty HTML"}});
    std::string title = (body.is_object() && body.contains("title") && body["title"].is_string()) ? body["title"].get<std::string>() : "";
    run_guarded(r, [&] {
      json parsed = up366::parse_report_html(html, title);
      if (body.is_object() && body.contains("tags") && body["tags"].is_string() && !body["tags"].get<std::string>().empty())
        parsed["tags"] = body["tags"];
      if (parsed["sections"].empty()) return send_j(r, 422, {{"error", "未识别到题目结构"}});
      auto id = db.upsert_report(parsed);
      regen_artifacts(db, exp_dir);
      send_j(r, 201, {{"id", id}, {"autoExported", true}, {"report", db.get_report(id).value_or(json::object())}});
    });
  });

  svr.Get(R"(/api/reports/(\d+))", [&](const httplib::Request& req, httplib::Response& r) {
    run_guarded(r, [&] {
      const auto account = accounts.authenticate(req);
      if (!account && !ok_auth(req, key)) return send_j(r, 401, {{"error", "请先登录"}});
      auto id = parse_i64(req.matches[1].str());
      if (!id) return send_j(r, 400, {{"error", "Invalid report id"}});
      auto rep = db.get_report(*id, account ? account->id : 0);
      if (!rep) return send_j(r, 404, {{"error", "Not found"}});
      db.record_view(*id);
      r.set_header("Cache-Control", "no-store");
      send_j(r, 200, *rep);
    });
  });

  svr.Patch(R"(/api/reports/(\d+))", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    auto id = parse_i64(req.matches[1].str());
    if (!id) return send_j(r, 400, {{"error", "Invalid report id"}});
    json patch = json::parse(req.body, nullptr, false);
    if (!patch.is_object()) return send_j(r, 400, {{"error", "Invalid JSON"}});
    run_guarded(r, [&] {
      if (!db.update_report_meta(*id, patch)) return send_j(r, 404, {{"error", "Not found"}});
      send_j(r, 200, db.get_report(*id).value_or(json::object()));
    });
  });

  svr.Delete(R"(/api/reports/(\d+))", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    auto id = parse_i64(req.matches[1].str());
    if (!id) return send_j(r, 400, {{"error", "Invalid report id"}});
    run_guarded(r, [&] {
      if (!db.delete_report(*id)) return send_j(r, 404, {{"error", "Not found"}});
      regen_artifacts(db, exp_dir);
      send_j(r, 200, {{"deleted", true}, {"id", *id}});
    });
  });

  svr.Get("/api/sync/keys", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] { send_j(r, 200, {{"keys", db.list_source_keys()}}); });
  });

  svr.Get("/api/overview", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] {
      json ov = db.get_overview();
      ov["uptimeSec"] = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_t0).count();
      ov["runtime"] = "C++20";
      ov["dbDriver"] = "frevlm/libpg";
      json files = json::array();
      std::error_code ec;
      if (fs::exists(exp_dir, ec)) {
        for (const auto& e : fs::directory_iterator(exp_dir, ec)) {
          if (!e.is_regular_file()) continue;
          auto fn = e.path().filename().string();
          files.push_back({{"name", fn}, {"size", e.file_size(ec)}, {"url", "/api/exports/file/" + fn}});
        }
      }
      ov["files"] = std::move(files);
      send_j(r, 200, ov);
    });
  });

  svr.Post("/api/sync/progress", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_j(r, 400, {{"error", "Invalid JSON"}});
    run_guarded(r, [&] {
      auto id = db.update_sync_progress(body);
      if (id == 0) return send_j(r, 404, {{"error", "Sync run not found"}});
      send_j(r, 200, {{"id", id}});
    });
  });

  auto list_questions = [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] {
      int limit = 200, offset = 0;
      if (req.has_param("limit")) {
        auto v = parse_int(req.get_param_value("limit"));
        if (!v) return send_j(r, 400, {{"error", "Invalid limit"}});
        limit = *v;
      }
      if (req.has_param("offset")) {
        auto v = parse_int(req.get_param_value("offset"));
        if (!v) return send_j(r, 400, {{"error", "Invalid offset"}});
        offset = *v;
      }
      const bool only_wrong = req.path == "/api/questions/wrong" || bparam(req, "wrong", false);
      auto items = db.list_formatted_questions(
          req.get_param_value("kind"), only_wrong, req.get_param_value("q"), limit, offset);
      send_j(r, 200, {{"items", std::move(items)}});
    });
  };
  svr.Get("/api/questions", list_questions);
  svr.Get("/api/questions/wrong", list_questions);

  svr.Get("/api/exports/formatted", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] {
      std::string kind = req.get_param_value("kind");
      bool wrong = bparam(req, "wrong", false);
      std::string fmt = req.has_param("format") ? req.get_param_value("format") : "json";
      if (fmt != "json" && fmt != "md" && fmt != "html" && fmt != "tsv")
        return send_j(r, 400, {{"error", "Bad format"}});
      std::string title = std::string("UP366 格式化题目") + (kind.empty() ? "" : " · " + up366::kind_label_of(kind)) + (wrong ? "（仅错题）" : "");
      auto qs = db.list_formatted_questions(kind, wrong, req.get_param_value("q"));
      std::string body, mime, ext = "." + fmt;
      if (fmt == "json") { body = qs.dump(2); mime = "application/json; charset=utf-8"; }
      else if (fmt == "md") { body = up366::export_questions_md(qs, title); mime = "text/markdown; charset=utf-8"; }
      else if (fmt == "html") { body = up366::export_questions_html(qs, title); mime = "text/html; charset=utf-8"; }
      else { body = up366::export_questions_tsv(qs, title); mime = "text/tab-separated-values; charset=utf-8"; }
      std::string fn = "up366_" + up366::sanitize_filename(kind.empty() ? "all" : kind) + (wrong ? "_wrong" : "") + ext;
      cors(r);
      r.set_header("Content-Disposition", "attachment; filename=\"" + fn + "\"");
      r.status = 200;
      r.set_content(body, mime);
    });
  });

  svr.Get("/api/exports", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    json items = json::array();
    std::error_code ec;
    if (fs::exists(exp_dir, ec)) {
      for (const auto& e : fs::recursive_directory_iterator(exp_dir, ec)) {
        if (!e.is_regular_file()) continue;
        auto rel = fs::relative(e.path(), exp_dir, ec).generic_string();
        items.push_back({{"path", rel}, {"size", e.file_size(ec)}, {"url", "/api/exports/file/" + rel}});
      }
    }
    send_j(r, 200, {{"items", std::move(items)}});
  });

  svr.Get("/api/exports/wrong-book", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    run_guarded(r, [&] {
      std::string fmt = req.has_param("format") ? req.get_param_value("format") : "md";
      if (fmt != "md" && fmt != "html" && fmt != "tsv") return send_j(r, 400, {{"error", "Bad format"}});
      fs::path p = exp_dir / ("wrong-book." + fmt);
      std::error_code ec;
      if (!fs::is_regular_file(p, ec)) regen_artifacts(db, exp_dir);
      std::ifstream ifs(p, std::ios::binary);
      if (!ifs) return send_j(r, 404, {{"error", "Not found"}});
      std::ostringstream os; os << ifs.rdbuf();
      cors(r);
      std::string mime = fmt == "html" ? "text/html; charset=utf-8" : (fmt == "tsv" ? "text/tab-separated-values; charset=utf-8" : "text/markdown; charset=utf-8");
      r.set_header("Content-Disposition", "attachment; filename=\"wrong-book." + fmt + "\"");
      r.status = 200;
      r.set_content(os.str(), mime);
    });
  });

  svr.Get(R"(/api/exports/file/(.+))", [&](const httplib::Request& req, httplib::Response& r) {
    if (!ok_auth(req, key)) return send_j(r, 401, {{"error", "Unauthorized"}});
    auto target = resolve_under(exp_dir, req.matches[1].str());
    std::error_code ec;
    if (!target || !fs::is_regular_file(*target, ec)) return send_j(r, 404, {{"error", "Not found"}});
    std::ifstream ifs(*target, std::ios::binary);
    if (!ifs) return send_j(r, 404, {{"error", "Not found"}});
    std::ostringstream os; os << ifs.rdbuf();
    cors(r);
    r.set_header("Content-Disposition", "attachment; filename=\"" + target->filename().string() + "\"");
    r.status = 200;
    r.set_content(os.str(), mime_of(target->extension().string()));
  });

  svr.Get(R"(/api/reports/(\d+)/export)", [&](const httplib::Request& req, httplib::Response& r) {
    run_guarded(r, [&] {
      const auto account = accounts.authenticate(req);
      if (!account && !ok_auth(req, key)) return send_j(r, 401, {{"error", "请先登录"}});
      auto id = parse_i64(req.matches[1].str());
      if (!id) return send_j(r, 400, {{"error", "Invalid report id"}});
      auto rep = db.get_report(*id, account ? account->id : 0);
      if (!rep) return send_j(r, 404, {{"error", "Not found"}});
      std::string fmt = req.has_param("format") ? req.get_param_value("format") : "md";
      std::string scope = req.has_param("scope") ? req.get_param_value("scope") : "all";
      up366::ExportOptions o{scope == "wrong", bparam(req, "answers", true), bparam(req, "my", true), bparam(req, "meta", true)};
      std::string body, mime, ext;
      if (fmt == "md") { body = up366::export_markdown(*rep, o); mime = "text/markdown; charset=utf-8"; ext = ".md"; }
      else if (fmt == "html") { body = up366::export_printable_html(*rep, o); mime = "text/html; charset=utf-8"; ext = ".html"; }
      else if (fmt == "tsv") { body = up366::export_anki_tsv(*rep, o); mime = "text/tab-separated-values; charset=utf-8"; ext = ".tsv"; }
      else if (fmt == "json") { body = up366::export_filtered_json(*rep, o); mime = "application/json; charset=utf-8"; ext = ".json"; }
      else return send_j(r, 400, {{"error", "Bad format"}});
      db.record_export(*id, fmt, scope);
      cors(r);
      std::string fn = up366::sanitize_filename(rep->value("title", "up366")) + (o.only_wrong ? "_wrong" : "") + (!o.include_my_answer ? "_blank" : "") + ext;
      r.set_header("Content-Disposition", "attachment; filename=\"export" + ext + "\"; filename*=UTF-8''" + uenc(fn));
      r.set_header("Cache-Control", "no-store");
      r.status = 200;
      r.set_content(body, mime);
    });
  });

  svr.Get(R"(/.*)", [&](const httplib::Request& req, httplib::Response& r) {
    if (req.path == "/api" || req.path.starts_with("/api/")) return send_j(r, 404, {{"error", "API not found"}});
    std::string rel = (req.path == "/" || req.path.empty()) ? "index.html" : req.path.substr(1);
    auto target = resolve_under(static_dir, rel);
    std::error_code ec;
    if (!target || !fs::is_regular_file(*target, ec)) target = fs::path(static_dir) / "index.html";
    std::ifstream ifs(*target, std::ios::binary);
    if (!ifs) { r.status = 404; return; }
    std::ostringstream os; os << ifs.rdbuf();
    r.status = 200;
    r.set_content(os.str(), mime_of(target->extension().string()));
  });

  std::cout << "[up366-server] C++20 + frevlm/libpg on http://" << host << ":" << port << std::endl;
  svr.listen(host, port);
  db.flush();
  return 0;
}
