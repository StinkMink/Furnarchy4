#pragma once
// Markdown Chat: *italic*, **bold**, _underline_, {red:colours}, [text](link) -> client markup.
// Port of markdown-chat.js 1.1.0.
#include <regex>
#include <string>
#include <vector>

#include "furn/text.hpp"

namespace mdchat {

struct NamedColor { const char* name; const char* value; };
inline const std::vector<NamedColor>& colors() {
  static const std::vector<NamedColor> c = {
      {"red", "#ff0000"},   {"green", "#00aa00"}, {"blue", "#4488ff"}, {"orange", "#ff8800"}, {"yellow", "#e6c800"},
      {"purple", "#a040e0"}, {"pink", "#ff60b0"},  {"cyan", "#00c0c0"},  {"gray", "#909090"},   {"grey", "#909090"},
      {"white", "#ffffff"}, {"black", "#000000"}, {"success", "success"}, {"emit", "emit"}};
  return c;
}

namespace detail {
template <typename Fn>
std::string replace_all(const std::string& in, const std::regex& re, Fn fn) {
  std::string out;
  auto last = in.cbegin();
  for (std::sregex_iterator it(in.begin(), in.end(), re), end; it != end; ++it) {
    out.append(last, in.cbegin() + it->position());
    out += fn(*it);
    last = in.cbegin() + it->position() + it->length();
  }
  out.append(last, in.cend());
  return out;
}
}  // namespace detail

/// Converts markdown-ish text to client markup. `use_colors` enables {colour:text}.
inline std::string process(const std::string& text, bool use_colors = true) {
  if (text.empty()) return text;
  static const std::regex re_link(R"(\[([^\[\]]+)\]\(([^)]+)\))");
  static const std::regex re_tag(R"(<a [^>]*>)");
  static const std::regex re_color(R"(\{(#[0-9a-fA-F]{6}|[a-zA-Z]+):([^{}]+)\})");
  static const std::regex re_under(R"(\b_([^_]+)_\b)");
  static const std::regex re_bold(R"(\*\*([^*]+)\*\*)");
  static const std::regex re_ital(R"(\*([^*]+)\*)");
  static const std::regex re_keep("\x01(\\d+)\x02");

  std::vector<std::string> keep;
  auto stash = [&keep](const std::string& html) {
    keep.push_back(html);
    return "\x01" + std::to_string(keep.size() - 1) + "\x02";
  };
  std::string s = detail::replace_all(text, re_link, [&](const std::smatch& m) {
    return stash("<a href=\"" + m[2].str() + "\">" + m[1].str() + "</a>");
  });
  s = detail::replace_all(s, re_tag, [&](const std::smatch& m) { return stash(m[0].str()); });
  if (use_colors) {
    s = detail::replace_all(s, re_color, [&](const std::smatch& m) {
      const std::string c = m[1].str();
      std::string col;
      const std::string key = furn::text::to_lower(c);
      for (const auto& nc : colors())
        if (key == nc.name) col = nc.value;
      if (col.empty() && c[0] == '#') col = c;
      return col.empty() ? m[0].str() : "<font color=\"" + col + "\">" + m[2].str() + "</font>";
    });
  }
  s = std::regex_replace(s, re_under, "<u>$1</u>");
  s = std::regex_replace(s, re_bold, "<b>$1</b>");
  s = std::regex_replace(s, re_ital, "<i>$1</i>");
  return detail::replace_all(s, re_keep, [&](const std::smatch& m) {
    const auto n = static_cast<std::size_t>(std::stoul(m[1].str()));
    return n < keep.size() ? keep[n] : std::string();
  });
}

/// The server renames <font ...> in player speech to <narf ...>, so colours never reach other clients.
/// Puts the colour tags back for display. Returns empty if there was nothing to restore.
inline std::string restore_colors(const std::string& line) {
  static const std::string kBad = "<narf color=";
  if (line.empty() || line[0] != '(' || line.find(kBad) == std::string::npos) return {};
  std::string out = line;
  for (std::size_t p = 0; (p = out.find(kBad, p)) != std::string::npos;) out.replace(p + 1, 4, "font");
  return out;
}

/// Rewrites one client->server line. Returns the new text, or empty if nothing to change.
/// Handles speech ("), emote (:), whisper (wh target msg) and descriptions (desc / chdesc).
inline std::string process_line(const std::string& line, bool use_colors = true) {
  if (line.empty()) return {};
  if (line[0] == '"' || line[0] == ':') return line.substr(0, 1) + process(line.substr(1), use_colors);
  if (line.rfind("wh ", 0) == 0) {
    const auto sp = line.find(' ', 3);
    if (sp == std::string::npos) return {};
    return line.substr(0, sp + 1) + process(line.substr(sp + 1), use_colors);
  }
  if (line.rfind("desc ", 0) == 0) return "desc " + process(line.substr(5), use_colors);
  if (line.rfind("chdesc ", 0) == 0) return "chdesc " + process(line.substr(7), use_colors);
  return {};
}

}  // namespace mdchat
