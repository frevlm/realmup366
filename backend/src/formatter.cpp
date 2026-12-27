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

std::string lower_ascii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(uc(c)));
  return s;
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

std::optional<double> jnum_opt(const json& o, const char* k) {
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

bool contains_any(const std::string& s, std::initializer_list<const char*> keys) {
  for (const char* k : keys) if (s.find(k) != std::string::npos) return true;
  return false;
}

bool has_word(const std::string& low, const char* word) {
  std::string_view w(word);
  for (size_t p = 0; (p = low.find(w, p)) != std::string::npos; ++p) {
    bool left_ok = (p == 0) || !std::isalnum(uc(low[p - 1]));
    size_t e = p + w.size();
    bool right_ok = (e == low.size()) || !std::isalnum(uc(low[e]));
    if (left_ok && right_ok) return true;
  }
  return false;
}

bool has_any_word(const std::string& low, std::initializer_list<const char*> words) {
  for (const char* w : words) if (has_word(low, w)) return true;
  return false;
}

std::string classify(const std::string& sec, const std::string& type, const json& opts, const json& blanks, const json& media) {
  std::string ctx = sec + " " + type;
  std::string low = lower_ascii(ctx);
  bool has_audio = media.is_object() && media.contains("audio") && media["audio"].is_array() && !media["audio"].empty();
  if (has_audio || contains_any(ctx, {"听力", "听后", "听对话", "听短文"}) || has_any_word(low, {"listen", "listening", "audio"}))
    return "listening";
  if (contains_any(ctx, {"短文改错", "改错"}) || has_word(low, "error correction"))
    return "error_correction";
  bool explicit_cloze = contains_any(ctx, {"语法填空", "短文填空"});
  if (contains_any(ctx, {"七选五", "7选5", "选填题", "还原句子"}) || (!explicit_cloze && opts.size() >= 6 && blanks.size() >= 3))
    return "reading_7_choose_5";
  if (explicit_cloze || (contains_any(ctx, {"填空"}) && blanks.size() >= 4 && opts.size() < 6))
    return "cloze_grammar";
  if (contains_any(ctx, {"词汇", "单词"}) || has_any_word(low, {"vocab", "vocabulary", "pk"}))
    return "vocab";
  if (contains_any(ctx, {"跟读", "朗读", "口语", "语音"}) || has_any_word(low, {"speak", "speaking", "read aloud"}))
    return "speaking";
  if (contains_any(ctx, {"写作", "作文", "书面表达", "翻译", "应用文", "读后续写"}) || has_any_word(low, {"writing", "essay"}))
    return "writing";
  if (contains_any(ctx, {"选择", "单选", "多选", "完形", "阅读理解"}) || (opts.size() >= 2 && opts.size() <= 5))
    return "choice";
  if (contains_any(ctx, {"填空", "拼写", "填词"}) || !blanks.empty())
    return "fill_blank";
  return "generic";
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

std::string kind_label_of(const std::string& kind) {
  if (kind == "fill_blank") return "填空题";
  if (kind == "cloze_grammar") return "语法填空";
  if (kind == "reading_7_choose_5") return "七选五";
  if (kind == "error_correction") return "短文改错";
  if (kind == "choice") return "选择/阅读";
  if (kind == "listening") return "听力题";
  if (kind == "vocab") return "词汇练习";
  if (kind == "speaking") return "口语题";
  if (kind == "writing") return "写作/翻译";
  return "其他题型";
}

FormattedQuestion format_question(const json& raw, const std::string& section_title) {
  FormattedQuestion fq;
  fq.stem = jstr(raw, "stem", jstr(raw, "stemMd"));
  fq.stem_blank = jstr(raw, "stemBlank", jstr(raw, "stemMdBlank", fq.stem));
  fq.answer = jstr(raw, "answer");
  fq.analysis = jstr(raw, "analysis");

  std::string qtype = jstr(raw, "type");
  json blanks = raw.contains("blanks") && raw["blanks"].is_array() ? raw["blanks"] : json::array();
  json opts = raw.contains("options") && raw["options"].is_array() ? raw["options"] : json::array();
  json media = raw.contains("media") && raw["media"].is_object() ? raw["media"] : json::object();

  fq.kind = classify(section_title, qtype, opts, blanks, media);

  bool has_bool_wrong = raw.contains("isWrong") && raw["isWrong"].is_boolean();
  bool wrong = has_bool_wrong ? raw["isWrong"].get<bool>() : false;
  if (!has_bool_wrong) {
    for (const auto& b : blanks) if (b.is_object() && jstr(b, "status") == "error") { wrong = true; break; }
    if (!wrong) {
      auto sc = jnum_opt(raw, "score"), fs = jnum_opt(raw, "fullScore");
      if (sc && fs) wrong = *sc < *fs;
    }
  }
  fq.is_wrong = wrong;

  if (!media.empty()) fq.extra["media"] = media;
  if (raw.contains("transcript") && raw["transcript"].is_string() && !raw["transcript"].get<std::string>().empty())
    fq.extra["transcript"] = raw["transcript"];
  return fq;
}

std::optional<ExportFile> export_report(json report, const std::string& format, bool only_wrong) {
  auto& sections = report["sections"].get_ref<json::array_t&>();
  for (auto& s : sections) {
    auto& questions = s["questions"].get_ref<json::array_t&>();
    if (only_wrong) std::erase_if(questions, [](const json& q) { return !q.value("isWrong", false); });
    for (auto& q : questions) q.erase("id");
  }
  std::erase_if(sections, [](const json& s) { return s["questions"].empty(); });

  const std::string name = jstr(report, "title"), suffix = only_wrong ? "（仅错题）" : "";
  const std::string file = sanitize_filename(name) + suffix + "." + format;
  if (format == "json") // the shape POST /api/reports takes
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
  static const std::regex blank(R"(_+\(\d+\)_+)"), numbered(R"(^\s*\d+\s*-\s*)"), separator(R"([,，、;；\s]+)");
  json items = json::array();
  for (const auto& section : report.value("sections", json::array())) {
    for (const auto& raw : section.value("questions", json::array())) {
      const auto q = format_question(raw, jstr(section, "title"));
      if (!q.is_wrong || q.extra.contains("media") || q.extra.contains("transcript")) continue;
      // The analysis ends with the teacher's comment, which may name the student.
      const auto comment = q.analysis.find("批注：");
      json body = {{"question", std::regex_replace(q.stem_blank, blank, "____")},
                   {"explain", trim(q.analysis.substr(0, comment))}, {"source", "up366"}};
      json answer = json::array();
      if (q.kind == "choice") {
        json options = json::array(), labels = json::array();
        for (const auto& option : raw.value("options", json::array())) {
          options.push_back(jstr(option, "content"));
          labels.push_back(jstr(option, "label"));
        }
        // "C", "A, C" or "AC"
        for (std::sregex_token_iterator it(q.answer.begin(), q.answer.end(), separator, -1), end; it != end; ++it) {
          const std::string token = *it;
          if (token.empty()) continue;
          const auto at = std::find(labels.begin(), labels.end(), token);
          if (at != labels.end()) { answer.push_back(at - labels.begin()); continue; }
          for (const char c : token) {
            const auto letter = std::find(labels.begin(), labels.end(), std::string(1, c));
            if (letter == labels.end()) { answer = json::array(); break; }
            answer.push_back(letter - labels.begin());
          }
          if (answer.empty()) break;
        }
        if (options.size() < 2) answer = json::array();
        body["kind"] = "choice";
        body["options"] = std::move(options);
      } else if (q.kind == "fill_blank" && raw.value("blanks", json::array()).size() <= 1) {
        // "1- who/that": every accepted answer
        const auto text = std::regex_replace(q.answer, numbered, "");
        for (size_t start = 0; start <= text.size();) {
          const auto stop = std::min(text.find('/', start), text.size());
          if (auto one = trim(text.substr(start, stop - start)); !one.empty()) answer.push_back(std::move(one));
          start = stop + 1;
        }
        if (body["question"].get<std::string>().find("____") == std::string::npos) answer = json::array();
        body["kind"] = "fill";
      }
      if (answer.empty()) continue;
      body["answer"] = std::move(answer);
      if (body["explain"] == "") body.erase("explain");
      items.push_back({{"subject", "en"}, {"body", std::move(body)}});
    }
  }
  return items;
}

} // namespace up366
