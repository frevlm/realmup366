#pragma once

#include <optional>
#include <string>
#include "json.hpp"

namespace up366 {

using json = nlohmann::json;

struct ExportFile {
  std::string name;
  std::string mime;
  std::string body;
};
// A report (as parse_report_v2 gives it) as an md, html, tsv or json file; nothing for another format.
std::optional<ExportFile> export_report(json report, const std::string& format, bool only_wrong);

// Wrong choice and one-blank fill-in questions of a report as items for realtudy's
// POST /api/up366/items. Listening, media and other kinds stay behind.
json realtudy_items(const json& report);

} // namespace up366
