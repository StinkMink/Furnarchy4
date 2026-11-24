#pragma once
// Quirky: pure logic. Typing quirks are plain text files (one rule per line, "keyword: value"); this parses them and
// applies them to a message. Ported from the Typing Quirks JavaScript module, plus `reverse`.
// No std::regex::icase and no locale facets (libc++/mingw crash): case-insensitive patterns go through fold_case.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "furn/script_util.hpp"

namespace quirky {

struct Rule {
  std::regex rx;
  std::string replacement;
};

struct Quirk {
  std::string id, name, about;
  std::map<std::string, std::string> words;  // lower-case whole word -> replacement
  std::vector<Rule> swaps, texts;
  int stutter = 0, stretch = 0;
  std::string case_mode;                     // "", upper, lower, mock
  std::string reverse;                       // "", text (whole message backwards), words (each word backwards)
  std::vector<std::pair<int, std::string>> start, end;  // percent, text
  int bad = 0;                               // lines that couldn't be understood
  [[nodiscard]] bool empty() const { return words.empty() && swaps.empty() && texts.empty() && !stutter && !stretch && case_mode.empty() && reverse.empty() && start.empty() && end.empty(); }
};

[[nodiscard]] inline std::string trim(std::string_view s) {
  std::size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return std::string(s.substr(a, b - a));
}
[[nodiscard]] inline std::string lower(std::string s) {
  for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  return s;
}
[[nodiscard]] inline std::string upper(std::string s) {
  for (char& c : s) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
  return s;
}
[[nodiscard]] inline bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
[[nodiscard]] inline bool is_word_char(char c) { return is_alpha(c) || (c >= '0' && c <= '9') || c == '\''; }

/// "My Quirk!.txt" -> "myquirk" (letters, digits, - and _ only).
[[nodiscard]] inline std::string make_id(std::string_view file) {
  std::string s(file);
  if (s.size() > 4 && lower(s.substr(s.size() - 4)) == ".txt") s.resize(s.size() - 4);
  std::string out;
  for (char c : lower(s))
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_') out += c;
  return out;
}

/// "/pattern/flags" or a bare pattern. Returns false when it doesn't compile.
[[nodiscard]] inline bool parse_regex(std::string_view src, std::regex& out) {
  std::string s = trim(src);
  bool icase = false;
  if (s.size() >= 3 && s[0] == '/') {
    const auto last = s.rfind('/');
    if (last != std::string::npos && last > 0) {
      const std::string flags = s.substr(last + 1);
      if (flags.find_first_not_of("gimsu") == std::string::npos) {
        icase = flags.find('i') != std::string::npos;
        s = s.substr(1, last - 1);
      }
    }
  }
  if (s.empty() || s.size() > 200) return false;
  try {
    out = std::regex(icase ? scripts::fold_case(s) : s, std::regex::ECMAScript);
    return true;
  } catch (const std::regex_error&) {
    return false;
  }
}

[[nodiscard]] inline Quirk parse(std::string_view file, std::string_view text) {
  Quirk q;
  q.id = make_id(file);
  q.name = q.id;
  std::size_t pos = 0;
  while (pos <= text.size()) {
    std::size_t nl = text.find('\n', pos);
    if (nl == std::string_view::npos) nl = text.size();
    const std::string raw = trim(text.substr(pos, nl - pos));
    pos = nl + 1;
    if (raw.empty() || raw[0] == '#') continue;
    const auto colon = raw.find(':');
    if (colon == std::string::npos || colon == 0) { ++q.bad; continue; }
    const std::string key = lower(trim(raw.substr(0, colon)));
    const std::string val = trim(raw.substr(colon + 1));
    bool key_ok = true;
    for (char c : key) if (!(is_alpha(c) || c == '-')) key_ok = false;
    if (!key_ok) { ++q.bad; continue; }
    auto pair = [&](std::string& a, std::string& b) {
      const auto i = raw.find(" = ", colon);
      if (i == std::string::npos) return false;
      a = trim(raw.substr(colon + 1, i - colon - 1));
      b = trim(raw.substr(i + 3));
      return true;
    };
    std::string a, b;
    if (key == "name") { if (!val.empty()) q.name = val.substr(0, 40); }
    else if (key == "about") q.about = val.substr(0, 160);
    else if (key == "word") { if (pair(a, b) && !a.empty()) q.words[lower(a)] = b; else ++q.bad; }
    else if (key == "swap" || key == "text") {
      Rule r;
      if (pair(a, b) && parse_regex(a, r.rx)) { r.replacement = b; (key == "swap" ? q.swaps : q.texts).push_back(std::move(r)); }
      else ++q.bad;
    }
    else if (key == "stutter") q.stutter = std::clamp(std::atoi(val.c_str()), 0, 100);
    else if (key == "stretch") q.stretch = std::clamp(std::atoi(val.c_str()), 0, 100);
    else if (key == "case") { const std::string c = lower(val); if (c == "upper" || c == "lower" || c == "mock") q.case_mode = c; else ++q.bad; }
    else if (key == "reverse") { const std::string c = lower(val); if (c == "text" || c == "words") q.reverse = c; else if (c == "off" || c == "no") q.reverse.clear(); else ++q.bad; }
    else if (key == "start") q.start.emplace_back(100, val);
    else if (key == "end") q.end.emplace_back(100, val);
    else if (key == "maybe-start" || key == "maybe-end") {
      if (pair(a, b) && !a.empty() && a.find_first_not_of("0123456789") == std::string::npos)
        (key == "maybe-start" ? q.start : q.end).emplace_back(std::clamp(std::atoi(a.c_str()), 0, 100), b);
      else ++q.bad;
    }
    else ++q.bad;
  }
  return q;
}

/// Small deterministic generator (tests give it a seed; the module seeds it from the clock).
struct Rng {
  std::uint32_t s = 12345;
  explicit Rng(std::uint32_t seed = 12345) : s(seed ? seed : 1) {}
  double next() { s = s * 1103515245u + 12345u; return ((s >> 8) & 0xFFFF) / 65536.0; }
  bool chance(int percent) { return next() * 100.0 < percent; }
};

/// Keeps a capital first letter: keep_case("Hello", "ahoy") -> "Ahoy".
[[nodiscard]] inline std::string keep_case(std::string_view from, std::string to) {
  if (!from.empty() && from[0] >= 'A' && from[0] <= 'Z' && !to.empty() && to[0] >= 'a' && to[0] <= 'z') to[0] = static_cast<char>(to[0] - 32);
  return to;
}

/// Words with these characters, links and plain numbers are never touched.
[[nodiscard]] inline bool skip_word(std::string_view w) {
  if (w.find("://") != std::string_view::npos) return true;
  bool digits = !w.empty();
  for (char c : w) {
    if (std::string_view("{}<>|%*_`#@\\").find(c) != std::string_view::npos) return true;
    if (c < '0' || c > '9') digits = false;
  }
  return digits;
}

[[nodiscard]] inline std::string apply_word(const Quirk& q, std::string w, Rng& rng, int& mock) {
  std::size_t n = 0;
  while (n < w.size() && is_word_char(w[n])) ++n;
  if (n == 0) return w;
  std::string core = w.substr(0, n);
  const std::string rest = w.substr(n);
  if (auto it = q.words.find(lower(core)); it != q.words.end()) core = keep_case(core, it->second);
  for (const auto& r : q.swaps) core = std::regex_replace(core, r.rx, r.replacement);
  if (q.stutter && core.size() >= 3 && is_alpha(core[0]) && is_alpha(core[1]) && is_alpha(core[2]) && rng.chance(q.stutter)) core = std::string(1, core[0]) + "-" + core;
  if (q.stretch && core.size() > 3 && rng.chance(q.stretch)) {
    for (std::size_t i = core.size(); i-- > 0;) {
      const char c = lower(std::string(1, core[i]))[0];
      if (c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u') {
        bool later_vowel = false;
        for (std::size_t j = i + 1; j < core.size(); ++j) { const char d = lower(std::string(1, core[j]))[0]; if (d == 'a' || d == 'e' || d == 'i' || d == 'o' || d == 'u') later_vowel = true; }
        if (!later_vowel) { core.insert(i, 1, core[i]); break; }
      }
    }
  }
  if (q.case_mode == "upper") core = upper(core);
  else if (q.case_mode == "lower") core = lower(core);
  else if (q.case_mode == "mock")
    for (char& c : core) if (is_alpha(c)) { c = (mock++ % 2) ? static_cast<char>(c >= 'a' ? c - 32 : c) : static_cast<char>(c <= 'Z' ? c + 32 : c); }
  if (q.reverse == "words") std::reverse(core.begin(), core.end());
  return core + rest;
}

/// Applies the quirk to a message (the text after the speech/emote/whisper marker).
[[nodiscard]] inline std::string apply(const Quirk& q, std::string_view text, Rng& rng) {
  std::string out;
  int mock = 0;
  std::size_t i = 0;
  while (i < text.size()) {
    const bool space = text[i] == ' ' || text[i] == '\t';
    std::size_t j = i;
    while (j < text.size() && (text[j] == ' ' || text[j] == '\t') == space) ++j;
    const std::string tok(text.substr(i, j - i));
    out += (space || skip_word(tok)) ? tok : apply_word(q, tok, rng, mock);
    i = j;
  }
  for (const auto& r : q.texts) out = std::regex_replace(out, r.rx, r.replacement);
  if (q.reverse == "text") std::reverse(out.begin(), out.end());
  std::string pre, post;
  for (const auto& [n, t] : q.start) if (!t.empty() && rng.chance(n)) pre += (pre.empty() ? "" : " ") + t;
  for (const auto& [n, t] : q.end) if (!t.empty() && rng.chance(n)) post += (post.empty() ? "" : " ") + t;
  return (pre.empty() ? "" : pre + " ") + out + (post.empty() ? "" : " " + post);
}

/// Part-of-message quirks: text inside { } is run through the quirk and the braces are removed; everything outside is
/// left alone. `marked` reports whether any braces were found. An unclosed { runs to the end of the message.
[[nodiscard]] inline std::string apply_marked(const Quirk& q, std::string_view text, Rng& rng, bool& marked) {
  std::string out;
  marked = false;
  std::size_t i = 0;
  while (i < text.size()) {
    const auto open = text.find('{', i);
    if (open == std::string_view::npos) { out.append(text.substr(i)); break; }
    out.append(text.substr(i, open - i));
    auto close = text.find('}', open + 1);
    const bool unclosed = close == std::string_view::npos;
    if (unclosed) close = text.size();
    const auto inner = text.substr(open + 1, close - open - 1);
    marked = true;
    out += apply(q, inner, rng);
    i = unclosed ? text.size() : close + 1;
  }
  return out;
}

/// What the user typed after the marker, for the lines we handle. kind: '"' say, '-' shout, ':' emote, 'w' whisper.
struct Split { char kind = 0; std::string head, body; };  // head = text kept before the body ("wh %name ")
[[nodiscard]] inline Split split_line(std::string_view line) {
  Split s;
  if (line.empty()) return s;
  if (line[0] == '"' || line[0] == '-' || line[0] == ':') { s.kind = line[0]; s.head = std::string(1, line[0]); s.body = std::string(line.substr(1)); return s; }
  if (line.size() > 3 && (line.substr(0, 3) == "wh " || line.substr(0, 3) == "WH ")) {
    const auto sp = line.find(' ', 3);
    if (sp != std::string_view::npos && sp > 3) { s.kind = 'w'; s.head = std::string(line.substr(0, sp + 1)); s.body = std::string(line.substr(sp + 1)); }
  }
  return s;
}

}  // namespace quirky
