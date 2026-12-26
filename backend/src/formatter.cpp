#include "formatter.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <sstream>
#include <tuple>
#include <unordered_set>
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
      const size_t mid = s.find("](", i), end = s.find(')', mid);
      const std::string url = end == std::string::npos ? "" : trim(s.substr(mid + 2, end - mid - 2));
      if (is_safe_url(url)) {
        const size_t text = i + (image ? 2 : 5);
        o += image ? "<img src=\"" + esc_html(url) + "\" alt=\"" + esc_html(s.substr(text, mid - text)) + "\" style=\"max-width:100%\">"
                   : "<audio controls preload=\"none\" src=\"" + esc_html(url) + "\"></audio>";
        i = end + 1;
        continue;
      }
    }
    if (s[i] == '\n') o += "<br>";
    else o += esc_html(s.substr(i, 1));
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

std::string norm_blank_key(const std::string& raw) {
  std::string d;
  for (char c : raw) if (std::isdigit(uc(c))) d.push_back(c);
  return d.empty() ? trim(raw) : d;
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

bool is_ans_delim(char c) {
  return c == ',' || c == ';' || c == '|' || c == '\n' || c == '\r';
}

bool is_utf8_delim(const std::string& s, size_t p, size_t& len) {
  if (is_ans_delim(s[p])) { len = 1; return true; }
  if (!s.compare(p, 3, "，") || !s.compare(p, 3, "；")) { len = 3; return true; }
  return false;
}

// Matches a blank marker like "1-", "1.", "1:", "1：", "(1)" at a safe left boundary.
// Rejects timestamps (10:30) and decimals (3.14).
bool match_blank_marker(const std::string& s, size_t pos, std::string& key, size_t& after) {
  if (pos > 0) {
    char prev = s[pos - 1];
    bool ok_prev = std::isspace(uc(prev)) || is_ans_delim(prev);
    if (!ok_prev && pos >= 3 && (!s.compare(pos - 3, 3, "，") || !s.compare(pos - 3, 3, "；"))) ok_prev = true;
    if (!ok_prev) return false;
  }
  size_t i = pos;
  bool paren = false;
  if (i < s.size() && s[i] == '(') { paren = true; ++i; }
  size_t ds = i;
  while (i < s.size() && std::isdigit(uc(s[i]))) ++i;
  if (i == ds || i - ds > 3) return false;
  std::string num = s.substr(ds, i - ds);
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  if (paren) {
    if (i >= s.size() || s[i] != ')') return false;
    ++i;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    if (i < s.size() && (s[i] == '-' || s[i] == '.' || s[i] == ':')) ++i;
    else if (i + 3 <= s.size() && !s.compare(i, 3, "：")) i += 3;
  } else {
    if (i >= s.size()) return false;
    char sep = s[i];
    if (sep == '-' || sep == '.' || sep == ':') {
      if ((sep == '.' || sep == ':') && i + 1 < s.size() && std::isdigit(uc(s[i + 1]))) return false;
      ++i;
    } else if (i + 3 <= s.size() && !s.compare(i, 3, "：")) {
      i += 3;
    } else {
      return false;
    }
  }
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  if (i >= s.size()) return false;
  key = norm_blank_key(num);
  after = i;
  return true;
}

json parse_answer_map(const std::string& answer) {
  json map = json::object();
  size_t i = 0, n = answer.size();
  while (i < n) {
    size_t dlen = 0;
    if (std::isspace(uc(answer[i])) || is_utf8_delim(answer, i, dlen)) {
      i += dlen ? dlen : 1;
      continue;
    }
    std::string key; size_t vs = 0;
    if (!match_blank_marker(answer, i, key, vs)) {
      ++i;
      continue;
    }
    size_t j = vs;
    while (j < n) {
      size_t dl = 0;
      if (is_utf8_delim(answer, j, dl)) break;
      std::string next_k; size_t next_v = 0;
      if (j > vs && match_blank_marker(answer, j, next_k, next_v)) break;
      ++j;
    }
    std::string val = trim(answer.substr(vs, j - vs));
    if (!val.empty()) map[key] = val;
    i = j;
  }
  return map;
}

bool is_ignored_hint(const std::string& low) {
  static const std::unordered_set<std::string> kStop = {
      "usa", "uk", "us", "note", "notes", "para", "paragraph", "etc", "eg", "ie",
      "fig", "figure", "ref", "adj", "adv", "vt", "vi", "prep", "conj", "pron",
      "num", "art", "int", "pl", "sing", "sb", "sth", "formal", "informal", "br",
      "am", "line", "lines", "page", "pages", "example", "hint", "tip", "sec", "ch",
  };
  if (kStop.count(low)) return true;
  for (const char* p : {"para ", "paragraph ", "note ", "line ", "page ", "ch ", "see ", "fig ", "sec "})
    if (low.rfind(p, 0) == 0) return true;
  return false;
}

json extract_hints(const std::string& stem) {
  json hints = json::array();
  for (size_t i = 0; i < stem.size(); ++i) {
    if (stem[i] != '(') continue;
    size_t close = stem.find(')', i + 1);
    if (close == std::string::npos || close - i - 1 > 32) continue;
    std::string raw = trim(stem.substr(i + 1, close - i - 1));
    if (raw.empty() || !std::isalpha(uc(raw[0]))) continue;
    bool valid = true;
    for (char c : raw) if (!std::isalpha(uc(c)) && c != ' ' && c != '\'' && c != '-') { valid = false; break; }
    if (!valid) continue;
    if (raw.size() == 1) {
      size_t l = i; while (l > 0 && std::isspace(uc(stem[l - 1]))) --l;
      size_t r = close + 1; while (r < stem.size() && std::isspace(uc(stem[r]))) ++r;
      bool adj = (l > 0 && stem[l - 1] == '_') || (r < stem.size() && stem[r] == '_');
      if (adj && (raw == "a" || raw == "I")) hints.push_back(raw);
    } else if (!is_ignored_hint(lower_ascii(raw))) {
      hints.push_back(raw);
    }
    i = close;
  }
  return hints;
}

void append_utf8(std::string& out, std::uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
  if (cp < 0x80) out.push_back(static_cast<char>(cp));
  else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

std::string decode_entities(const std::string& s) {
  std::string o; o.reserve(s.size());
  for (size_t i = 0; i < s.size(); ) {
    if (s[i] == '&') {
      size_t semi = s.find(';', i + 1);
      if (semi != std::string::npos && semi - i <= 12) {
        std::string_view ent(s.data() + i + 1, semi - i - 1);
        if (ent == "nbsp") { o.push_back(' '); i = semi + 1; continue; }
        if (ent == "amp") { o.push_back('&'); i = semi + 1; continue; }
        if (ent == "lt") { o.push_back('<'); i = semi + 1; continue; }
        if (ent == "gt") { o.push_back('>'); i = semi + 1; continue; }
        if (ent == "quot") { o.push_back('"'); i = semi + 1; continue; }
        if (ent == "apos") { o.push_back('\''); i = semi + 1; continue; }
        if (ent == "ldquo") { o += "\xE2\x80\x9C"; i = semi + 1; continue; }
        if (ent == "rdquo") { o += "\xE2\x80\x9D"; i = semi + 1; continue; }
        if (ent == "lsquo") { o += "\xE2\x80\x98"; i = semi + 1; continue; }
        if (ent == "rsquo") { o += "\xE2\x80\x99"; i = semi + 1; continue; }
        if (ent == "mdash") { o += "\xE2\x80\x94"; i = semi + 1; continue; }
        if (ent == "ndash") { o += "\xE2\x80\x93"; i = semi + 1; continue; }
        if (ent == "hellip") { o += "\xE2\x80\xA6"; i = semi + 1; continue; }
        if (ent == "times") { o += "\xC3\x97"; i = semi + 1; continue; }
        if (ent == "divide") { o += "\xC3\xB7"; i = semi + 1; continue; }
        if (ent == "minus") { o += "\xE2\x88\x92"; i = semi + 1; continue; }
        if (ent == "deg") { o += "\xC2\xB0"; i = semi + 1; continue; }
        if (ent == "copy") { o += "\xC2\xA9"; i = semi + 1; continue; }
        if (ent == "plusmn") { o += "\xC2\xB1"; i = semi + 1; continue; }
        if (ent.size() >= 2 && ent[0] == '#') {
          bool hex = (ent[1] == 'x' || ent[1] == 'X');
          size_t d0 = hex ? 2 : 1;
          std::uint32_t cp = 0; bool ok = d0 < ent.size();
          for (size_t k = d0; k < ent.size() && ok; ++k) {
            char c = ent[k];
            if (hex && std::isxdigit(uc(c))) cp = cp * 16 + (std::isdigit(uc(c)) ? c - '0' : (std::tolower(uc(c)) - 'a' + 10));
            else if (!hex && std::isdigit(uc(c))) cp = cp * 10 + (c - '0');
            else ok = false;
            if (cp > 0x10FFFF) ok = false;
          }
          if (ok) { append_utf8(o, cp); i = semi + 1; continue; }
        }
      }
    }
    o.push_back(s[i++]);
  }
  return o;
}

bool match_ci(const std::string& s, size_t p, std::string_view lit) {
  if (p + lit.size() > s.size()) return false;
  for (size_t i = 0; i < lit.size(); ++i)
    if (std::tolower(uc(s[p + i])) != std::tolower(uc(lit[i]))) return false;
  return true;
}

std::string strip_script_style(const std::string& html) {
  std::string o; o.reserve(html.size());
  for (size_t i = 0; i < html.size(); ) {
    if (html[i] == '<') {
      const char* tag = match_ci(html, i, "<script") ? "script" : (match_ci(html, i, "<style") ? "style" : nullptr);
      if (tag) {
        size_t tlen = std::string_view(tag).size();
        char next = (i + 1 + tlen < html.size()) ? html[i + 1 + tlen] : '\0';
        if (std::isspace(uc(next)) || next == '>' || next == '/') {
          size_t open_end = html.find('>', i + 1 + tlen);
          if (open_end == std::string::npos) break;
          std::string close_pat = std::string("</") + tag;
          size_t j = open_end + 1;
          while (j < html.size()) {
            size_t cp = html.find('<', j);
            if (cp == std::string::npos) { j = html.size(); break; }
            if (match_ci(html, cp, close_pat)) {
              size_t ce = html.find('>', cp + close_pat.size());
              j = (ce == std::string::npos) ? html.size() : ce + 1;
              break;
            }
            j = cp + 1;
          }
          i = j;
          continue;
        }
      }
    }
    o.push_back(html[i++]);
  }
  return o;
}

std::string strip_tags(const std::string& html) {
  std::string out; out.reserve(html.size());
  bool in = false;
  for (size_t i = 0; i < html.size(); ++i) {
    if (html[i] == '<') {
      if (match_ci(html, i, "<br") || match_ci(html, i, "</p>") || match_ci(html, i, "</div>") || match_ci(html, i, "</li>"))
        out.push_back('\n');
      in = true;
    } else if (html[i] == '>') in = false;
    else if (!in) out.push_back(html[i]);
  }
  out = decode_entities(out);
  std::string norm; norm.reserve(out.size());
  bool sp = false; int nl = 0;
  for (char c : out) {
    if (c == '\r') continue;
    if (c == '\n') { sp = false; if (++nl <= 2) norm.push_back('\n'); }
    else if (c == ' ' || c == '\t') { nl = 0; if (!sp) { norm.push_back(' '); sp = true; } }
    else { sp = false; nl = 0; norm.push_back(c); }
  }
  return trim(norm);
}

// Linear helper: locate `marker`, skip to closing '>', extract until `end_tag`.
std::string extract_after(const std::string& s, const std::string& marker, const std::string& end_tag, size_t from = 0, size_t* out_end = nullptr) {
  size_t p = s.find(marker, from);
  if (p == std::string::npos) return "";
  size_t gt = s.find('>', p + marker.size());
  if (gt == std::string::npos) return "";
  size_t e = s.find(end_tag, gt + 1);
  if (e == std::string::npos) return "";
  if (out_end) *out_end = e + end_tag.size();
  return strip_tags(s.substr(gt + 1, e - gt - 1));
}

std::string extract_labeled_text(const std::string& ch, const char* label) {
  size_t llen = std::string_view(label).size();
  for (size_t p = 0; (p = ch.find(label, p)) != std::string::npos; p += llen) {
    size_t q = p + llen;
    while (q < ch.size() && std::isspace(uc(ch[q]))) ++q;
    bool has_colon = (q < ch.size() && ch[q] == ':') || (q + 3 <= ch.size() && !ch.compare(q, 3, "："));
    if (!has_colon) continue;
    std::string val = extract_after(ch, "u3-question-text__question--text", "</div>", q);
    if (!val.empty()) return val;
  }
  return "";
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

// The student's answer: the graded blanks, or the line the collector puts under the stem.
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
       const auto field = [](const std::string& text) { return replace_all(render_rich_html(text), "\t", " ") + "\t"; };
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
  fq.kind_label = kind_label_of(fq.kind);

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

  json ans_map = parse_answer_map(fq.answer);
  json slots = json::array();
  for (const auto& b : blanks) {
    if (!b.is_object()) continue;
    std::string idx = norm_blank_key(jstr(b, "index"));
    slots.push_back({
        {"index", idx},
        {"userAnswer", jstr(b, "value")},
        {"expectedAnswer", ans_map.contains(idx) ? ans_map[idx] : json("")},
        {"status", jstr(b, "status", "unknown")},
    });
  }

  json norm_opts = json::array();
  for (const auto& o : opts) {
    if (!o.is_object()) continue;
    norm_opts.push_back({{"label", jstr(o, "label")}, {"text", jstr(o, "content", jstr(o, "text"))}});
  }

  fq.structured = {
      {"kind", fq.kind}, {"kindLabel", fq.kind_label}, {"section", section_title},
      {"number", jstr(raw, "number")}, {"prompt", fq.stem_blank},
      {"answer", fq.answer}, {"explanation", fq.analysis}, {"isWrong", fq.is_wrong},
  };
  if (!slots.empty()) fq.structured["blanks"] = slots;
  if (!ans_map.empty()) fq.structured["answerMap"] = ans_map;
  if (!norm_opts.empty()) fq.structured["options"] = norm_opts;
  if (fq.kind == "fill_blank" || fq.kind == "cloze_grammar") {
    json hints = extract_hints(fq.stem_blank);
    if (!hints.empty()) fq.structured["hints"] = hints;
  }
  if (!media.empty()) fq.structured["media"] = media;
  if (raw.contains("transcript") && raw["transcript"].is_string() && !raw["transcript"].get<std::string>().empty())
    fq.structured["transcript"] = raw["transcript"];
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

json parse_report_html(const std::string& raw_html, const std::string& fallback_title) {
  std::string html = strip_script_style(raw_html);
  json res = {{"title", fallback_title.empty() ? "导入的 HTML 报告" : fallback_title}, {"sections", json::array()}};
  if (size_t bp = html.find("back-dest"); bp != std::string::npos) {
    if (size_t gt = html.find('>', bp); gt != std::string::npos) {
      if (size_t lt = html.find('<', gt + 1); lt != std::string::npos) {
        std::string t = strip_tags(html.substr(gt + 1, lt - gt - 1));
        if (!t.empty()) res["title"] = t;
      }
    }
  }
  std::vector<size_t> pos;
  for (size_t p = 0; (p = html.find("ques-answer-item", p)) != std::string::npos; p += 16) pos.push_back(p);
  json* cur = nullptr;
  for (size_t i = 0; i < pos.size(); ++i) {
    std::string ch = html.substr(pos[i], (i + 1 < pos.size() ? pos[i + 1] : html.size()) - pos[i]);
    if (ch.find("stem_content") != std::string::npos && ch.find("container__single-question") == std::string::npos) {
      std::string stitle = extract_after(ch, "stem_content", "</b>");
      if (!stitle.empty()) {
        res["sections"].push_back({{"title", stitle}, {"questions", json::array()}});
        cur = &res["sections"].back();
      }
      continue;
    }
    if (ch.find("container__single-question") == std::string::npos) continue;
    if (!cur) { res["sections"].push_back({{"title", "题目"}, {"questions", json::array()}}); cur = &res["sections"].back(); }
    std::string num;
    if (size_t ip = ch.find("info-item"); ip != std::string::npos) {
      if (size_t pr = ch.find("primary", ip); pr != std::string::npos)
        num = extract_after(ch, "<span", "</span>", pr);
    }
    std::string stem = extract_after(ch, "u3-question-text__question--text", "</div>");
    std::string ans = extract_labeled_text(ch, "答案");
    std::string ana = extract_labeled_text(ch, "解析");
    json opts = json::array();
    for (size_t op = 0; (op = ch.find("u3-option__label", op)) != std::string::npos; ) {
      size_t after_lbl = op;
      std::string lbl = extract_after(ch, "u3-option__label", "</div>", op, &after_lbl);
      size_t cp = ch.find("u3-option__content", after_lbl);
      if (cp == std::string::npos) break;
      size_t after_cnt = cp;
      std::string content = extract_after(ch, "u3-question-text__question--text", "</div>", cp, &after_cnt);
      opts.push_back({{"label", lbl}, {"content", content}});
      if (after_cnt == cp) break;
      op = std::max(after_cnt, op + 1);
    }
    if (!stem.empty() || !ans.empty()) {
      (*cur)["questions"].push_back({
          {"number", num}, {"isWrong", ch.find("is-error") != std::string::npos},
          {"stem", stem}, {"stemBlank", stem}, {"blanks", json::array()},
          {"options", std::move(opts)}, {"answer", ans}, {"analysis", ana},
      });
    }
  }
  return res;
}

} // namespace up366
