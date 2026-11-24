#pragma once
// ToasterMadness: pure logic. Rewrites the colour code (species) in server lines so chosen players appear as toasters
// (species 118). Frames are left alone.
#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <string_view>

#include "furn/protocol.hpp"

namespace toaster {

inline constexpr unsigned kToasterSpecies = 118;  // avatar/species number of the toaster

/// Length of a colour code starting at c[0]: 't' codes are 14 characters, 'w' codes 16; 0 if it is neither.
[[nodiscard]] inline std::size_t code_length(std::string_view c) {
  if (c.empty()) return 0;
  const std::size_t n = c[0] == 't' ? 14 : c[0] == 'w' ? 16 : 0;
  return n && c.size() >= n ? n : 0;
}

/// The same colour code (colours and gender kept) but with the species set to the toaster. A 't' code stores the
/// species as number-1 in one digit followed by the "digo" (cleared); a 'w' code stores the number as low and high digits.
[[nodiscard]] inline std::string toast_colors(std::string_view code) {
  const std::size_t n = code_length(code);
  if (!n) return std::string(code);
  std::string s(code.substr(0, n));
  if (s[0] == 't') {
    s[12] = static_cast<char>(35 + (kToasterSpecies - 1));
    s[13] = static_cast<char>(35);
  } else {
    s[14] = static_cast<char>(35 + kToasterSpecies % 220);
    s[15] = static_cast<char>(35 + kToasterSpecies / 220);
  }
  return s;
}

[[nodiscard]] inline std::string short_name(std::string_view n) { return furn::protocol::make_shortname(n); }

/// Name inside a '<' create line (after uid4 x2 y2 frame2): length byte then the name.
[[nodiscard]] inline std::optional<std::string> create_line_name(std::string_view l) {
  if (l.size() < 12 || l[0] != '<') return std::nullopt;
  const auto lenc = static_cast<unsigned char>(l[11]);
  if (lenc < 35) return std::nullopt;
  const std::size_t n = lenc - 35u;
  if (l.size() < 12 + n) return std::nullopt;
  return std::string(l.substr(12, n));
}
/// The colour code in a '<' line: 't' + 13 chars or 'w' + 15 chars right after the name.
[[nodiscard]] inline std::string create_line_colors(std::string_view l) {
  const auto nm = create_line_name(l);
  if (!nm) return {};
  const std::size_t at = 12 + nm->size();
  if (at >= l.size()) return {};
  const std::size_t len = l[at] == 't' ? 14 : l[at] == 'w' ? 16 : 0;
  if (!len || at + len > l.size()) return {};
  return std::string(l.substr(at, len));
}

/// Rewrites one inbound line so the chosen player's colour code says "toaster". The frame (pose and direction) is NOT
/// touched: in the 3.x client the frame is a per-species index, so changing it makes people sit. Returns the new line, or
/// nullopt if it doesn't apply (or the colours are already the toaster's).
template <typename UidToast, typename NameToast>
[[nodiscard]] std::optional<std::string> rewrite(std::string_view l, UidToast is_toaster_uid, NameToast is_toaster_name) {
  using furn::protocol::decode_b220;
  std::size_t at = 0;
  if (l.size() < 7) return std::nullopt;
  if (l[0] == '<') {
    const auto nm = create_line_name(l);
    if (!nm || !is_toaster_name(*nm)) return std::nullopt;
    at = 12 + nm->size();
  } else if (l[0] == 'B') {
    if (!is_toaster_uid(decode_b220(l.substr(1, 4)))) return std::nullopt;
    at = 7;
  } else {
    return std::nullopt;
  }
  if (at >= l.size()) return std::nullopt;
  const std::size_t n = code_length(l.substr(at));
  if (!n) return std::nullopt;
  const std::string t = toast_colors(l.substr(at, n));
  if (t == l.substr(at, n)) return std::nullopt;
  std::string out(l);
  out.replace(at, n, t);
  return out;
}

/// `B` line that makes an already-visible avatar change look: uid, frame, colours.
[[nodiscard]] inline std::string update_line(unsigned uid, unsigned frame, std::string_view colors) {
  return "B" + furn::protocol::encode_b220(uid, 4) + furn::protocol::encode_b220(frame, 2) + std::string(colors);
}

class List {
 public:
  [[nodiscard]] bool has(std::string_view name) const { return names_.count(short_name(name)) > 0; }
  bool add(std::string_view name) { const auto s = short_name(name); return !s.empty() && names_.insert(s).second; }
  bool remove(std::string_view name) { return names_.erase(short_name(name)) > 0; }
  void clear() { names_.clear(); }
  [[nodiscard]] std::size_t size() const { return names_.size(); }
  [[nodiscard]] const std::set<std::string>& all() const { return names_; }
  [[nodiscard]] std::string serialize() const { std::string o; for (const auto& n : names_) o += n + "\n"; return o; }
  void parse(std::string_view text) {
    names_.clear();
    std::size_t from = 0;
    while (from < text.size()) {
      auto nl = text.find('\n', from);
      if (nl == std::string_view::npos) nl = text.size();
      auto line = text.substr(from, nl - from);
      if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
      add(line);
      from = nl + 1;
    }
  }

 private:
  std::set<std::string> names_;
};

}  // namespace toaster
