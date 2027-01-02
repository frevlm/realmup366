#include "formatter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <regex>
#include <sstream>
#include <tuple>
#include <vector>

namespace up366 {
namespace {

unsigned char uc(char c) { return static_cast<unsigned char>(c); }

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(uc(s[a]))) ++a;
  while (b > a && std::isspace(uc(s[b - 1]))) --b;
  return s.substr(a, b - a);
}

std::string replace_all(std::string s, const std::string& f, const std::string& t) {
  if (f.empty()) return s;
  for (size_t p = 0; (p = s.find(f, p)) != std::string::npos; p += t.size()) s.replace(p, f.size(), t);
  return s;
}

std::string jstr(const json& o, const char* k, const std::string& def = "") {
  if (!o.is_object() || !o.contains(k) || o[k].is_null()) return def;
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

std::string esc_html(const std::string& s) {
  std::string o; o.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      case '\'': o += "&#39;"; break;
      default: o.push_back(c); break;
    }
  }
  return o;
}

bool is_safe_url(const std::string& url) {
  if (url.empty()) return false;
  if (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) return true;
  return url[0] == '/' && (url.size() == 1 || url[1] != '/');
}

// Escapes HTML and turns ![alt](url) into a picture and 🔊[title](url) into a player.
std::string render_rich_html(const std::string& s) {
  std::string o; o.reserve(s.size() + 16);
  for (size_t i = 0; i < s.size(); ) {
    const bool image = s.compare(i, 2, "![") == 0;
    if (image || s.compare(i, 5, "🔊[") == 0) {
      const size_t mid = s.find("](", i);
      const size_t end = mid == std::string::npos ? std::string::npos : s.find(')', mid + 2);
      const std::string url = end == std::string::npos ? "" : trim(s.substr(mid + 2, end - mid - 2));
      if (is_safe_url(url)) {
        const size_t text = i + (image ? 2 : 5);
        o += image ? "<img src=\"" + esc_html(url) + "\" alt=\"" + esc_html(s.substr(text, mid - text)) + "\" style=\"max-width:100%\">"
                   : "<audio controls preload=\"none\" src=\"" + esc_html(url) + "\"></audio>";
        i = end + 1;
        continue;
      }
    }
    switch (s[i]) {
      case '\n': o += "<br>"; break;
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      case '\'': o += "&#39;"; break;
      default: o.push_back(s[i]); break;
    }
    ++i;
  }
  return o;
}

std::string sanitize_filename(const std::string& raw) {
  std::string o;
  for (unsigned char c : raw) {
    if (std::string("/\\:*?\"<>|\r\n").find(static_cast<char>(c)) != std::string::npos) o.push_back('_');
    else if (c != ' ' && c != '\t') o.push_back(static_cast<char>(c));
  }
  if (o.size() > 120) {
    size_t end = 120;
    while (end > 0 && (uc(o[end]) & 0xC0) == 0x80) --end;  // not inside a UTF-8 character
    o.resize(end);
  }
  return o.empty() ? "up366_report" : o;
}

std::string question_heading(const json& q) {
  std::string out = jstr(q, "number") + " · " + jstr(q, jstr(q, "type").empty() ? "kindLabel" : "type");
  if (q.value("isWrong", false)) out += " · 错题";
  for (const char* k : {"fullScoreText", "scoreText"})
    if (!jstr(q, k).empty()) out += " · " + jstr(q, k);
  return out;
}

// What is asked: media, transcript, question and options.
std::string question_text(const json& q) {
  std::string out;
  const json media = q.value("media", json::object());
  for (const auto& [key, mark, name] : {std::tuple{"audio", "🔊[", "title"}, std::tuple{"images", "![", "alt"}})
    for (const auto& m : media.value(key, json::array()))
      if (is_safe_url(jstr(m, "url"))) out += mark + jstr(m, name) + "](" + replace_all(jstr(m, "url"), ")", "%29") + ")\n";
  if (const auto transcript = jstr(q, "transcript"); !transcript.empty()) out += "听力原文：" + transcript + "\n\n";
  out += jstr(q, "stemBlank");
  for (const auto& op : q.value("options", json::array())) out += "\n" + jstr(op, "label") + ". " + jstr(op, "content");
  return out;
}

// The student's answer: the graded blanks, or the line the parser puts under the stem.
std::string my_answer(const json& q) {
  std::string out;
  for (const auto& b : q.value("blanks", json::array())) {
    const std::string status = jstr(b, "status");
    out += (out.empty() ? "" : ", ") + jstr(b, "index") + "- " + jstr(b, "value") +
           (status == "error" ? " ✗" : status == "right" ? " ✓" : "");
  }
  const std::string stem = jstr(q, "stem"), mark = "我的作答：";
  const size_t p = stem.rfind(mark);
  return out.empty() && p != std::string::npos ? stem.substr(p + mark.size()) : out;
}

std::string answer_text(const json& q) {
  std::string out;
  for (const auto& [label, text] : {std::pair{"我的作答：", my_answer(q)}, std::pair{"答案：", jstr(q, "answer")},
                                   std::pair{"解析：", jstr(q, "analysis")}})
    if (!text.empty()) out += (out.empty() ? "" : "\n") + (label + text);
  return out;
}

// How a format writes a title, a section and a question. JSON is the report itself.
struct Format {
  const char* name;
  const char* mime;
  std::string (*title)(const std::string& title);
  std::string (*section)(const std::string& title);
  std::string (*question)(const json& q, const std::string& title);
};

const Format kFormats[] = {
    {"md", "text/markdown",
     [](const std::string& t) { return "# " + t + "\n\n"; },
     [](const std::string& t) { return "## " + t + "\n\n"; },
     [](const json& q, const std::string&) {
       const auto answer = answer_text(q);
       return "### " + question_heading(q) + "\n\n" + replace_all(question_text(q), "\n", "  \n") + "\n\n" +
              (answer.empty() ? "" : "> " + replace_all(answer, "\n", "  \n> ") + "\n\n");
     }},
    {"html", "text/html",
     [](const std::string& t) {
       return "<!doctype html><html lang=\"zh-CN\"><meta charset=\"utf-8\"><title>" + esc_html(t) + R"html(</title><style>
body { max-width: 820px; margin: 0 auto; padding: 24px; font-family: system-ui, 'Microsoft YaHei', sans-serif; line-height: 1.7; color: #1e293b }
button { float: right }
h2 { padding: 7px 12px; font-size: 16px; background: #f1f5f9; border-left: 4px solid #2563eb }
h3 { font-size: 13px; color: #1d4ed8 }
article { padding: 4px 0 12px; border-bottom: 1px dashed #cbd5e1; break-inside: avoid }
.answer { margin-top: 8px; padding: 8px 12px; font-size: 14px; background: #f8fafc; border-left: 3px solid #94a3b8 }
@media print { button { display: none } body { padding: 0 } }
</style><button onclick="window.print()">打印 / 存为 PDF</button><h1>)html" + esc_html(t) + "</h1>\n";
     },
     [](const std::string& t) { return "<h2>" + esc_html(t) + "</h2>\n"; },
     [](const json& q, const std::string&) {
       const auto answer = answer_text(q);
       return "<article><h3>" + esc_html(question_heading(q)) + "</h3>" + render_rich_html(question_text(q)) +
              (answer.empty() ? "" : "<div class=\"answer\">" + render_rich_html(answer) + "</div>") + "</article>\n";
     }},
    // Anki notes: front, back, tags. Its fields are HTML.
    {"tsv", "text/tab-separated-values",
     [](const std::string&) { return std::string(); },
     [](const std::string&) { return std::string(); },
     [](const json& q, const std::string& t) {
       const auto field = [](const std::string& text) {
         return replace_all(replace_all(render_rich_html(text), "\r", ""), "\t", " ") + "\t";
       };
       return field(question_text(q)) + field(answer_text(q)) + "up366 " + jstr(q, "kind") + " " + sanitize_filename(t) +
              (q.value("isWrong", false) ? " wrong\n" : "\n");
     }},
};

} // namespace

std::optional<ExportFile> export_report(json report, const std::string& format, bool only_wrong) {
  auto& sections = report["sections"].get_ref<json::array_t&>();
  for (auto& s : sections) {
    auto& questions = s["questions"].get_ref<json::array_t&>();
    if (only_wrong) std::erase_if(questions, [](const json& q) { return !q.value("isWrong", false); });
  }
  std::erase_if(sections, [](const json& s) { return s["questions"].empty(); });

  const std::string name = jstr(report, "title"), suffix = only_wrong ? "（仅错题）" : "";
  const std::string file = sanitize_filename(name) + suffix + "." + format;
  if (format == "json")
    return ExportFile{file, "application/json", json{{"title", name + suffix}, {"sections", sections}}.dump(2)};
  for (const auto& f : kFormats) {
    if (f.name != format) continue;
    std::string body = f.title(name + suffix);
    for (const auto& s : sections) {
      body += f.section(jstr(s, "title"));
      for (const auto& q : s["questions"]) body += f.question(q, name);
    }
    return ExportFile{file, f.mime, std::move(body)};
  }
  return std::nullopt;
}

json realtudy_items(const json& report) {
  static const std::regex blank(R"(_+\(\d+\)_+)"), numbered(R"(^\d+- )"), slash(R"(\s*/\s*)");
  json items = json::array();
  for (const auto& section : report.value("sections", json::array())) {
    for (const auto& q : section.value("questions", json::array())) {
      const auto kind = jstr(q, "kind"), analysis = jstr(q, "analysis");
      const bool fill = kind == "fill_blank" && q.value("blanks", json::array()).size() <= 1;
      if (!q.value("isWrong", false) || q.contains("media") || q.contains("transcript") || (kind != "choice" && !fill))
        continue;
      // The analysis ends with the teacher's comment, which may name the student.
      json body = {{"kind", fill ? "fill" : "choice"}, {"question", std::regex_replace(jstr(q, "stemBlank"), blank, "____")},
                   {"explain", trim(analysis.substr(0, analysis.find("批注：")))}, {"source", "up366"}};
      json& answer = body["answer"] = json::array();
      if (fill) { // "1- who/that": every accepted answer
        const auto text = std::regex_replace(trim(jstr(q, "answer")), numbered, "");
        for (std::sregex_token_iterator it(text.begin(), text.end(), slash, -1), end; it != end; ++it)
          if (it->length()) answer.push_back(it->str());
        if (body["question"].get<std::string>().find("____") == std::string::npos) continue;
      } else { // "C" or "AC": the options' places
        std::string labels;
        for (const auto& option : q.value("options", json::array())) {
          body["options"].push_back(jstr(option, "content"));
          labels += jstr(option, "label").substr(0, 1);
        }
        for (const char c : jstr(q, "answer"))
          if (std::isupper(static_cast<unsigned char>(c)) && labels.find(c) != std::string::npos)
            answer.push_back(labels.find(c));
        if (labels.size() < 2) continue;
      }
      if (!answer.empty()) items.push_back({{"subject", "en"}, {"body", std::move(body)}});
    }
  }
  return items;
}

} // namespace up366
