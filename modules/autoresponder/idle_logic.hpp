#pragma once
// Idle Hands (part of the Auto-Responder module): away/idle status with whisper auto-replies and a description tag.
// Pure logic (no Furnarchy types) so it can be unit tested; the module adapter lives in autoresponder.cpp.
// Behaviour follows Furnarchy 2's Idle Hands 1.2-r5.
#include <cstdint>
#include <list>
#include <string>
#include <string_view>
#include <vector>

namespace idlehands {

inline constexpr std::int64_t kKeepAliveMs = 600'000;
inline constexpr std::int64_t kTagUpdateMs = 60'000;
inline constexpr std::int64_t kReplyTtlMs = 900'000;
inline constexpr std::int64_t kDefaultAutoIdleSec = 300;
inline constexpr const char* kDefaultIdleMsg = "Auto-Idle";
inline constexpr const char* kDefaultAwayTag = "[AFF %hh,%mm]";
inline constexpr const char* kDefaultAwayMsg = "Sorry, %player, I'm currently away!";

/// %d days, %h hours (0-23), %H total hours, %m minutes (0-59), %M total minutes,
/// %s seconds (0-59), %S total seconds, %player, %idlemsg. Unknown %x sequences are kept.
[[nodiscard]] std::string tag_substitute(std::string_view text, std::int64_t seconds, std::string_view player = {},
                                         std::string_view idle_reason = {});
/// "1 30" -> 90 s; up to 4 fields: [d] [h] [m] s from the right. With units: "30s", "5m", "1h 5m" (seconds when no unit).
[[nodiscard]] std::int64_t to_seconds(const std::vector<std::string>& fields);
/// Removes spaces and '|' and lower-cases (Furcadia short name, simplified).
[[nodiscard]] std::string short_name(std::string_view name);

struct Settings {
  std::int64_t auto_idle_sec = kDefaultAutoIdleSec;  ///< 0 = never auto-idle
  bool report_time_away = true;
  bool blacklist_invert = false;  ///< true: ONLY blacklisted names get replies
  std::string away_tag = kDefaultAwayTag;   ///< per character
  std::string away_msg = kDefaultAwayMsg;   ///< per character
  std::vector<std::string> blacklist;
  std::vector<std::string> enter_commands;  ///< extra proxy commands to run when going away (the module itself now announces it)
  std::vector<std::string> exit_commands;

  /// Global options (key=value lines).
  [[nodiscard]] std::string serialize_options() const;
  void parse_options(std::string_view text);
  /// Per-character profile (away_tag / away_msg).
  [[nodiscard]] std::string serialize_profile() const;
  void parse_profile(std::string_view text);
};

/// Everything the logic needs from the outside world.
class Sink {
 public:
  virtual ~Sink() = default;
  virtual void speak(const std::string& markup) = 0;
  virtual void send_line(const std::string& wire_line) = 0;
  virtual void run_command(const std::string& command) = 0;
  virtual void set_desctag(const std::string& text) = 0;  ///< "" removes the tag
};

class IdleCore {
 public:
  IdleCore(Settings& settings, Sink& sink) : s_(settings), sink_(sink) {}

  void set_enabled(bool enabled, std::int64_t now_ms);
  [[nodiscard]] bool enabled() const noexcept { return enabled_; }
  [[nodiscard]] bool away() const noexcept { return away_; }
  [[nodiscard]] int locked() const noexcept { return locked_; }
  [[nodiscard]] const std::string& idle_message() const noexcept { return idle_msg_; }

  /// A chat message (speech, emote, shout or whisper) was really sent at `when_ms` (steady clock). This is the only thing that
  /// ends away mode, and not while locked (@afflock).
  void on_message_sent(std::int64_t when_ms);
  /// Other input (key presses, mouse, movement) at `when_ms`: restarts the auto-idle timer while present, never ends away mode.
  void on_input(std::int64_t when_ms);
  /// Call about every 100-200 ms. `last_input_ms` is the time of the last real input.
  void tick(std::int64_t now_ms, std::int64_t last_input_ms);

  /// "afk", "aff", "afflock", "affunlock" (args[0] is the command). True if handled.
  bool command(const std::vector<std::string>& args, std::int64_t now_ms);

  void on_whisper_in(std::string_view from_short, std::string_view from_display, std::int64_t now_ms);
  void on_whisper_out(std::string_view to_short, std::int64_t now_ms);

  /// Forget connection-specific timers (call on disconnect).
  void on_disconnected();

 private:
  void set_away(bool on, std::int64_t now_ms);
  void update_tag(std::int64_t now_ms);
  [[nodiscard]] std::int64_t away_seconds(std::int64_t now_ms) const noexcept;

  struct Recent {
    std::string short_name;
    std::int64_t ttl;
  };
  Settings& s_;
  Sink& sink_;
  bool enabled_ = false;
  bool away_ = false;
  int locked_ = 0;
  std::string idle_msg_ = kDefaultIdleMsg;
  std::int64_t last_action_ms_ = 0;
  std::int64_t away_since_ms_ = 0;  ///< when the current away period began (for the time-away report, tag and reply)
  std::int64_t last_tick_ms_ = -1;
  std::int64_t keepalive_left_ = kKeepAliveMs;
  std::int64_t tag_left_ = kTagUpdateMs;
  std::list<Recent> recent_;
};

}  // namespace idlehands
