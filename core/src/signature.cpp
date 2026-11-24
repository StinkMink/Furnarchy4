#include "furn/signature.hpp"

#include <cctype>

namespace furn {

std::optional<Pattern> Pattern::parse(std::string_view t) {
  Pattern p;
  auto hv = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::size_t i = 0;
  while (i < t.size()) {
    if (std::isspace(static_cast<unsigned char>(t[i]))) { ++i; continue; }
    if (t[i] == '?') {
      i += (i + 1 < t.size() && t[i + 1] == '?') ? 2 : 1;
      p.bytes_.push_back(0);
      p.wild_.push_back(true);
      continue;
    }
    if (i + 1 >= t.size()) return std::nullopt;
    const int hi = hv(t[i]), lo = hv(t[i + 1]);
    if (hi < 0 || lo < 0) return std::nullopt;
    p.bytes_.push_back(static_cast<std::uint8_t>(hi * 16 + lo));
    p.wild_.push_back(false);
    i += 2;
  }
  if (p.bytes_.empty()) return std::nullopt;
  return p;
}

bool Pattern::matches_at(std::span<const std::uint8_t> d, std::size_t pos) const noexcept {
  if (pos > d.size() || d.size() - pos < bytes_.size()) return false;
  for (std::size_t i = 0; i < bytes_.size(); ++i)
    if (!wild_[i] && d[pos + i] != bytes_[i]) return false;
  return true;
}

std::vector<std::size_t> Pattern::find_all(std::span<const std::uint8_t> d, std::size_t limit) const {
  std::vector<std::size_t> out;
  if (d.size() < bytes_.size()) return out;
  // Anchor on the first non-wild byte for speed.
  std::size_t anchor = 0;
  while (anchor < bytes_.size() && wild_[anchor]) ++anchor;
  for (std::size_t pos = 0; pos + bytes_.size() <= d.size() && out.size() < limit; ++pos) {
    if (anchor < bytes_.size() && d[pos + anchor] != bytes_[anchor]) continue;
    if (matches_at(d, pos)) out.push_back(pos);
  }
  return out;
}

}  // namespace furn
