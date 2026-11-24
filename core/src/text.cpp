#include "furn/text.hpp"

namespace furn::text {

namespace {
constexpr char lower(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 0x20) : c; }
}  // namespace

std::string to_lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = lower(c);
  return out;
}

bool iequals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i])) return false;
  return true;
}

bool istarts_with(std::string_view s, std::string_view prefix) noexcept {
  return s.size() >= prefix.size() && iequals(s.substr(0, prefix.size()), prefix);
}

std::string_view trim(std::string_view s) noexcept {
  const auto is_ws = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!s.empty() && is_ws(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_ws(s.back())) s.remove_suffix(1);
  return s;
}

std::vector<std::string> split_args(std::string_view line) {
  std::vector<std::string> args;
  std::size_t i = 0;
  const std::size_t n = line.size();
  while (true) {
    while (i < n && line[i] == ' ') ++i;
    if (i >= n) break;

    std::string arg;
    const char c = line[i];
    const bool quoted = (c == '"' || c == '\'' || c == '`');
    const char delim = quoted ? c : ' ';
    if (quoted) ++i;

    bool escaping = false;
    while (i < n) {
      const char ch = line[i++];
      if (!escaping) {
        if (ch == delim) break;
        if (ch == '\\') escaping = true;
        else arg.push_back(ch);
      } else {
        escaping = false;
        // An escaped delimiter loses its backslash; any other escape keeps it.
        if (ch != delim && !(delim == ' ' && ch == ' ')) arg.push_back('\\');
        arg.push_back(ch);
      }
    }
    // Like the original, an empty token ends the list (e.g. "" argument).
    if (arg.empty()) break;
    args.push_back(std::move(arg));
  }
  return args;
}

std::string escape_markup(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == '<') out += "&lt;";
    else if (c == '>') out += "&gt;";
    else out.push_back(c);
  }
  return out;
}

std::string escape_entities(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    if (c == '&') out += "&#38;";
    else out.push_back(c);
  }
  return out;
}

std::string strip_markup(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  bool in_tag = false;
  for (char c : s) {
    if (c == '<') in_tag = true;
    else if (c == '>' && in_tag) in_tag = false;
    else if (!in_tag) out.push_back(c);
  }
  return out;
}

std::string_view clip_line(std::string_view s) noexcept {
  const auto pos = s.find_first_of("\r\n");
  return pos == std::string_view::npos ? s : s.substr(0, pos);
}

}  // namespace furn::text
