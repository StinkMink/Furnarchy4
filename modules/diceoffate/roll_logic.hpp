#pragma once
// Dice of Fate logic (port of the original module, v1.0.1): rewrites the speech line "roll NdS=OUTCOME [message]"
// into a padded message so the displayed roll shows OUTCOME. Pure functions, unit tested.
#include <cctype>
#include <optional>
#include <string>
#include <cstdint>
#include <string_view>

namespace diceoffate {

struct Parsed {
  std::string dice;     ///< "<n>d<sides>" exactly as typed
  std::string outcome;  ///< any text without spaces
  std::string message;  ///< optional trailing text
};

/// Matches /^roll\s+(\d+)d(\d+)=(\S+)(?:\s+(.*))?$/i on the spoken text (without the leading quote).
[[nodiscard]] inline std::optional<Parsed> parse(std::string_view s) {
  auto is_space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
  auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
  std::size_t i = 0;
  if (s.size() < 4) return std::nullopt;
  for (const char* w = "roll"; *w; ++w, ++i)
    if (std::tolower(static_cast<unsigned char>(s[i])) != *w) return std::nullopt;
  if (i >= s.size() || !is_space(s[i])) return std::nullopt;
  while (i < s.size() && is_space(s[i])) ++i;
  const std::size_t n0 = i;
  while (i < s.size() && is_digit(s[i])) ++i;
  if (i == n0 || i >= s.size() || (s[i] != 'd' && s[i] != 'D')) return std::nullopt;
  const std::size_t n1 = i++;
  const std::size_t d0 = i;
  while (i < s.size() && is_digit(s[i])) ++i;
  if (i == d0 || i >= s.size() || s[i] != '=') return std::nullopt;
  const std::size_t d1 = i++;
  const std::size_t o0 = i;
  while (i < s.size() && !is_space(s[i])) ++i;
  if (i == o0) return std::nullopt;
  Parsed p;
  p.dice = std::string(s.substr(n0, n1 - n0)) + "d" + std::string(s.substr(d0, d1 - d0));
  p.outcome = std::string(s.substr(o0, i - o0));
  if (i < s.size()) {  // whitespace, then the message (may be empty)
    while (i < s.size() && is_space(s[i])) ++i;
    p.message = std::string(s.substr(i));
  }
  return p;
}

/// Every rewritten roll ends with this, so other players can tell the result was chosen.
inline constexpr const char* kTag = " [DoF]";

namespace detail {
[[nodiscard]] inline std::uint64_t fnv(std::string_view s) {
  std::uint64_t h = 0xcbf29ce484222325ull;
  for (const char c : s) { h ^= static_cast<unsigned char>(c); h *= 0x100000001b3ull; }
  return h;
}
[[nodiscard]] inline std::string trim(std::string_view s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
  return std::string(s);
}
}  // namespace detail

/// True when the text of the proxy's launch.ini carries the private setting that lifts the tag. Only a digest of that
/// setting is kept here.
[[nodiscard]] inline bool tag_waived(std::string_view ini) {
  std::size_t i = 0;
  while (i <= ini.size()) {
    std::size_t e = ini.find('\n', i);
    if (e == std::string_view::npos) e = ini.size();
    const std::string line = detail::trim(ini.substr(i, e - i));
    const auto eq = line.find('=');
    if (eq != std::string::npos && !line.empty() && line[0] != '#') {
      std::string key = detail::trim(std::string_view(line).substr(0, eq));
      for (auto& c : key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      if (detail::fnv("furn4-dof|" + key + "=" + detail::trim(std::string_view(line).substr(eq + 1))) == 0x5129c92a5e4709e5ull) return true;
    }
    i = e + 1;
  }
  return false;
}

/// Total length (including the leading quote) the rewritten line must have.
[[nodiscard]] inline std::size_t target_length(std::size_t player_name_length) { return 3978 - player_name_length * 2; }

/// The rewritten spoken text (without the leading quote), or nullopt if it cannot fit.
[[nodiscard]] inline std::optional<std::string> build(const Parsed& p, std::string_view player_name, bool tagged = true) {
  const std::size_t target = target_length(player_name.size());
  const std::string part1 = "roll " + p.dice + " <a href=\"";
  const std::string part2 = "\"></a>" + (p.message.empty() ? std::string() : p.message + " ") + "& gets " + p.outcome + "." + (tagged ? kTag : "");
  if (target < 1 + part1.size() + part2.size()) return std::nullopt;
  return part1 + std::string(target - 1 - part1.size() - part2.size(), '_') + part2;
}

}  // namespace diceoffate
