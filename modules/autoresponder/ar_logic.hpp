#pragma once
// Auto-Responder: pure logic (no Furnarchy types) so it can be unit tested. The adapter is autoresponder.cpp.
// A rule = scope + glob pattern + reply. Replies are rate-limited per person and globally so two
// responders can never ping-pong each other forever.
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "furn/text.hpp"

namespace autoresp {

enum class Scope { Whisper, Say, Emote, Any };

struct Rule {
  Scope scope = Scope::Whisper;
  std::string pattern;  ///< glob: * any run, ? any char; matched case-insensitively against the whole message
  std::string reply;    ///< %name %short %message %player
  bool say_back = false;  ///< false: whisper the reply; true: say it in the room
  bool enabled = true;
};

struct Settings {
  bool enabled = true;
  std::int64_t cooldown_sec = 300;  ///< per person, per rule-set (0 = reply every time)
  int global_per_minute = 10;
  std::vector<Rule> rules;
};

[[nodiscard]] inline const char* scope_name(Scope s) {
  switch (s) { case Scope::Whisper: return "whisper"; case Scope::Say: return "say"; case Scope::Emote: return "emote"; default: return "any"; }
}
[[nodiscard]] inline std::optional<Scope> parse_scope(std::string_view s) {
  const auto l = furn::text::to_lower(s);
  if (l == "whisper" || l == "wh") return Scope::Whisper;
  if (l == "say") return Scope::Say;
  if (l == "emote" || l == "me") return Scope::Emote;
  if (l == "any" || l == "all") return Scope::Any;
  return std::nullopt;
}

/// Case-insensitive glob over bytes (no locale, no regex).
[[nodiscard]] inline bool glob_match(std::string_view pat, std::string_view str) {
  const auto lc = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
  std::size_t p = 0, s = 0, star = std::string_view::npos, mark = 0;
  while (s < str.size()) {
    if (p < pat.size() && (pat[p] == '?' || lc(pat[p]) == lc(str[s]))) { ++p; ++s; }
    else if (p < pat.size() && pat[p] == '*') { star = p++; mark = s; }
    else if (star != std::string_view::npos) { p = star + 1; s = ++mark; }
    else return false;
  }
  while (p < pat.size() && pat[p] == '*') ++p;
  return p == pat.size();
}

/// A pattern without wildcards means "contains this text" (friendlier than whole-message match).
[[nodiscard]] inline bool rule_matches(const Rule& r, std::string_view msg) {
  if (r.pattern.find_first_of("*?") == std::string::npos) return glob_match("*" + r.pattern + "*", msg);
  return glob_match(r.pattern, msg);
}

[[nodiscard]] inline std::string expand(std::string_view tmpl, std::string_view name, std::string_view short_name,
                                        std::string_view message, std::string_view player) {
  std::string out;
  for (std::size_t i = 0; i < tmpl.size(); ++i) {
    if (tmpl[i] == '%') {
      const auto rest = tmpl.substr(i + 1);
      if (rest.starts_with("message")) { out += message; i += 7; continue; }
      if (rest.starts_with("player")) { out += player; i += 6; continue; }
      if (rest.starts_with("short")) { out += short_name; i += 5; continue; }
      if (rest.starts_with("name")) { out += name; i += 4; continue; }
    }
    out += tmpl[i];
  }
  return out;
}

/// rules.txt line: `scope | pattern | reply` or `scope! | pattern | reply` (the ! says it in the room instead of whispering).
[[nodiscard]] inline std::optional<Rule> parse_rule(std::string_view line) {
  line = furn::text::trim(line);
  if (line.empty() || line[0] == '#') return std::nullopt;
  const auto a = line.find('|');
  if (a == std::string_view::npos) return std::nullopt;
  const auto b = line.find('|', a + 1);
  if (b == std::string_view::npos) return std::nullopt;
  Rule r;
  auto sc = furn::text::trim(line.substr(0, a));
  if (!sc.empty() && sc.back() == '!') { r.say_back = true; sc.remove_suffix(1); }
  if (!sc.empty() && sc.front() == '-') { r.enabled = false; sc.remove_prefix(1); }
  const auto s = parse_scope(furn::text::trim(sc));
  if (!s) return std::nullopt;
  r.scope = *s;
  r.pattern = std::string(furn::text::trim(line.substr(a + 1, b - a - 1)));
  r.reply = std::string(furn::text::trim(line.substr(b + 1)));
  if (r.pattern.empty() || r.reply.empty()) return std::nullopt;
  return r;
}
[[nodiscard]] inline std::string serialize_rule(const Rule& r) {
  return std::string(r.enabled ? "" : "-") + scope_name(r.scope) + (r.say_back ? "!" : "") + " | " + r.pattern + " | " + r.reply;
}
[[nodiscard]] inline std::string serialize_rules(const Settings& s) {
  std::string o = "# Auto-Responder rules:  scope[!] | pattern | reply   (scope: whisper, say, emote, any; ! = say it in the room)\n"
                  "# Pattern: plain text = contains; * and ? are wildcards. Reply may use %name %short %message %player.\n";
  for (const auto& r : s.rules) o += serialize_rule(r) + "\n";
  return o;
}
inline void parse_rules(Settings& s, std::string_view text) {
  s.rules.clear();
  std::size_t from = 0;
  while (from <= text.size()) {
    auto nl = text.find('\n', from);
    if (nl == std::string_view::npos) nl = text.size();
    auto line = text.substr(from, nl - from);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (auto r = parse_rule(line)) s.rules.push_back(*r);
    from = nl + 1;
  }
}

struct Reply {
  bool say_back = false;
  std::string target_short;
  std::string text;
};

class Core {
 public:
  explicit Core(Settings& s) : s_(s) {}

  /// Returns the reply to send, if any. `now_ms` is a monotonic clock.
  [[nodiscard]] std::optional<Reply> on_message(Scope kind, std::string_view name, std::string_view short_name,
                                                std::string_view message, std::string_view player, std::int64_t now_ms) {
    if (!s_.enabled) return std::nullopt;
    if (!player.empty() && furn::text::iequals(name, player)) return std::nullopt;  // never answer ourselves
    for (const auto& r : s_.rules) {
      if (!r.enabled) continue;
      if (r.scope != Scope::Any && r.scope != kind) continue;
      if (!rule_matches(r, message)) continue;
      const std::string key = std::string(short_name);
      auto it = last_.find(key);
      if (s_.cooldown_sec > 0 && it != last_.end() && now_ms - it->second < s_.cooldown_sec * 1000) return std::nullopt;
      // global limiter: sliding one-minute window
      while (!window_.empty() && now_ms - window_.front() > 60'000) window_.erase(window_.begin());
      if (static_cast<int>(window_.size()) >= s_.global_per_minute) return std::nullopt;
      window_.push_back(now_ms);
      last_[key] = now_ms;
      ++replied_;
      return Reply{r.say_back, key, expand(r.reply, name, short_name, message, player)};
    }
    return std::nullopt;
  }
  void reset_memory() { last_.clear(); window_.clear(); }
  [[nodiscard]] int replied() const noexcept { return replied_; }

 private:
  Settings& s_;
  std::map<std::string, std::int64_t> last_;
  std::vector<std::int64_t> window_;
  int replied_ = 0;
};

}  // namespace autoresp
