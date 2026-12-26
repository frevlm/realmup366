#include "db.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <pg/migrate.hpp>

#include "db_queries.hpp"
#include "db_tables.hpp"
#include "formatter.hpp"
#include "schema_sql.hpp"

namespace up366 {
namespace {

std::string fmt_ts(pg::timestamptz ts) {
  std::time_t t = std::chrono::system_clock::to_time_t(std::chrono::floor<std::chrono::seconds>(ts));
  std::tm utc{};
  gmtime_r(&t, &utc);
  std::ostringstream o;
  o << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ");
  return o.str();
}

std::string jstr(const json& o, const char* k, const std::string& def = "") {
  if (!o.is_object() || !o.contains(k)) return def;
  const auto& v = o[k];
  if (v.is_string()) return v.get<std::string>();
  if (v.is_number_integer()) return std::to_string(v.get<std::int64_t>());
  if (v.is_number_float()) {
    double d = v.get<double>();
    if (!std::isfinite(d)) return def;
    std::ostringstream os; os << d; return os.str();
  }
  return def;
}

std::optional<double> jnum(const json& o, const char* k) {
  if (!o.is_object() || !o.contains(k) || o[k].is_null()) return std::nullopt;
  const auto& v = o[k];
  if (v.is_number()) {
    double d = v.get<double>();
    return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
  }
  if (v.is_string()) {
    try {
      size_t idx = 0;
      std::string s = v.get<std::string>();
      double d = std::stod(s, &idx);
      if (idx == s.size() && std::isfinite(d)) return d;
    } catch (...) {}
  }
  return std::nullopt;
}

std::int64_t jint64(const json& o, const char* k, std::int64_t def = 0) {
  if (!o.is_object() || !o.contains(k) || o[k].is_null()) return def;
  const auto& v = o[k];
  if (v.is_number_integer()) return v.get<std::int64_t>();
  if (v.is_number_unsigned()) return static_cast<std::int64_t>(v.get<std::uint64_t>());
  if (v.is_number_float()) {
    double d = v.get<double>();
    return std::isfinite(d) ? static_cast<std::int64_t>(d) : def;
  }
  if (v.is_string()) {
    try {
      size_t idx = 0;
      std::string s = v.get<std::string>();
      auto n = std::stoll(s, &idx);
      if (idx == s.size()) return n;
    } catch (...) {}
  }
  return def;
}

std::int32_t jint32(const json& o, const char* k, std::int32_t def = 0) {
  auto n = jint64(o, k, def);
  return static_cast<std::int32_t>(std::clamp<std::int64_t>(n, 0, std::numeric_limits<std::int32_t>::max()));
}

json parse_arr(const pg::jsonb& jb) {
  json j = json::parse(jb.text, nullptr, false);
  return j.is_array() ? std::move(j) : json::array();
}

json parse_obj(const pg::jsonb& jb) {
  json j = json::parse(jb.text, nullptr, false);
  return j.is_object() ? std::move(j) : json::object();
}

std::string escape_like(const std::string& q) {
  std::string out; out.reserve(q.size() + 4);
  for (char c : q) {
    if (c == '\\' || c == '%' || c == '_') out.push_back('\\');
    out.push_back(c);
  }
  return "%" + out + "%";
}

pg::sql report_filter(const std::string& q) {
  if (q.empty()) return {};
  std::string like = escape_like(q);
  return {"AND (r.title ILIKE {} ESCAPE '\\' OR r.tags ILIKE {} ESCAPE '\\' OR r.notes ILIKE {} ESCAPE '\\')", like, like, like};
}

pg::sql question_filter(const std::string& kind, bool only_wrong, const std::string& query) {
  pg::sql filter;
  if (!kind.empty()) filter += pg::sql{" AND question_kind = {}", kind};
  if (only_wrong) filter += pg::sql{" AND is_wrong = true"};
  if (!query.empty()) {
    std::string like = escape_like(query);
    filter += pg::sql{" AND (stem ILIKE {} ESCAPE '\\' OR answer ILIKE {} ESCAPE '\\' OR analysis ILIKE {} ESCAPE '\\')", like, like, like};
  }
  return filter;
}

// A question as the API and every export give it.
json question_json(const auto& q) {
  json fq = parse_obj(q.formatted_json);
  json item = {
      {"id", q.id}, {"number", q.q_number}, {"type", q.q_type},
      {"kind", q.question_kind}, {"kindLabel", kind_label_of(q.question_kind)},
      {"fullScore", q.full_score ? json(*q.full_score) : json(nullptr)},
      {"score", q.score ? json(*q.score) : json(nullptr)},
      {"fullScoreText", q.full_score_text}, {"scoreText", q.score_text},
      {"knowledgeText", q.knowledge_text}, {"isWrong", q.is_wrong},
      {"stem", q.stem}, {"stemBlank", q.stem_blank},
      {"blanks", parse_arr(q.blanks_json)}, {"options", parse_arr(q.options_json)},
      {"answer", q.answer}, {"analysis", q.analysis},
  };
  if (fq.contains("media")) item["media"] = fq["media"];
  if (fq.contains("transcript")) item["transcript"] = fq["transcript"];
  return item;
}

} // namespace

Database::Database(const std::string& dsn)
    : pool_({.dsn = dsn, .max_conns = 6, .acquire_timeout = std::chrono::seconds{15}, .transact_attempts = 3}) {
  wb_ = std::make_unique<pg::writeback>(pool_, pg::writeback_options{
      .interval = std::chrono::milliseconds{200},
      .refresh = std::chrono::seconds{2},
      .on_lost = [](const pg::lost_posting& lp) {
        std::cerr << "[libpg::writeback] lost posting: " << lp.reason << '\n';
        for (const auto& line : lp.description)
          std::cerr << "  - " << line << '\n';
        std::cerr.flush();
      },
  });
}

Database::~Database() { wb_.reset(); }

void Database::migrate() {
  pg::migrate(pool_, {.migrations = {
      {"0001_init_schema", kSchema0001Sql},
      {"0002_system_stats", kMigration0002Sql},
      {"0003_sync_progress", kMigration0003Sql},
      {"0004_hardening", kMigration0004Sql},
      {"0005_assignment_cache", kMigration0005Sql},
      {"0006_accounts", kMigration0006Sql},
      {"0007_up366_login", kMigration0007Sql},
      {"0008_up366_bindings", kMigration0008Sql},
      {"0009_account_admin", kMigration0009Sql},
      {"0010_up366_users", kMigration0010Sql},
  }});
}

HealthStats Database::get_stats() {
  pg::conn c(pool_);
  auto cnt = db::overview_counts(c);
  return {
      cnt.reports, cnt.sections, cnt.questions, cnt.wrong_questions,
      cnt.events, cnt.views, cnt.exports,
      pool_.stats(), wb_->stats(),
  };
}

json Database::list_reports(const std::string& query, int limit, int offset) {
  limit = std::clamp(limit, 1, 200);
  offset = std::max(0, offset);
  std::vector<db::list_reports_row> rows;
  std::int64_t total = 0;
  {
    pg::conn c(pool_);
    auto f = report_filter(query);
    rows = db::list_reports(c, {.limit = limit, .offset = offset, .filter = f});
    total = db::count_reports(c, f).total;
  }
  json items = json::array();
  for (const auto& r : rows) {
    items.push_back({
        {"id", r.id}, {"sourceKey", r.source_key ? json(*r.source_key) : json(nullptr)},
        {"title", r.title}, {"sourceUrl", r.source_url}, {"tags", r.tags}, {"notes", r.notes},
        {"score", r.score ? json(*r.score) : json(nullptr)},
        {"fullScore", r.full_score ? json(*r.full_score) : json(nullptr)},
        {"viewCount", r.view_count}, {"exportCount", r.export_count},
        {"createdAt", fmt_ts(r.created_at)}, {"updatedAt", fmt_ts(r.updated_at)},
        {"questionCount", r.question_count}, {"wrongCount", r.wrong_count},
    });
  }
  return {{"items", std::move(items)}, {"total", total}, {"limit", limit}, {"offset", offset}};
}

bool Database::create_account(const std::string& username, const std::string& password_hash,
                              const std::string& token_hash) {
  return pool_.transact([&](pg::conn& c) {
    const auto account = db::create_account(c, {.username = username, .password_hash = password_hash});
    if (!account) return false;
    db::create_session(c, {.token_hash = token_hash, .account_id = account->id});
    return true;
  });
}

std::optional<AccountCredentials> Database::account_credentials(const std::string& username) {
  pg::conn c(pool_);
  if (auto account = db::account_credentials(c, username); account && account->password_hash)
    return AccountCredentials{account->id, std::move(*account->password_hash)};
  return std::nullopt;
}

bool Database::create_session(int64_t account_id, const std::string& token_hash) {
  return pool_.transact([&](pg::conn& c) {
    if (!db::lock_enabled_account(c, account_id)) return false;
    db::create_session(c, {.token_hash = token_hash, .account_id = account_id});
    return true;
  });
}

std::optional<Account> Database::session_account(const std::string& token_hash) {
  pg::conn c(pool_);
  if (auto account = db::session_account(c, token_hash); account && account->username)
    return Account{account->id, std::move(*account->username), account->is_admin};
  return std::nullopt;
}

void Database::delete_session(const std::string& token_hash) {
  pg::conn c(pool_);
  db::delete_session(c, token_hash);
}

void Database::delete_expired_sessions() {
  pg::conn c(pool_);
  db::delete_expired_sessions(c);
}

json Database::list_accounts(const std::string& search, int offset) {
  constexpr int limit = 20;
  pg::conn c(pool_);
  auto rows = db::list_accounts(c, {.search = search, .limit = limit + 1, .offset = offset});
  const bool has_more = rows.size() > limit;
  if (has_more) rows.pop_back();
  auto items = json::array();
  for (const auto& row : rows) {
    items.push_back({{"id", std::to_string(row.id)}, {"username", *row.username},
                     {"isAdmin", row.is_admin}, {"disabled", row.disabled},
                     {"bindingCount", row.binding_count}});
  }
  return {{"items", std::move(items)}, {"limit", limit}, {"hasMore", has_more}};
}

AccountChange Database::grant_admin(const std::string& username) {
  return pool_.transact([&](pg::conn& c) {
    const auto account = db::lock_account_by_username(c, username);
    if (!account) return AccountChange::not_found;
    if (account->disabled) return AccountChange::conflict;
    if (!account->is_admin) {
      db::update_account_admin(c, {.is_admin = true, .id = account->id});
      db::delete_account_sessions(c, account->id);
    }
    return AccountChange::ok;
  });
}

AccountChange Database::change_account(int64_t actor_id, const std::string& actor_token_hash,
                                       int64_t target_id, AccountAction action) {
  if (actor_id == target_id) return AccountChange::conflict;
  return pool_.transact([&](pg::conn& c) {
    // Lock both rows in ID order so concurrent administrators cannot demote each other.
    const auto rows = db::lock_accounts_for_admin_action(c, {.actor_id = actor_id, .target_id = target_id});
    const auto actor = db::session_account(c, actor_token_hash);
    if (!actor || actor->id != actor_id || !actor->is_admin) return AccountChange::forbidden;
    const auto target = std::ranges::find(rows, target_id, &db::lock_accounts_for_admin_action_row::id);
    if (target == rows.end()) return AccountChange::not_found;

    switch (action) {
      case AccountAction::grant_admin:
      case AccountAction::revoke_admin: {
        const bool grant = action == AccountAction::grant_admin;
        if (grant && target->disabled) return AccountChange::conflict;
        if (target->is_admin == grant) return AccountChange::ok;
        db::update_account_admin(c, {.is_admin = grant, .id = target_id});
        break;
      }
      case AccountAction::disable:
      case AccountAction::enable: {
        const bool disable = action == AccountAction::disable;
        if (disable && target->is_admin) return AccountChange::conflict;
        if (target->disabled == disable) return AccountChange::ok;
        db::update_account_disabled(c, {.disabled = disable, .id = target_id});
        if (!disable) return AccountChange::ok;
        break;
      }
      case AccountAction::revoke_sessions:
        break;
    }
    db::delete_account_sessions(c, target_id);
    return AccountChange::ok;
  });
}

std::vector<int64_t> Database::bound_up366_uids(int64_t account_id) {
  pg::conn c(pool_);
  std::vector<int64_t> uids;
  for (const auto& binding : db::bound_up366_uids(c, account_id)) uids.push_back(binding.up366_uid);
  return uids;
}

std::optional<std::string> Database::bound_cookie(int64_t account_id, int64_t uid) {
  pg::conn c(pool_);
  if (auto binding = db::bound_cookie(c, {.account_id = account_id, .up366_uid = uid}))
    return binding->up366_cookie;
  return std::nullopt;
}

bool Database::upsert_up366_binding(int64_t account_id, int64_t uid, const std::string& encrypted_cookie) {
  pg::conn c(pool_);
  return db::upsert_up366_binding(c, {.up366_uid = uid, .account_id = account_id,
                                    .up366_cookie = encrypted_cookie}).has_value();
}

std::optional<int64_t> Database::cached_report_id(int64_t account_id, const std::string& cache_key) {
  pg::conn c(pool_);
  auto report = db::cached_report_id(c, {.source_key = cache_key, .account_id = account_id});
  if (report) return report->id;
  return std::nullopt;
}

void Database::delete_expired_assignment_cache() {
  pg::conn c(pool_);
  db::delete_expired_assignment_cache(c);
}

std::optional<json> Database::get_report(int64_t id, int64_t account_id) {
  std::optional<db::report_by_id_row> rep;
  std::vector<db::sections_by_report_row> secs;
  std::vector<db::questions_by_report_row> qs;
  pool_.transact([&](pg::conn& c) {
    c.exec(pg::sql{"SET TRANSACTION ISOLATION LEVEL REPEATABLE READ, READ ONLY"});
    if (!(rep = db::report_by_id(c, {.id = id, .account_id = account_id}))) return;
    secs = db::sections_by_report(c, id);
    qs = db::questions_by_report(c, id);
  });
  if (!rep) return std::nullopt;
  auto views = rep->view_count, exports = rep->export_count;
  try { views = wb_->get<db::reports::view_count>(rep->id); exports = wb_->get<db::reports::export_count>(rep->id); } catch (const pg::error&) {}
  json out = {
      {"id", rep->id}, {"sourceKey", rep->source_key ? json(*rep->source_key) : json(nullptr)},
      {"title", rep->title}, {"sourceUrl", rep->source_url}, {"tags", rep->tags}, {"notes", rep->notes},
      {"score", rep->score ? json(*rep->score) : json(nullptr)},
      {"fullScore", rep->full_score ? json(*rep->full_score) : json(nullptr)},
      {"viewCount", views}, {"exportCount", exports},
      {"createdAt", fmt_ts(rep->created_at)}, {"updatedAt", fmt_ts(rep->updated_at)},
      {"sections", json::array()},
  };
  std::unordered_map<std::int64_t, std::size_t> sec_idx;
  for (std::size_t i = 0; i < secs.size(); ++i) {
    sec_idx[secs[i].id] = i;
    out["sections"].push_back({{"title", secs[i].title}, {"questions", json::array()}});
  }
  std::int64_t total_q = 0, wrong_q = 0;
  for (const auto& q : qs) {
    auto it = sec_idx.find(q.section_id);
    if (it == sec_idx.end()) continue;
    total_q++; if (q.is_wrong) wrong_q++;
    out["sections"][it->second]["questions"].push_back(question_json(q));
  }
  out["questionCount"] = total_q;
  out["wrongCount"] = wrong_q;
  return out;
}

int64_t Database::upsert_report(const json& payload, int64_t account_id, const std::string& cache_key) {
  if (!payload.is_object()) throw std::invalid_argument("Report payload must be a JSON object");
  std::string title = jstr(payload, "title", "未命名练习报告");
  if (title.empty()) title = "未命名练习报告";
  std::string sk = jstr(payload, "sourceKey"), surl = jstr(payload, "sourceUrl");
  if (!cache_key.empty()) sk = cache_key;
  else if (sk.starts_with("up366-cache:")) throw std::invalid_argument("Reserved source key");
  std::string tags = jstr(payload, "tags"), notes = jstr(payload, "notes");
  auto score = jnum(payload, "score"), full_score = jnum(payload, "fullScore");

  json sections = payload.value("sections", json::array());
  if (!sections.is_array()) sections = json::array();
  if (sections.empty() && payload.contains("questions") && payload["questions"].is_array())
    sections.push_back({{"title", "题目"}, {"questions", payload["questions"]}});

  double ss = 0, sf = 0; bool hs = false, hf = false;
  for (const auto& s : sections)
    if (s.is_object() && s.contains("questions") && s["questions"].is_array())
      for (const auto& q : s["questions"]) {
        if (auto v = jnum(q, "score")) { ss += *v; hs = true; }
        if (auto v = jnum(q, "fullScore")) { sf += *v; hf = true; }
      }
  if (!score && hs) score = ss;
  if (!full_score && hf) full_score = sf;

  return pool_.transact([&](pg::conn& c) -> std::int64_t {
    auto id = db::upsert_report(c, {
        .source_key = sk, .title = title, .source_url = surl, .tags = tags, .notes = notes,
        .has_score = score.has_value(), .score = score.value_or(0.0),
        .has_full_score = full_score.has_value(), .full_score = full_score.value_or(0.0),
        .temporary = !cache_key.empty(), .account_id = account_id,
    }).id;
    db::delete_sections_by_report(c, id);

    std::vector<db::questions::write> batch;
    std::int32_t sord = 0;
    for (const auto& sec : sections) {
      if (!sec.is_object()) continue;
      std::string stitle = jstr(sec, "title", "题目");
      auto sid = db::insert_section(c, {.report_id = id, .ord = sord++, .title = stitle}).id;
      if (!sec.contains("questions") || !sec["questions"].is_array()) continue;
      std::int32_t qord = 0;
      for (const auto& q : sec["questions"]) {
        if (!q.is_object()) continue;
        auto qs = jnum(q, "score"), qf = jnum(q, "fullScore");
        json blanks = q.contains("blanks") && q["blanks"].is_array() ? q["blanks"] : json::array();
        json opts = q.contains("options") && q["options"].is_array() ? q["options"] : json::array();
        auto fq = format_question(q, stitle);
        db::questions::write w;
        w.report_id = id; w.section_id = sid; w.ord = qord++;
        w.q_number = jstr(q, "number"); w.q_type = jstr(q, "type");
        w.full_score = qf; w.score = qs;
        w.full_score_text = jstr(q, "fullScoreText"); w.score_text = jstr(q, "scoreText");
        w.knowledge_text = jstr(q, "knowledgeText", jstr(q, "knowledge"));
        w.is_wrong = fq.is_wrong; w.stem = fq.stem; w.stem_blank = fq.stem_blank;
        w.blanks_json = pg::jsonb{blanks.dump()}; w.options_json = pg::jsonb{opts.dump()};
        w.answer = fq.answer; w.analysis = fq.analysis;
        w.question_kind = fq.kind;
        w.formatted_json = pg::jsonb{fq.structured.dump()};
        batch.push_back(std::move(w));
      }
    }
    if (!batch.empty()) pg::insert_all(c, batch);
    return id;
  });
}

bool Database::update_report_meta(int64_t id, const json& patch) {
  return pool_.transact([&](pg::conn& c) {
    auto cur = db::report_by_id(c, {.id = id, .account_id = 0});
    if (!cur) return false;
    db::update_report_meta(c, {
        .title = patch.contains("title") && patch["title"].is_string() ? patch["title"].get<std::string>() : cur->title,
        .tags = patch.contains("tags") && patch["tags"].is_string() ? patch["tags"].get<std::string>() : cur->tags,
        .notes = patch.contains("notes") && patch["notes"].is_string() ? patch["notes"].get<std::string>() : cur->notes,
        .id = id,
    });
    return true;
  });
}

bool Database::delete_report(int64_t id) {
  pg::conn c(pool_);
  return db::delete_report(c, id) > 0;
}

void Database::record_view(int64_t id) {
  db::report_events::write ev; ev.report_id = id; ev.event_type = "view"; ev.detail = "";
  wb_->submit(pg::posting{}.insert(ev).add<db::reports::view_count>(1, id));
}

void Database::record_export(int64_t id, const std::string& format, const std::string& scope) {
  db::report_events::write ev; ev.report_id = id; ev.event_type = "export"; ev.detail = format + ":" + scope;
  wb_->submit(pg::posting{}.insert(ev).add<db::reports::export_count>(1, id));
}

void Database::flush() { wb_->flush(); }

json Database::list_source_keys() {
  pg::conn c(pool_);
  json out = json::array();
  for (const auto& r : db::all_source_keys(c)) {
    if (r.source_key) out.push_back({{"id", r.id}, {"sourceKey", *r.source_key}, {"title", r.title}});
  }
  return out;
}

json Database::get_overview() {
  json kinds = json::array(), runs = json::array();
  db::overview_counts_row cnt{};
  {
    pg::conn c(pool_);
    db::expire_stale_sync_runs(c);
    cnt = db::overview_counts(c);
    for (const auto& k : db::question_kind_stats(c))
      kinds.push_back({{"kind", k.kind}, {"label", kind_label_of(k.kind)}, {"total", k.total}, {"wrong", k.wrong}});
    for (const auto& r : db::recent_sync_runs(c, 10))
      runs.push_back({
          {"id", r.id}, {"status", r.status}, {"total", r.total_items}, {"processed", r.processed_items},
          {"synced", r.synced_items}, {"skipped", r.skipped_items}, {"failed", r.failed_items},
          {"currentItem", r.current_item}, {"message", r.message},
          {"startedAt", fmt_ts(r.started_at)}, {"updatedAt", fmt_ts(r.updated_at)},
          {"finishedAt", r.finished_at ? json(fmt_ts(*r.finished_at)) : json(nullptr)},
      });
  }
  auto ps = pool_.stats();
  auto ws = wb_->stats();
  return {
      {"stats", {{"reports", cnt.reports}, {"sections", cnt.sections}, {"questions", cnt.questions},
                 {"wrongQuestions", cnt.wrong_questions}, {"events", cnt.events}, {"views", cnt.views}, {"exports", cnt.exports}}},
      {"pool", {{"open", ps.open}, {"idle", ps.idle}, {"waiting", ps.waiting}, {"borrows", ps.borrows}}},
      {"writeback", {{"backlog", ws.backlog}, {"committed", ws.committed}, {"lost", ws.lost}, {"replays", ws.replays}}},
      {"kinds", std::move(kinds)},
      {"syncRuns", std::move(runs)},
  };
}

json Database::list_formatted_questions(const std::string& kind, bool only_wrong, const std::string& query,
                                       int limit, int offset) {
  offset = std::max(0, offset);
  const auto filter = question_filter(kind, only_wrong, query);
  pg::conn c(pool_);
  json items = json::array();
  for (const auto& r : db::list_formatted_questions(c, {.limit = std::clamp(limit, 1, 500), .offset = offset, .filter = filter})) {
    json item = parse_obj(r.formatted_json);
    item["id"] = r.id;
    item["reportId"] = r.report_id;
    item["kind"] = r.question_kind;
    item["kindLabel"] = kind_label_of(r.question_kind);
    item["isWrong"] = r.is_wrong;
    items.push_back(std::move(item));
  }
  return items;
}

json Database::export_questions(const std::string& kind, bool only_wrong, const std::string& query) {
  json out = {{"title", "UP366 题目汇总"}, {"sections", json::array()}};
  std::int64_t section = 0;
  pg::conn c(pool_);
  for (const auto& q : db::export_questions(c, question_filter(kind, only_wrong, query))) {
    if (q.section_id != std::exchange(section, q.section_id))
      out["sections"].push_back({{"title", q.report_title + " · " + q.section_title}, {"questions", json::array()}});
    out["sections"].back()["questions"].push_back(question_json(q));
  }
  return out;
}

int64_t Database::reformat_all() {
  constexpr std::int32_t kBatch = 500;
  std::int64_t updated = 0;
  for (std::int32_t offset = 0; ; offset += kBatch) {
    pg::conn c(pool_);
    auto rows = db::list_questions_for_reformat(c, {.limit = kBatch, .offset = offset});
    if (rows.empty()) break;
    for (const auto& r : rows) {
      json prev = parse_obj(r.formatted_json);
      json raw = {
          {"number", r.q_number}, {"type", r.q_type},
          {"fullScore", r.full_score ? json(*r.full_score) : json(nullptr)},
          {"score", r.score ? json(*r.score) : json(nullptr)},
          {"fullScoreText", r.full_score_text}, {"scoreText", r.score_text},
          {"knowledgeText", r.knowledge_text}, {"isWrong", r.is_wrong},
          {"stem", r.stem}, {"stemBlank", r.stem_blank},
          {"blanks", parse_arr(r.blanks_json)}, {"options", parse_arr(r.options_json)},
          {"answer", r.answer}, {"analysis", r.analysis},
      };
      if (prev.contains("media")) raw["media"] = prev["media"];
      if (prev.contains("transcript")) raw["transcript"] = prev["transcript"];
      auto fq = format_question(raw, r.section_title);
      std::string next_json = fq.structured.dump();
      if (r.question_kind != fq.kind || r.formatted_json.text != next_json) {
        db::update_question_formatted(c, {.question_kind = fq.kind, .formatted_json = pg::jsonb{next_json}, .id = r.id});
        ++updated;
      }
    }
    if (static_cast<std::int32_t>(rows.size()) < kBatch) break;
  }
  return updated;
}

int64_t Database::update_sync_progress(const json& p) {
  std::int64_t id = jint64(p, "id", 0);
  std::string status = jstr(p, "status", "running");
  std::int32_t total = jint32(p, "total", 0), proc = jint32(p, "processed", 0);
  std::int32_t synced = jint32(p, "synced", 0), skip = jint32(p, "skipped", 0), fail = jint32(p, "failed", 0);
  std::string cur = jstr(p, "currentItem"), msg = jstr(p, "message");
  pg::conn c(pool_);
  db::expire_stale_sync_runs(c);
  if (id <= 0) {
    return db::create_sync_run(c, {.status = status, .total_items = total, .current_item = cur, .message = msg}).id;
  }
  auto affected = db::update_sync_run(c, {
      .status = status, .total_items = total, .processed_items = proc,
      .synced_items = synced, .skipped_items = skip, .failed_items = fail,
      .current_item = cur, .message = msg, .id = id,
  });
  return affected > 0 ? id : 0;
}

} // namespace up366
