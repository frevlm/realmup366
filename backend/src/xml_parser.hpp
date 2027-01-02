#pragma once

#include <optional>
#include <string>
#include "json.hpp"

using json = nlohmann::json;

namespace up366::collector {

// Converts a UP366 /client/user/study-task/task-test/report-v2 JSON response
// into the normalized payload accepted by POST /api/reports.
// Returns std::nullopt when the task has no structured paperData (e.g. vocab PK).
std::optional<json> parse_report_v2(const json& report_json,
                                    const std::string& source_key,
                                    const std::string& fallback_title = "",
                                    const std::string& source_url = "");

// Choice and fill-in questions of a 错题订正 paper (correction/draw), each with
// its standard answers as [{id, score, text}]. Other question types are left out.
json parse_correction_paper(const std::string& paper_xml, const std::string& answer_xml);

// Public helpers exposed for unit testing.
std::string url_decode(const std::string& s);
std::string strip_html_text(const std::string& html);
std::string extract_transcript_from_attachment(const std::string& raw_attachment);

} // namespace up366::collector
