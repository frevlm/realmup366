#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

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

  json list_reports(const std::string& query, int limit, int offset);
  std::optional<int64_t> cached_report_id(const std::string& cache_key);
  void delete_expired_assignment_cache();
  std::optional<json> get_report(int64_t id);
  int64_t upsert_report(const json& payload, const std::string& cache_key = "");
  bool update_report_meta(int64_t id, const json& patch);
  bool delete_report(int64_t id);
  json list_source_keys();
  json get_overview();
  json list_formatted_questions(const std::string& kind, bool only_wrong, const std::string& query,
                                std::optional<int> limit = std::nullopt, int offset = 0);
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
