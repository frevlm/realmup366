#include "xml_parser.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace up366::collector {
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

bool match_ci(const std::string& s, size_t p, std::string_view lit) {
  if (p + lit.size() > s.size()) return false;
  for (size_t i = 0; i < lit.size(); ++i)
    if (std::tolower(uc(s[p + i])) != std::tolower(uc(lit[i]))) return false;
  return true;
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

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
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
        if (ent.size() >= 2 && ent[0] == '#') {
          bool hex = (ent[1] == 'x' || ent[1] == 'X');
          size_t d0 = hex ? 2 : 1;
          std::uint32_t cp = 0; bool ok = d0 < ent.size();
          for (size_t k = d0; k < ent.size() && ok; ++k) {
            int hv = hex_val(ent[k]);
            if (hex && hv >= 0) cp = cp * 16 + static_cast<std::uint32_t>(hv);
            else if (!hex && std::isdigit(uc(ent[k]))) cp = cp * 10 + static_cast<std::uint32_t>(ent[k] - '0');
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

std::string unwrap_cdata(std::string s) {
  s = trim(s);
  // UP366 userAnswer XML occasionally wraps CDATA in stray single quotes: '<![CDATA[...]]>'
  if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') s = trim(s.substr(1, s.size() - 2));
  if (s.find("<![CDATA[") == std::string::npos) return decode_entities(s);
  std::string out;
  out.reserve(s.size());
  size_t pos = 0;
  while (pos < s.size()) {
    size_t start = s.find("<![CDATA[", pos);
    if (start == std::string::npos) {
      out += decode_entities(s.substr(pos));
      break;
    }
    if (start > pos) out += decode_entities(s.substr(pos, start - pos));
    size_t body = start + 9;
    size_t end = s.find("]]>", body);
    if (end == std::string::npos) {
      out += s.substr(body);
      break;
    }
    out += s.substr(body, end - body);
    pos = end + 3;
  }
  return out;
}

std::string get_attr(const std::string& open_tag, const std::string& name) {
  size_t i = 0;
  // Skip tag name
  while (i < open_tag.size() && !std::isspace(uc(open_tag[i])) && open_tag[i] != '>' && open_tag[i] != '/') ++i;
  while (i < open_tag.size()) {
    while (i < open_tag.size() && std::isspace(uc(open_tag[i]))) ++i;
    if (i >= open_tag.size() || open_tag[i] == '>' || open_tag[i] == '/') break;
    size_t ns = i;
    while (i < open_tag.size() && open_tag[i] != '=' && !std::isspace(uc(open_tag[i])) && open_tag[i] != '>' && open_tag[i] != '/') ++i;
    std::string aname = open_tag.substr(ns, i - ns);
    while (i < open_tag.size() && std::isspace(uc(open_tag[i]))) ++i;
    if (i >= open_tag.size() || open_tag[i] != '=') continue;
    ++i;
    while (i < open_tag.size() && std::isspace(uc(open_tag[i]))) ++i;
    if (i >= open_tag.size()) break;
    std::string val;
    if (open_tag[i] == '"' || open_tag[i] == '\'') {
      char q = open_tag[i++];
      size_t vs = i;
      while (i < open_tag.size() && open_tag[i] != q) ++i;
      val = open_tag.substr(vs, i - vs);
      if (i < open_tag.size()) ++i;
    } else {
      size_t vs = i;
      while (i < open_tag.size() && !std::isspace(uc(open_tag[i])) && open_tag[i] != '>') ++i;
      val = open_tag.substr(vs, i - vs);
    }
    if (aname == name) return decode_entities(val);
  }
  return "";
}

struct XmlNode {
  std::string open_tag;
  std::string inner;
};

// Finds direct occurrences of `<tag ...>...</tag>` (or self-closing `<tag .../>`) in `xml`,
// safely skipping `<![CDATA[...]]>` blocks and tracking nesting for the same tag name.
std::vector<XmlNode> find_tags(const std::string& xml, const std::string& tag) {
  std::vector<XmlNode> out;
  const std::string open_lit = "<" + tag;
  const std::string close_lit = "</" + tag;
  size_t i = 0, n = xml.size();
  while (i < n) {
    size_t lt = xml.find('<', i);
    if (lt == std::string::npos) break;
    if (xml.compare(lt, 9, "<![CDATA[") == 0) {
      size_t ce = xml.find("]]>", lt + 9);
      i = (ce == std::string::npos) ? n : ce + 3;
      continue;
    }
    if (xml.compare(lt, 4, "<!--") == 0) {
      size_t ce = xml.find("-->", lt + 4);
      i = (ce == std::string::npos) ? n : ce + 3;
      continue;
    }
    if (match_ci(xml, lt, open_lit)) {
      size_t after = lt + open_lit.size();
      char nc = (after < n) ? xml[after] : '\0';
      if (nc == '>' || nc == '/' || std::isspace(uc(nc))) {
        // Locate closing '>' outside quotes
        size_t p = after;
        char q = 0;
        while (p < n) {
          char c = xml[p];
          if (q) { if (c == q) q = 0; }
          else if (c == '"' || c == '\'') q = c;
          else if (c == '>') break;
          ++p;
        }
        if (p >= n) break;
        std::string otag = xml.substr(lt, p - lt + 1);
        size_t k = p;
        while (k > after && std::isspace(uc(xml[k - 1]))) --k;
        if (k > after && xml[k - 1] == '/') {
          out.push_back({std::move(otag), ""});
          i = p + 1;
          continue;
        }
        // Scan matching close tag with depth tracking
        size_t content_start = p + 1;
        size_t j = content_start;
        int depth = 1;
        while (j < n && depth > 0) {
          size_t next_lt = xml.find('<', j);
          if (next_lt == std::string::npos) { j = n; break; }
          if (xml.compare(next_lt, 9, "<![CDATA[") == 0) {
            size_t ce = xml.find("]]>", next_lt + 9);
            j = (ce == std::string::npos) ? n : ce + 3;
            continue;
          }
          if (xml.compare(next_lt, 4, "<!--") == 0) {
            size_t ce = xml.find("-->", next_lt + 4);
            j = (ce == std::string::npos) ? n : ce + 3;
            continue;
          }
          if (match_ci(xml, next_lt, close_lit)) {
            size_t ca = next_lt + close_lit.size();
            char cnc = (ca < n) ? xml[ca] : '\0';
            if (cnc == '>' || std::isspace(uc(cnc))) {
              size_t ce = xml.find('>', ca);
              if (ce == std::string::npos) { j = n; break; }
              --depth;
              if (depth == 0) {
                out.push_back({std::move(otag), xml.substr(content_start, next_lt - content_start)});
                i = ce + 1;
                break;
              }
              j = ce + 1;
              continue;
            }
          } else if (match_ci(xml, next_lt, open_lit)) {
            size_t oa = next_lt + open_lit.size();
            char onc = (oa < n) ? xml[oa] : '\0';
            if (onc == '>' || onc == '/' || std::isspace(uc(onc))) {
              size_t op = oa; char oq = 0;
              while (op < n) {
                char c = xml[op];
                if (oq) { if (c == oq) oq = 0; }
                else if (c == '"' || c == '\'') oq = c;
                else if (c == '>') break;
                ++op;
              }
              if (op >= n) { j = n; break; }
              size_t ok = op;
              while (ok > oa && std::isspace(uc(xml[ok - 1]))) --ok;
              if (!(ok > oa && xml[ok - 1] == '/')) ++depth;
              j = op + 1;
              continue;
            }
          }
          j = next_lt + 1;
        }
        if (depth > 0) break;
        continue;
      }
    }
    i = lt + 1;
  }
  return out;
}

std::string child_text(const std::string& xml, const std::string& tag) {
  auto nodes = find_tags(xml, tag);
  if (nodes.empty()) return "";
  return trim(unwrap_cdata(nodes.front().inner));
}

std::string child_raw(const std::string& xml, const std::string& tag) {
  auto nodes = find_tags(xml, tag);
  if (nodes.empty()) return "";
  return nodes.front().inner;
}

std::string resolve_media_url(const std::string& raw_url, const std::string& cdn_prefix) {
  std::string u = trim(raw_url);
  if (u.empty()) return "";
  if (u.rfind("https://", 0) == 0 || u.rfind("http://", 0) == 0) return u;
  if (u.rfind("//", 0) == 0) return "https:" + u;
  if (!cdn_prefix.empty() && u.front() == '/') {
    std::string p = cdn_prefix;
    while (!p.empty() && p.back() == '/') p.pop_back();
    return p + u;
  }
  return u;
}

void collect_media_from_html(const std::string& html,
                             const std::string& cdn_prefix,
                             json& media,
                             std::unordered_set<std::string>& seen_audio,
                             std::unordered_set<std::string>& seen_img) {
  size_t i = 0;
  while (i < html.size()) {
    size_t p = html.find('<', i);
    if (p == std::string::npos) break;
    if (match_ci(html, p, "<img") || match_ci(html, p, "<audio")) {
      bool is_audio_tag = match_ci(html, p, "<audio");
      size_t gt = p; char q = 0;
      while (gt < html.size()) {
        if (q) { if (html[gt] == q) q = 0; }
        else if (html[gt] == '"' || html[gt] == '\'') q = html[gt];
        else if (html[gt] == '>') break;
        ++gt;
      }
      if (gt >= html.size()) break;
      std::string tag = html.substr(p, gt - p + 1);
      std::string mtype = lower_ascii(get_attr(tag, "media"));
      std::string url_attr = get_attr(tag, "url");
      std::string src_attr = get_attr(tag, "src");
      if (is_audio_tag || mtype == "audio" || mtype == "media") {
        std::string u = resolve_media_url(!url_attr.empty() ? url_attr : src_attr, cdn_prefix);
        if (!u.empty() && seen_audio.insert(u).second) {
          std::string title = get_attr(tag, "filetitle");
          if (title.empty()) title = "音频";
          media["audio"].push_back({{"url", u}, {"title", title}});
        }
      } else {
        std::string u = resolve_media_url(!src_attr.empty() ? src_attr : url_attr, cdn_prefix);
        if (!u.empty() && u.find("/lib/xoteditor") == std::string::npos && seen_img.insert(u).second) {
          std::string alt = get_attr(tag, "alt");
          media["images"].push_back({{"url", u}, {"alt", alt.empty() ? "题图" : alt}});
        }
      }
      i = gt + 1;
      continue;
    }
    i = p + 1;
  }
}

std::string replace_blank_placeholders(const std::string& text) {
  std::string out; out.reserve(text.size() + 16);
  for (size_t i = 0; i < text.size(); ) {
    if (i + 2 < text.size() && text[i] == '{' && text[i + 1] == '{') {
      size_t end = text.find("}}", i + 2);
      if (end != std::string::npos && end - (i + 2) <= 6) {
        std::string key = trim(text.substr(i + 2, end - (i + 2)));
        bool digits = !key.empty();
        for (char c : key) if (!std::isdigit(uc(c))) { digits = false; break; }
        if (digits) {
          out += "____(" + key + ")____";
          i = end + 2;
          continue;
        }
      }
    }
    out.push_back(text[i++]);
  }
  return out;
}

std::string type_fallback_name(const std::string& qtype_num) {
  if (qtype_num == "1") return "单选题";
  if (qtype_num == "2") return "多选题";
  if (qtype_num == "4") return "填空题";
  if (qtype_num == "9") return "朗读";
  if (qtype_num == "11") return "阅读七选五";
  if (qtype_num == "14") return "应用文写作";
  if (qtype_num == "18") return "读后续写";
  return "";
}

std::optional<double> parse_double_opt(const std::string& s) {
  std::string t = trim(s);
  if (t.empty()) return std::nullopt;
  try {
    size_t idx = 0;
    double v = std::stod(t, &idx);
    if (idx == t.size() && std::isfinite(v)) return v;
  } catch (...) {}
  return std::nullopt;
}

std::string fmt_score(double d) {
  std::ostringstream os; os << d; return os.str();
}

std::string jstr(const json& o, const char* k, const std::string& def = "") {
  if (!o.is_object() || !o.contains(k) || o[k].is_null()) return def;
  const auto& v = o[k];
  if (v.is_string()) return v.get<std::string>();
  if (v.is_number_integer()) return std::to_string(v.get<std::int64_t>());
  if (v.is_number_float()) {
    double d = v.get<double>();
    return std::isfinite(d) ? fmt_score(d) : def;
  }
  return def;
}

std::optional<double> jnum_opt(const json& o, const char* k) {
  if (!o.is_object() || !o.contains(k) || o[k].is_null()) return std::nullopt;
  if (o[k].is_number()) {
    double d = o[k].get<double>();
    return std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
  }
  if (o[k].is_string()) return parse_double_opt(o[k].get<std::string>());
  return std::nullopt;
}

bool contains_any(const std::string& s, std::initializer_list<const char*> keys) {
  for (const char* k : keys) if (s.find(k) != std::string::npos) return true;
  return false;
}

// Whether `low` holds one of the words, not as part of a longer word.
bool has_any_word(const std::string& low, std::initializer_list<const char*> words) {
  for (std::string_view w : words)
    for (size_t p = 0; (p = low.find(w, p)) != std::string::npos; ++p) {
      const size_t e = p + w.size();
      if ((p == 0 || !std::isalnum(uc(low[p - 1]))) && (e == low.size() || !std::isalnum(uc(low[e])))) return true;
    }
  return false;
}

struct Kind {
  const char* id;     // tags Anki notes
  const char* label;  // shown with the question
};

Kind classify(const std::string& sec, const std::string& type, const json& opts, const json& blanks, bool has_audio) {
  const std::string ctx = sec + " " + type, low = lower_ascii(ctx);
  if (has_audio || contains_any(ctx, {"听力", "听后", "听对话", "听短文"}) || has_any_word(low, {"listen", "listening", "audio"}))
    return {"listening", "听力题"};
  if (contains_any(ctx, {"短文改错", "改错"}) || has_any_word(low, {"error correction"}))
    return {"error_correction", "短文改错"};
  const bool explicit_cloze = contains_any(ctx, {"语法填空", "短文填空"});
  if (contains_any(ctx, {"七选五", "7选5", "选填题", "还原句子"}) || (!explicit_cloze && opts.size() >= 6 && blanks.size() >= 3))
    return {"reading_7_choose_5", "七选五"};
  if (explicit_cloze || (contains_any(ctx, {"填空"}) && blanks.size() >= 4 && opts.size() < 6))
    return {"cloze_grammar", "语法填空"};
  if (contains_any(ctx, {"词汇", "单词"}) || has_any_word(low, {"vocab", "vocabulary", "pk"}))
    return {"vocab", "词汇练习"};
  if (contains_any(ctx, {"跟读", "朗读", "口语", "语音"}) || has_any_word(low, {"speak", "speaking", "read aloud"}))
    return {"speaking", "口语题"};
  if (contains_any(ctx, {"写作", "作文", "书面表达", "翻译", "应用文", "读后续写"}) || has_any_word(low, {"writing", "essay"}))
    return {"writing", "写作/翻译"};
  if (contains_any(ctx, {"选择", "单选", "多选", "完形", "阅读理解"}) || (opts.size() >= 2 && opts.size() <= 5))
    return {"choice", "选择/阅读"};
  if (contains_any(ctx, {"填空", "拼写", "填词"}) || !blanks.empty())
    return {"fill_blank", "填空题"};
  return {"generic", "其他题型"};
}

struct ParsedAnswer {
  std::string answer_text;
  std::string analysis_text;
};

struct UserItem {
  std::unordered_map<std::string, std::string> blank_answers;
  std::string single_answer;
  std::unordered_map<std::string, int> blank_results; // 1=right, 2=wrong, 3=subjective
  std::optional<double> score;
  int result = 0;
  std::string comment;
};

} // namespace

std::string url_decode(const std::string& s) {
  std::string out; out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '+') {
      out.push_back(' ');
    } else if (s[i] == '%' && i + 2 < s.size()) {
      int h = hex_val(s[i + 1]), l = hex_val(s[i + 2]);
      if (h >= 0 && l >= 0) {
        out.push_back(static_cast<char>((h << 4) | l));
        i += 2;
      } else {
        out.push_back(s[i]);
      }
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

std::string strip_html_text(const std::string& html) {
  std::string out; out.reserve(html.size());
  bool in_tag = false;
  for (size_t i = 0; i < html.size(); ++i) {
    if (in_tag) {
      if (html[i] == '>') in_tag = false;
      continue;
    }
    if (html[i] == '<' && i + 1 < html.size()) {
      if (html.compare(i, 4, "<!--") == 0) {
        size_t ce = html.find("-->", i + 4);
        if (ce == std::string::npos) break;
        i = ce + 2;
        continue;
      }
      char next = html[i + 1];
      bool is_tag = std::isalpha(uc(next)) || next == '!' || next == '?' ||
                    (next == '/' && i + 2 < html.size() && std::isalpha(uc(html[i + 2])));
      if (is_tag) {
        if (match_ci(html, i, "<br") || match_ci(html, i, "</p>") ||
            match_ci(html, i, "</div>") || match_ci(html, i, "</li>")) {
          out.push_back('\n');
        }
        in_tag = true;
        continue;
      }
    }
    out.push_back(html[i]);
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

std::string extract_transcript_from_attachment(const std::string& raw_attachment) {
  std::string dec = trim(raw_attachment);
  if (dec.empty()) return "";
  for (int i = 0; i < 2 && dec.find('%') != std::string::npos; ++i) {
    std::string next = url_decode(dec);
    if (next == dec) break;
    dec = std::move(next);
  }
  // Decode JS-style \uXXXX sequences that occasionally appear in UP366 transcripts (%u2019).
  std::string fixed; fixed.reserve(dec.size());
  for (size_t i = 0; i < dec.size(); ) {
    if (dec[i] == '%' && i + 5 < dec.size() && (dec[i + 1] == 'u' || dec[i + 1] == 'U')) {
      int a = hex_val(dec[i + 2]), b = hex_val(dec[i + 3]), c = hex_val(dec[i + 4]), d = hex_val(dec[i + 5]);
      if (a >= 0 && b >= 0 && c >= 0 && d >= 0) {
        append_utf8(fixed, static_cast<std::uint32_t>((a << 12) | (b << 8) | (c << 4) | d));
        i += 6;
        continue;
      }
    }
    fixed.push_back(dec[i++]);
  }
  auto paras = find_tags(fixed, "paragraph");
  if (paras.empty()) return "";
  std::ostringstream os;
  for (const auto& p : paras) {
    std::string pre = trim(get_attr(p.open_tag, "pre"));
    std::string line;
    for (const auto& s : find_tags(p.inner, "sentences")) {
      std::string c = child_text(s.inner, "content");
      if (!c.empty()) {
        if (!line.empty() && line.back() != ' ') line.push_back(' ');
        line += c;
      }
    }
    line = trim(line);
    if (line.empty()) continue;
    if (os.tellp() > 0) os << '\n';
    if (!pre.empty()) os << pre << ": ";
    os << line;
  }
  return trim(os.str());
}

std::optional<json> parse_report_v2(const json& report_json,
                                    const std::string& source_key,
                                    const std::string& fallback_title,
                                    const std::string& source_url) {
  if (!report_json.is_object() || !report_json.contains("data") || !report_json["data"].is_object())
    return std::nullopt;
  const json& data = report_json["data"];
  if (!data.contains("paperInfo") || !data["paperInfo"].is_object())
    return std::nullopt;
  const json& pi = data["paperInfo"];
  std::string paper_xml = jstr(pi, "paperData");
  if (paper_xml.empty()) return std::nullopt;

  std::string cdn_prefix = jstr(pi, "cdnPrefix");
  std::string answer_xml = jstr(pi, "answerData");
  json ua = data.contains("userAnswer") && data["userAnswer"].is_object() ? data["userAnswer"] : json::object();
  std::string ua_answer_xml = jstr(ua, "answerData");
  std::string ua_mark_xml = jstr(ua, "markData");

  // 1. Parse standard answers & analysis map keyed by element id.
  std::unordered_map<std::string, ParsedAnswer> ans_map;
  for (const auto& el : find_tags(answer_xml, "element")) {
    std::string id = get_attr(el.open_tag, "id");
    if (id.empty()) continue;
    ParsedAnswer pa;
    pa.analysis_text = strip_html_text(child_text(el.inner, "analysis"));
    std::string answers_inner = child_raw(el.inner, "answers");
    auto ans_nodes = find_tags(answers_inner, "answer");
    if (!ans_nodes.empty()) {
      std::ostringstream os;
      for (const auto& an : ans_nodes) {
        std::string aid = get_attr(an.open_tag, "id");
        std::string val = trim(strip_html_text(unwrap_cdata(an.inner)));
        if (val.empty()) continue;
        if (os.tellp() > 0) os << ", ";
        if (ans_nodes.size() > 1 && !aid.empty()) os << aid << "- ";
        os << val;
      }
      pa.answer_text = os.str();
    } else {
      pa.answer_text = trim(strip_html_text(unwrap_cdata(answers_inner)));
    }
    ans_map[id] = std::move(pa);
  }

  // 2. Parse user answers & marks keyed by element id.
  std::unordered_map<std::string, UserItem> user_map;
  for (const auto& el : find_tags(ua_answer_xml, "element")) {
    std::string id = get_attr(el.open_tag, "id");
    if (id.empty()) continue;
    UserItem& ui = user_map[id];
    std::string answers_inner = child_raw(el.inner, "answers");
    auto ans_nodes = find_tags(answers_inner, "answer");
    if (!ans_nodes.empty()) {
      for (const auto& an : ans_nodes) {
        std::string aid = get_attr(an.open_tag, "id");
        std::string val = trim(strip_html_text(unwrap_cdata(an.inner)));
        if (ans_nodes.size() == 1 && ui.single_answer.empty()) ui.single_answer = val;
        if (!aid.empty()) ui.blank_answers[aid] = val;
      }
    } else {
      ui.single_answer = trim(strip_html_text(unwrap_cdata(answers_inner)));
    }
  }
  for (const auto& el : find_tags(ua_mark_xml, "element")) {
    std::string id = get_attr(el.open_tag, "id");
    if (id.empty()) continue;
    UserItem& ui = user_map[id];
    double sum_score = 0; bool has_sum = false;
    int agg_result = 0;
    for (const auto& md : find_tags(el.inner, "mark_data")) {
      std::string mid = get_attr(md.open_tag, "id");
      auto sc = parse_double_opt(child_text(md.inner, "score"));
      if (sc) { sum_score += *sc; has_sum = true; }
      std::string rstr = child_text(md.inner, "result");
      int rv = rstr.empty() ? 0 : std::atoi(rstr.c_str());
      if (!mid.empty()) ui.blank_results[mid] = rv;
      if (rv == 2) agg_result = 2;
      else if (rv == 3 && agg_result == 0) agg_result = 3;
      else if (rv == 1 && agg_result == 0) agg_result = 1;
      std::string cmt = strip_html_text(child_text(md.inner, "comment"));
      if (cmt.empty()) cmt = strip_html_text(child_text(md.inner, "comment_ai"));
      if (!cmt.empty()) {
        if (!ui.comment.empty()) ui.comment += "\n";
        ui.comment += cmt;
      }
    }
    if (has_sum) ui.score = sum_score;
    ui.result = agg_result;
  }

  // 3. Walk paperData elements: type=0 (title), type=2 (section), type=1 (parent group/passage), type=3 (question).
  struct GroupInfo {
    std::string text;
    std::string qtype_name;
    std::string transcript;
    json media = json::object();
  };

  std::string paper_title;
  std::unordered_map<std::string, size_t> section_idx;
  std::unordered_map<std::string, GroupInfo> groups;
  json sections = json::array();

  auto ensure_section = [&](const std::string& sid, const std::string& fallback_name) -> size_t {
    auto it = section_idx.find(sid);
    if (it != section_idx.end()) return it->second;
    std::string stitle = fallback_name.empty() ? "题目" : fallback_name;
    size_t idx = sections.size();
    sections.push_back({{"title", stitle}, {"questions", json::array()}});
    section_idx[sid] = idx;
    return idx;
  };

  auto elements = find_tags(paper_xml, "element");
  for (const auto& el : elements) {
    std::string etype = get_attr(el.open_tag, "type");
    std::string eid = get_attr(el.open_tag, "id");
    if (etype == "0") {
      std::string cap = strip_html_text(child_text(el.inner, "element_caption"));
      if (!cap.empty()) paper_title = cap;
    } else if (etype == "2") {
      std::string stitle = strip_html_text(child_text(el.inner, "section_text"));
      if (!eid.empty()) ensure_section(eid, stitle);
    } else if (etype == "1") {
      if (eid.empty()) continue;
      GroupInfo g;
      std::string raw_html = child_text(el.inner, "element_text");
      g.qtype_name = child_text(el.inner, "qlib_qst_type_name");
      std::unordered_set<std::string> sa, si;
      g.media = {{"audio", json::array()}, {"images", json::array()}};
      collect_media_from_html(raw_html, cdn_prefix, g.media, sa, si);
      if (g.media["audio"].empty()) g.media.erase("audio");
      if (g.media["images"].empty()) g.media.erase("images");
      g.text = strip_html_text(raw_html);
      g.transcript = extract_transcript_from_attachment(child_text(el.inner, "attachment"));
      groups[eid] = std::move(g);
    }
  }

  size_t q_total = 0;
  for (const auto& el : elements) {
    if (get_attr(el.open_tag, "type") != "3") continue;
    std::string qid = get_attr(el.open_tag, "id");
    std::string ref_sec = child_text(el.inner, "ref_section_id");
    std::string ref_sub = child_text(el.inner, "ref_sub_id");
    std::string qtype_num = child_text(el.inner, "question_type");
    std::string qtype_name = child_text(el.inner, "qlib_qst_type_name");
    if (qtype_name.empty() && !ref_sub.empty() && groups.count(ref_sub)) qtype_name = groups[ref_sub].qtype_name;
    if (qtype_name.empty()) qtype_name = type_fallback_name(qtype_num);

    std::string qno = child_text(el.inner, "question_no2");
    if (qno.empty()) qno = child_text(el.inner, "question_no");
    auto qfull = parse_double_opt(child_text(el.inner, "question_score"));

    std::string raw_qhtml = child_text(el.inner, "question_text");
    std::unordered_set<std::string> seen_audio, seen_img;
    json media = {{"audio", json::array()}, {"images", json::array()}};
    collect_media_from_html(raw_qhtml, cdn_prefix, media, seen_audio, seen_img);

    std::string transcript = extract_transcript_from_attachment(child_text(el.inner, "attachment"));
    std::string parent_text;
    if (!ref_sub.empty()) {
      auto git = groups.find(ref_sub);
      if (git != groups.end()) {
        parent_text = git->second.text;
        if (transcript.empty()) transcript = git->second.transcript;
        if (git->second.media.contains("audio")) {
          for (const auto& a : git->second.media["audio"]) {
            std::string u = jstr(a, "url");
            if (!u.empty() && seen_audio.insert(u).second) media["audio"].push_back(a);
          }
        }
        if (git->second.media.contains("images")) {
          for (const auto& im : git->second.media["images"]) {
            std::string u = jstr(im, "url");
            if (!u.empty() && seen_img.insert(u).second) media["images"].push_back(im);
          }
        }
      }
    }
    if (media["audio"].empty()) media.erase("audio");
    if (media["images"].empty()) media.erase("images");

    std::string qtext = strip_html_text(raw_qhtml);
    std::string dirs = strip_html_text(child_text(el.inner, "directions"));
    std::string stem_raw;
    if (!parent_text.empty() && qtext.find(parent_text.substr(0, std::min<size_t>(40, parent_text.size()))) == std::string::npos)
      stem_raw = parent_text + "\n\n";
    if (!dirs.empty()) stem_raw += dirs + "\n";
    stem_raw += qtext;
    std::string stem_blank = trim(replace_blank_placeholders(stem_raw));

    // Extract options (ignore empty placeholder <option id="1"/> used by multi-blank items).
    json options = json::array();
    std::string opts_xml = child_raw(el.inner, "options");
    for (const auto& on : find_tags(opts_xml, "option")) {
      std::string oid = get_attr(on.open_tag, "id");
      std::string text = strip_html_text(unwrap_cdata(on.inner));
      if (text.empty()) text = trim(get_attr(on.open_tag, "direction"));
      if (!text.empty()) options.push_back({{"label", oid}, {"content", text}});
    }

    auto ait = ans_map.find(qid);
    std::string ans_text = (ait != ans_map.end()) ? ait->second.answer_text : "";
    std::string analysis_text = (ait != ans_map.end()) ? ait->second.analysis_text : "";

    json blanks = json::array();
    std::optional<double> user_score;
    bool is_wrong = false;
    std::string stem_with_user = stem_blank;
    auto uit = user_map.find(qid);
    if (uit != user_map.end()) {
      const auto& u = uit->second;
      user_score = u.score;
      if (u.result == 2) is_wrong = true;
      else if (u.result != 3 && user_score && qfull && *user_score + 1e-6 < *qfull) is_wrong = true;
      if (!u.comment.empty()) {
        if (!analysis_text.empty()) analysis_text += "\n\n";
        analysis_text += "批注：" + u.comment;
      }
      if (!u.blank_answers.empty() && (qtype_num == "4" || qtype_num == "11" || u.blank_answers.size() > 1)) {
        std::vector<std::string> keys;
        keys.reserve(u.blank_answers.size());
        for (const auto& kv : u.blank_answers) keys.push_back(kv.first);
        std::sort(keys.begin(), keys.end(), [](const std::string& a, const std::string& b) {
          if (a.size() != b.size()) return a.size() < b.size();
          return a < b;
        });
        for (const auto& k : keys) {
          std::string st = "unknown";
          auto rit = u.blank_results.find(k);
          if (rit != u.blank_results.end()) {
            if (rit->second == 1) st = "right";
            else if (rit->second == 2) st = "error";
            else if (rit->second == 3) st = "subjective";
          }
          blanks.push_back({{"index", k}, {"value", u.blank_answers.at(k)}, {"status", st}});
        }
      } else if (!u.single_answer.empty()) {
        stem_with_user = stem_blank + "\n\n我的作答：" + u.single_answer;
      }
    }

    size_t sidx = ensure_section(ref_sec.empty() ? "__default__" : ref_sec,
                                 qtype_name.empty() ? "题目" : qtype_name);
    json qobj = {
        {"number", qno},
        {"type", qtype_name},
        {"knowledgeText", child_text(el.inner, "knowledge")},
        {"isWrong", is_wrong},
        {"stem", stem_with_user},
        {"stemBlank", stem_blank},
        {"blanks", std::move(blanks)},
        {"options", std::move(options)},
        {"answer", ans_text},
        {"analysis", analysis_text},
    };
    if (qfull) {
      qobj["fullScore"] = *qfull;
      qobj["fullScoreText"] = fmt_score(*qfull) + "分";
    }
    if (user_score) {
      qobj["score"] = *user_score;
      qobj["scoreText"] = "得分 : " + fmt_score(*user_score);
    }
    const auto kind = classify(sections[sidx]["title"].get<std::string>(), qtype_name, qobj["options"],
                               qobj["blanks"], media.contains("audio"));
    qobj["kind"] = kind.id;
    qobj["kindLabel"] = kind.label;
    if (!media.empty()) qobj["media"] = std::move(media);
    if (!transcript.empty()) qobj["transcript"] = std::move(transcript);

    sections[sidx]["questions"].push_back(std::move(qobj));
    ++q_total;
  }

  if (q_total == 0) return std::nullopt;

  // Drop empty sections
  json non_empty = json::array();
  for (auto& s : sections) {
    if (s.contains("questions") && s["questions"].is_array() && !s["questions"].empty())
      non_empty.push_back(std::move(s));
  }

  std::string title = jstr(data, "studyTaskName");
  if (title.empty()) title = fallback_title;
  if (title.empty()) title = paper_title;
  if (title.empty()) title = source_key;

  json payload = {
      {"sourceKey", source_key},
      {"title", title},
      {"sourceUrl", source_url},
      {"tags", jstr(data, "courseName")},
      {"sections", std::move(non_empty)},
  };
  // Without a total from UP366, add up the questions.
  for (const auto& [key, total] : {std::pair{"score", jnum_opt(ua, "score")}, std::pair{"fullScore", jnum_opt(pi, "score")}}) {
    auto value = total;
    for (const auto& s : value ? json::array() : payload["sections"])
      for (const auto& q : s["questions"])
        if (q.contains(key)) value = value.value_or(0) + q[key].get<double>();
    if (value) payload[key] = *value;
  }
  return payload;
}

json parse_correction_paper(const std::string& paper_xml, const std::string& answer_xml) {
  std::unordered_map<std::string, json> keys;
  for (const auto& el : find_tags(answer_xml, "element")) {
    const auto inner = child_raw(el.inner, "answers");
    json list = json::array();
    for (const auto& an : find_tags(inner, "answer"))
      list.push_back({{"id", get_attr(an.open_tag, "id")},
                      {"score", parse_double_opt(get_attr(an.open_tag, "score")).value_or(0)},
                      {"text", trim(strip_html_text(unwrap_cdata(an.inner)))}});
    if (list.empty()) list.push_back({{"id", "1"}, {"score", 0}, {"text", trim(strip_html_text(unwrap_cdata(inner)))}});
    keys[get_attr(el.open_tag, "id")] = std::move(list);
  }
  json questions = json::array();
  for (const auto& el : find_tags(paper_xml, "element")) {
    const auto id = get_attr(el.open_tag, "id");
    const auto type = child_text(el.inner, "question_type");
    const auto key = keys.find(id);
    if (id.empty() || key == keys.end() || (type != "1" && type != "2" && type != "4" && type != "11")) continue;
    json options = json::array();
    for (const auto& on : find_tags(child_raw(el.inner, "options"), "option"))
      if (auto text = strip_html_text(unwrap_cdata(on.inner)); !text.empty())
        options.push_back({{"label", get_attr(on.open_tag, "id")}, {"content", std::move(text)}});
    auto name = child_text(el.inner, "qlib_qst_type_name");
    questions.push_back({{"id", id}, {"type", type}, {"name", name.empty() ? type_fallback_name(type) : name},
                         {"number", child_text(el.inner, "question_no")},
                         {"score", parse_double_opt(child_text(el.inner, "question_score")).value_or(0)},
                         {"stem", trim(replace_blank_placeholders(strip_html_text(child_text(el.inner, "question_text"))))},
                         {"options", std::move(options)}, {"answers", key->second}});
  }
  return questions;
}

} // namespace up366::collector
