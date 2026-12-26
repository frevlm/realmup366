#pragma once

#include <optional>
#include <string>
#include "json.hpp"

using json = nlohmann::json;

namespace up366 {

struct FormattedQuestion {
  std::string kind;          // fill_blank | cloze_grammar | reading_7_choose_5 | error_correction | choice | listening | vocab | speaking | writing | generic
  std::string kind_label;    // Chinese display label
  std::string stem;
  std::string stem_blank;
  std::string answer;
  std::string analysis;
  bool is_wrong = false;
  json structured;           // normalized type-specific JSON payload
};

std::string kind_label_of(const std::string& kind);
FormattedQuestion format_question(const json& raw, const std::string& section_title);

struct ExportFile {
  std::string name;
  std::string mime;
  std::string body;
};
// A report (as Database::get_report gives it) as an md, html, tsv or json file; nothing for another format.
std::optional<ExportFile> export_report(json report, const std::string& format, bool only_wrong);

// Linear non-backtracking HTML parser for saved report1.up366.cn pages.
json parse_report_html(const std::string& html, const std::string& fallback_title = "");

} // namespace up366
