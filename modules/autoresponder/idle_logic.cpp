#include "idle_logic.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace idlehands {

std::string tag_substitute(std::string_view str, std::int64_t dt, std::string_view player,
                           std::string_view idle_reason) {
  if (dt < 0) dt = 0;
  std::ostringstream out;
  for (std::size_t i = 0; i < str.size(); ++i) {
    if (str[i] != '%') {
      out << str[i];
      continue;
    }
    auto is = [&](std::string_view tok) { return str.compare(i, tok.size(), tok) == 0; };
    if (is("%player")) { out << player; i += 6; }
    else if (is("%idlemsg")) { out << idle_reason; i += 7; }
    else if (is("%d")) { out << dt / 86400; ++i; }
    else if (is("%h")) { out << (dt / 3600) % 24; ++i; }
    else if (is("%H")) { out << dt / 3600; ++i; }
    else if (is("%m")) { out << (dt / 60) % 60; ++i; }
    else if (is("%M")) { out << dt / 60; ++i; }
    else if (is("%s")) { out << dt % 60; ++i; }
    else if (is("%S")) { out << dt; ++i; }
    else out << '%';
  }
  return out.str();
}

std::int64_t to_seconds(const std::vector<std::string>& f) {
  // "90", "1 30" (positional: [d] [h] [m] s from the right) or with units: "30s", "5m", "2h", "1d" ("5m 30s" adds them up).
  bool units = false;
  for (const auto& t : f) units = units || (!t.empty() && std::isalpha(static_cast<unsigned char>(t.back())));
  if (units) {
    std::int64_t sum = 0;
    for (const auto& t : f) {
      if (t.empty()) continue;
      std::int64_t m = 1;
      switch (std::tolower(static_cast<unsigned char>(t.back()))) {
        case 'm': m = 60; break;
        case 'h': m = 3600; break;
        case 'd': m = 86400; break;
        default: break;  // "s" or a bare number: seconds
      }
      sum += std::atoll(t.c_str()) * m;
    }
    return sum;
  }
  const std::size_t n = std::min<std::size_t>(f.size(), 4);
  static constexpr std::int64_t mult[4] = {1, 60, 3600, 86400};
  std::int64_t r = 0;
  for (std::size_t i = 0; i < n; ++i) r += std::atoll(f[n - 1 - i].c_str()) * mult[i];
  return r;
}

std::string short_name(std::string_view name) {
  std::string s;
  for (const char c : name)
    if (c != ' ' && c != '|') s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return s;
}

// ---- settings persistence -----------------------------------------------------------------

namespace {
std::string join_lines(const std::vector<std::string>& v, const char* key) {
  std::string out;
  for (const auto& s : v) out += std::string(key) + "=" + s + "\n";
  return out;
}
std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}
template <typename Fn>
void for_each_kv(std::string_view text, Fn&& fn) {
  while (!text.empty()) {
    const auto nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
    line = trim(line);
    if (line.empty() || line.front() == '#') continue;
    const auto eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    std::string key(trim(line.substr(0, eq)));
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return std::tolower(c); });
    std::string_view value = line.substr(eq + 1);
    while (!value.empty() && (value.back() == '\r')) value.remove_suffix(1);
    fn(key, value);  // value keeps interior/leading spaces on purpose
  }
}
}  // namespace

std::string Settings::serialize_options() const {
  std::ostringstream o;
  o << "autoidle=" << auto_idle_sec << "\nreporttimeaway=" << (report_time_away ? "true" : "false")
    << "\nblacklistinvert=" << (blacklist_invert ? "true" : "false") << "\n";
  o << join_lines(blacklist, "blacklist") << join_lines(enter_commands, "enter") << join_lines(exit_commands, "exit");
  return o.str();
}

void Settings::parse_options(std::string_view text) {
  bool first_bl = true, first_enter = true, first_exit = true;
  for_each_kv(text, [&](const std::string& k, std::string_view v) {
    if (k == "autoidle") auto_idle_sec = std::max<std::int64_t>(0, std::atoll(std::string(v).c_str()));
    else if (k == "reporttimeaway") report_time_away = trim(v) == "true";
    else if (k == "blacklistinvert") blacklist_invert = trim(v) == "true";
    else if (k == "blacklist") { if (first_bl) { blacklist.clear(); first_bl = false; } blacklist.emplace_back(trim(v)); }
    else if (k == "enter" || k == "exit") {
      const std::string cmd(trim(v));
      if (cmd.rfind("echo ", 0) == 0) return;  // the old built-in defaults: "echo" is not a command, so they never showed anything
      auto& list = k == "enter" ? enter_commands : exit_commands;
      bool& first = k == "enter" ? first_enter : first_exit;
      if (first) { list.clear(); first = false; }
      list.push_back(cmd);
    }
  });
}

std::string Settings::serialize_profile() const { return "awaytag=" + away_tag + "\nawaymsg=" + away_msg + "\n"; }

void Settings::parse_profile(std::string_view text) {
  for_each_kv(text, [&](const std::string& k, std::string_view v) {
    if (k == "awaytag") away_tag = std::string(v);
    else if (k == "awaymsg") away_msg = std::string(v);
  });
}

// ---- core ---------------------------------------------------------------------------------

std::int64_t IdleCore::away_seconds(std::int64_t now_ms) const noexcept {
  return std::max<std::int64_t>(0, now_ms - (away_ ? away_since_ms_ : last_action_ms_)) / 1000;
}

void IdleCore::set_enabled(bool enabled, std::int64_t now_ms) {
  if (enabled == enabled_) return;
  enabled_ = enabled;
  if (enabled_) {
    last_action_ms_ = now_ms;
    if (away_) update_tag(now_ms);
  } else if (away_) {
    sink_.set_desctag("");  // hide the tag but remember we are away
  }
}

void IdleCore::set_away(bool on, std::int64_t now_ms) {
  if (on) {
    if (away_ || !enabled_) return;
    away_ = true;
    away_since_ms_ = last_action_ms_;
    tag_left_ = kTagUpdateMs;
    update_tag(now_ms);
    sink_.speak(std::string("You are now away") + (idle_msg_.empty() || idle_msg_ == kDefaultIdleMsg ? "" : ": " + idle_msg_) + (locked_ ? "." : ". Send a chat message (or type @afk) to come back."));
    for (const auto& c : s_.enter_commands) sink_.run_command(c);
  } else {
    if (!away_) return;
    away_ = false;
    sink_.set_desctag("");
    recent_.clear();
    sink_.speak("You are no longer away.");
    if (s_.report_time_away)
      sink_.speak(tag_substitute("You were away for %d days, %h hours, %m minutes, and %s seconds.",
                                 away_seconds(now_ms)));
    for (const auto& c : s_.exit_commands) sink_.run_command(c);
  }
}

void IdleCore::update_tag(std::int64_t now_ms) {
  if (!away_ || !enabled_ || s_.away_tag.empty()) return;
  sink_.set_desctag(tag_substitute(s_.away_tag, away_seconds(now_ms), {}, idle_msg_));
}

void IdleCore::on_message_sent(std::int64_t when_ms) {
  if (locked_) return;
  if (away_) set_away(false, when_ms);
  last_action_ms_ = std::max(last_action_ms_, when_ms);
}

void IdleCore::on_input(std::int64_t when_ms) {
  // While away, input is ignored: the time away keeps counting and only a sent message (or @afk) brings you back.
  if (locked_ || away_) return;
  last_action_ms_ = std::max(last_action_ms_, when_ms);
}

void IdleCore::tick(std::int64_t now_ms, std::int64_t last_input_ms) {
  const std::int64_t dt = last_tick_ms_ < 0 ? 0 : now_ms - last_tick_ms_;
  last_tick_ms_ = now_ms;

  // Real input newer than our last recorded action only restarts the idle timer; it never ends away mode.
  if (last_input_ms > last_action_ms_) on_input(last_input_ms);

  for (auto it = recent_.begin(); it != recent_.end();) {
    if (dt >= it->ttl) it = recent_.erase(it);
    else { it->ttl -= dt; ++it; }
  }
  if (!enabled_) return;

  keepalive_left_ -= dt;
  if (keepalive_left_ <= 0) {
    keepalive_left_ = kKeepAliveMs;
    sink_.send_line("iamhere");
  }
  if (away_) {
    tag_left_ -= dt;
    if (tag_left_ <= 0) {
      tag_left_ = kTagUpdateMs;
      update_tag(now_ms);
    }
  } else if (!locked_ && s_.auto_idle_sec > 0 && last_action_ms_ > 0 &&
             now_ms - last_action_ms_ >= s_.auto_idle_sec * 1000) {
    idle_msg_ = kDefaultIdleMsg;
    set_away(true, now_ms);
  }
}

bool IdleCore::command(const std::vector<std::string>& a, std::int64_t now_ms) {
  if (a.empty()) return false;
  std::string name = a[0];
  std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
  if (name == "afk") {  // immune to locks
    if (!away_ || a.size() > 1) {
      if (!away_) last_action_ms_ = now_ms;  // changing the reason while away must not restart the clock
      std::string reason;
      for (std::size_t i = 1; i < a.size(); ++i) reason += (i > 1 ? " " : "") + a[i];
      idle_msg_ = reason.empty() ? kDefaultIdleMsg : reason;
      if (!enabled_) { sink_.speak("Auto-Responder is switched off; click its icon (or use @modon autoresponder) first."); return true; }
      if (away_) update_tag(now_ms);  // already away: just change the reason
      else set_away(true, now_ms);
    } else {
      set_away(false, now_ms);  // report first: it measures from when the away period began
      last_action_ms_ = now_ms;
    }
    return true;
  }
  if (name == "aff") {
    if (!away_ || a.size() > 1) {
      idle_msg_ = kDefaultIdleMsg;
      last_action_ms_ = now_ms - to_seconds(std::vector<std::string>(a.begin() + 1, a.end())) * 1000;
      if (!enabled_) { sink_.speak("Auto-Responder is switched off; click its icon (or use @modon autoresponder) first."); return true; }
      if (away_) { away_since_ms_ = last_action_ms_; update_tag(now_ms); }
      else set_away(true, now_ms);
    } else {
      set_away(false, now_ms);
      last_action_ms_ = now_ms;
    }
    return true;
  }
  if (name == "afflock") {
    ++locked_;
    sink_.speak("Locked. (" + std::to_string(locked_) + ")");
    return true;
  }
  if (name == "affunlock") {
    if (locked_ > 0) --locked_;
    sink_.speak(locked_ > 0 ? "Lock decreased. (" + std::to_string(locked_) + ")" : "Unlocked.");
    return true;
  }
  return false;
}

void IdleCore::on_whisper_in(std::string_view from_short, std::string_view from_display, std::int64_t now_ms) {
  if (!enabled_ || s_.away_msg.empty()) return;
  const std::string who = short_name(from_short);
  bool listed = false;
  for (const auto& b : s_.blacklist)
    if (short_name(b) == who) { listed = true; break; }
  // Normal: reply to everyone while away except blacklisted names. Inverted: reply only to listed names.
  const bool wanted = s_.blacklist_invert ? listed : (away_ && !listed);
  if (!wanted) return;
  for (const auto& r : recent_)
    if (r.short_name == who) return;  // already answered recently
  recent_.push_back({who, kReplyTtlMs});
  const std::string text = tag_substitute(s_.away_msg, away_seconds(now_ms), from_display, idle_msg_);
  sink_.send_line("wh %" + std::string(from_short) + " " + text);
}

void IdleCore::on_whisper_out(std::string_view to_short, std::int64_t) {
  if (!away_) return;
  const std::string who = short_name(to_short);
  for (auto& r : recent_)
    if (r.short_name == who) { r.ttl = kReplyTtlMs; return; }
}

void IdleCore::on_disconnected() {
  recent_.clear();
  keepalive_left_ = kKeepAliveMs;
}

}  // namespace idlehands
