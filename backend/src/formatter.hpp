#pragma once

#include <string>
#include <vector>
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

struct ExportOptions {
  std::string kind;  // empty: every type
  bool only_wrong = false;
  bool include_answers = true;
  bool include_my_answer = true;
  bool include_meta = true;
};

std::string kind_label_of(const std::string& kind);
FormattedQuestion format_question(const json& raw, const std::string& section_title);

// Every export is one of these formats of a report: {title, sections: [{title, questions}]}, the
// questions as in GET /api/reports/:id. A collection of reports is given as one report.
struct ExportFormat {
  std::string name;  // the format= value and the file extension
  std::string mime;
  std::string (*render)(const json& report, const ExportOptions& opts);
};
const std::vector<ExportFormat>& export_formats();
std::string export_filename(const json& report, const ExportOptions& opts);  // without the extension

// Linear non-backtracking HTML parser for saved report1.up366.cn pages.
json parse_report_html(const std::string& html, const std::string& fallback_title = "");

} // namespace up366
