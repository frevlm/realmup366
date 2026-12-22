#pragma once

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

struct ExportOptions {
  bool only_wrong = false;
  bool include_answers = true;
  bool include_my_answer = true;
  bool include_meta = true;
};

std::string kind_label_of(const std::string& kind);
FormattedQuestion format_question(const json& raw, const std::string& section_title);

// Export a flat list of normalized formatted questions (no report banners/scores).
std::string export_questions_md(const json& questions, const std::string& title);
std::string export_questions_html(const json& questions, const std::string& title);
std::string export_questions_tsv(const json& questions, const std::string& title);

// Export a full report with section structure and export options.
std::string sanitize_filename(const std::string& raw);
std::string export_markdown(const json& report, const ExportOptions& opts);
std::string export_printable_html(const json& report, const ExportOptions& opts);
std::string export_anki_tsv(const json& report, const ExportOptions& opts);
std::string export_filtered_json(const json& report, const ExportOptions& opts);

// Linear non-backtracking HTML parser for saved report1.up366.cn pages.
json parse_report_html(const std::string& html, const std::string& fallback_title = "");

} // namespace up366
