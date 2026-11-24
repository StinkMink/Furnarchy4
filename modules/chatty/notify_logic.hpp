#pragma once
// Notifier: pattern matching for chat lines. Port of notifier.js 1.1.0 (checkMatch + line parsing).
#include <optional>
#include <regex>
#include <string>
#include <vector>

#include "furn/text.hpp"
#include "furn/wire.hpp"

namespace notifier {

// NOTE: nothing here may use std::regex with std::regex::icase (or std::locale/ctype facets): in the client's
// process libc++'s ctype<char>::do_tolower reads a null character table and crashes on the first letter.
namespace detail {
inline char lc(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
inline std::string lower(const std::string& s) {
  std::string o = s;
  for (auto& c : o) c = lc(c);
  return o;
}
inline bool is_word(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
inline bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/// Anchored glob (* and ?), case-insensitive.
inline bool glob(const std::string& text, const std::string& pat) {
  std::size_t t = 0, p = 0, star = std::string::npos, mark = 0;
  while (t < text.size()) {
    if (p < pat.size() && (pat[p] == '?' || lc(pat[p]) == lc(text[t])) && pat[p] != '*') { ++t; ++p; }
    else if (p < pat.size() && pat[p] == '*') { star = p++; mark = t; }
    else if (star != std::string::npos) { p = star + 1; t = ++mark; }
    else return false;
  }
  while (p < pat.size() && pat[p] == '*') ++p;
  return p == pat.size();
}

/// A word or phrase anywhere in the text: case-insensitive, any run of whitespace matches a space,
/// and a pattern that starts/ends with a letter or digit must start/end on a word boundary.
inline bool phrase(const std::string& text, const std::string& pat) {
  if (pat.empty()) return false;
  const bool front = is_word(pat.front()), back = is_word(pat.back());
  for (std::size_t start = 0; start < text.size(); ++start) {
    if (front && start > 0 && is_word(text[start - 1])) continue;
    std::size_t t = start, p = 0;
    bool ok = true;
    while (p < pat.size()) {
      if (is_space(pat[p])) {
        if (t >= text.size() || !is_space(text[t])) { ok = false; break; }
        while (t < text.size() && is_space(text[t])) ++t;
        while (p < pat.size() && is_space(pat[p])) ++p;
      } else {
        if (t >= text.size() || lc(text[t]) != lc(pat[p])) { ok = false; break; }
        ++t; ++p;
      }
    }
    if (!ok) continue;
    if (back && t < text.size() && is_word(text[t])) continue;
    return true;
  }
  return false;
}
}  // namespace detail

/// "/regex/" -> regex search (case-insensitive by lowercasing text and pattern; no locale use);
/// anything with * or ? -> anchored glob; otherwise a whole-word/phrase match.
inline bool matches(const std::string& text, const std::string& pattern) {
  if (text.empty() || pattern.empty()) return false;
  if (pattern[0] == '/' && pattern.rfind('/') > 0) {
    try {
      std::string re = pattern.substr(1, pattern.rfind('/') - 1);
      for (std::size_t i = 0; i < re.size(); ++i) {  // lowercase everything except escapes such as \W or \B
        if (re[i] == '\\' && i + 1 < re.size()) { ++i; continue; }
        re[i] = detail::lc(re[i]);
      }
      return std::regex_search(detail::lower(text), std::regex(re, std::regex::ECMAScript));
    } catch (const std::regex_error&) {
      return detail::phrase(text, pattern);
    }
  }
  if (pattern.find_first_of("*?") != std::string::npos) return detail::glob(text, pattern);
  return detail::phrase(text, pattern);
}

struct ChatLine {
  std::string sender;   ///< display name
  std::string message;  ///< plain text (markup removed)
  bool whisper = false;
  std::string outer;  ///< theme colour of the <font> the message sits inside (whisper, emote, roll), if any
  std::size_t begin = 0, end = 0;  ///< where the message (with its markup) sits in the raw line
};

/// One watched word/pattern with optional colour and sound.
struct Entry {
  std::string pattern;
  std::string color;  ///< "" = don't colour; a name from color_names or #rrggbb
  std::string sound;  ///< "" = the default sound; "none" = silent; a system sound name or a .wav name/path
  std::string flash;  ///< "" = follow the global setting; "on" / "off" = flash the taskbar button (or not) for this trigger
};

// The client accepts <font color='#rrggbb'> (single quotes) and its own theme names such as 'error'.
inline const char* const kColorNames[][2] = {
    {"red", "#ff0000"},    {"green", "#00aa00"},  {"blue", "#4488ff"},   {"orange", "#ff8800"}, {"yellow", "#e6c800"},
    {"purple", "#a040e0"}, {"pink", "#ff60b0"},   {"cyan", "#00c0c0"},   {"gray", "#909090"},   {"grey", "#909090"},
    {"white", "#ffffff"},  {"black", "#000000"},  {"bold", "!b"},        {"italic", "!i"},      {"underline", "!u"},
    {"error", "error"},    {"success", "success"}, {"warning", "warning"}, {"whisper", "whisper"}, {"shout", "shout"},
    {"query", "query"},    {"emit", "emit"},      {"roll", "roll"},      {"emote", "emote"}};

/// Colour name or #rrggbb -> the value for <font color='...'>; "!b"/"!i"/"!u" for a text style; empty if unknown.
inline std::string resolve_color(const std::string& c) {
  const std::string k = furn::text::to_lower(c);
  for (const auto& e : kColorNames)
    if (k == e[0]) return e[1];
  if (k.size() == 7 && k[0] == '#' && k.find_first_not_of("0123456789abcdef", 1) == std::string::npos) return k;
  return {};
}

/// Recognises speech, whispers, emotes and rolls from other players. Own text is not reported
/// (the server echoes it in a different form).
inline std::optional<ChatLine> parse_inbound(const std::string& line) {
  using furn::text::strip_markup;
  if (const auto w = furn::wire::parse_inbound_whisper(line)) {
    const auto tail = line.rfind("\" to you.");
    const auto head = line.find("whispers, \"");
    ChatLine c{furn::wire::display_name(w->from_name), strip_markup(w->message), true, {}, 0, 0};
    if (head != std::string::npos && tail != std::string::npos && tail >= head + 11) { c.begin = head + 11; c.end = tail; }
    c.outer = "whisper";
    return c;
  }
  static const std::regex speech(R"(^\(<name shortname='[^']*'>(.*?)</name>: (.*)$)");
  static const std::regex emote(R"(^\(<font color='emote'><name shortname='[^']*'>(.*?)</name>(.*)</font>$)");
  static const std::regex roll(R"(^\(<font color='roll'>.*?<name shortname='[^']*'>(.*?)</name> (rolls .*)</font>$)");
  std::smatch m;
  const auto make = [&](const std::smatch& mm, const char* outer) {
    ChatLine c{furn::wire::display_name(mm[1].str()), strip_markup(mm[2].str()), false, {}, 0, 0};
    c.outer = outer;
    c.begin = static_cast<std::size_t>(mm.position(2));
    c.end = c.begin + static_cast<std::size_t>(mm.length(2));
    return c;
  };
  if (std::regex_match(line, m, speech)) return make(m, "");
  if (std::regex_match(line, m, emote)) return make(m, "emote");
  if (std::regex_match(line, m, roll)) return make(m, "roll");
  return std::nullopt;
}

/// Colours the whole message part of `line` with the first coloured entry that matches it. The output has
/// the same shape as name-highlights.js (one <font color="#rrggbb">message</font>), which the client is known
/// to draw. Returns empty if no coloured entry matched.
inline std::string colorize(const std::string& line, const ChatLine& chat, const std::vector<Entry>& entries) {
  if (chat.end <= chat.begin || chat.end > line.size()) return {};
  for (const auto& e : entries) {
    const std::string col = resolve_color(e.color);
    if (col.empty() || !matches(chat.message, e.pattern)) continue;
    std::size_t begin = chat.begin;
    while (begin < chat.end && line[begin] == ' ') ++begin;  // keep the space after a name outside the tag
    if (begin >= chat.end) return {};
    const std::string msg = line.substr(begin, chat.end - begin);
    const std::string wrapped = col[0] == '!' ? std::string("<") + col[1] + ">" + msg + "</" + col[1] + ">"
                                              : "<font color=\"" + col + "\">" + msg + "</font>";
    return line.substr(0, begin) + wrapped + line.substr(chat.end);
  }
  return {};
}

}  // namespace notifier
