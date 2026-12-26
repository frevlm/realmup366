#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <pg/pg.hpp>
#include <pg/writeback.hpp>

#include "json.hpp"

using json = nlohmann::json;

namespace up366 {

struct HealthStats {
  int64_t report_count = 0;
  int64_t section_count = 0;
  int64_t question_count = 0;
  int64_t wrong_count = 0;
  int64_t event_count = 0;
  int64_t view_total = 0;
  int64_t export_total = 0;
  pg::pool_stats pool;
  pg::writeback_stats writeback;
};

struct Account {
  int64_t id;
  std::string username;
  bool is_admin;
};

struct AccountCredentials {
  int64_t id;
  std::string password_hash;
};

enum class AccountAction { grant_admin, revoke_admin, disable, enable, revoke_sessions };
enum class AccountChange { ok, not_found, forbidden, conflict };

class Database {
public:
  explicit Database(const std::string& dsn);
  ~Database();

  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  // Named idempotent migrations via pg::migrate (advisory lock + SHA-256).
  void migrate();

  // Direct COUNT(*) structural stats + pool & writeback telemetry.
  HealthStats get_stats();

  bool create_account(const std::string& username, const std::string& password_hash,
                      const std::string& token_hash);
  std::optional<AccountCredentials> account_credentials(const std::string& username);
  bool create_session(int64_t account_id, const std::string& token_hash);
  std::optional<Account> session_account(const std::string& token_hash);
  void delete_session(const std::string& token_hash);
  void delete_expired_sessions();
  json list_accounts(const std::string& search, int offset);
  AccountChange grant_admin(const std::string& username);
  AccountChange change_account(int64_t actor_id, const std::string& actor_token_hash,
                               int64_t target_id, AccountAction action);
  std::vector<int64_t> bound_up366_uids(int64_t account_id);
  std::optional<std::string> bound_cookie(int64_t account_id, int64_t uid);
  bool upsert_up366_binding(int64_t account_id, int64_t uid, const std::string& encrypted_cookie);

  json list_reports(const std::string& query, int limit, int offset);
  std::optional<int64_t> cached_report_id(int64_t account_id, const std::string& cache_key);
  void delete_expired_assignment_cache();
  std::optional<json> get_report(int64_t id, int64_t account_id = 0);
  int64_t upsert_report(const json& payload, int64_t account_id = 0, const std::string& cache_key = "");
  bool update_report_meta(int64_t id, const json& patch);
  bool delete_report(int64_t id);
  json list_source_keys();
  json get_overview();
  json list_formatted_questions(const std::string& kind, bool only_wrong, const std::string& query,
                                int limit, int offset);
  // Every saved question that fits, as one report with a section for each homework section.
  json export_questions(const std::string& kind = "", bool only_wrong = false, const std::string& query = "");
  int64_t reformat_all();
  int64_t update_sync_progress(const json& payload);

  // High-frequency counter mutations + audit log via atomic pg::posting.
  void record_view(int64_t report_id);
  void record_export(int64_t report_id, const std::string& format, const std::string& scope);

  void flush();

private:
  pg::pool pool_;
  std::unique_ptr<pg::writeback> wb_;
};

} // namespace up366
