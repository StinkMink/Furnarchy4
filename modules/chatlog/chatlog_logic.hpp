#pragma once
// Chat Logger: turns chat lines from the server into plain-text log lines and decides which file they go to.
// No I/O and no Win32 here, so it is unit-tested natively.
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <map>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "furn/protocol.hpp"
#include "furn/text.hpp"
#include "furn/wire.hpp"

namespace chatlog {

enum class Mode { Day, Dream, DreamDay };
enum class Kind { Say, Whisper, Emote, Roll, System };

struct Entry {
  Kind kind = Kind::System;
  std::string who;   ///< speaker (for a sent whisper: "You -> name")
  std::string text;  ///< plain UTF-8
};

inline const char* mode_name(Mode m) { return m == Mode::Day ? "day" : m == Mode::Dream ? "dream" : "both"; }
inline std::optional<Mode> parse_mode(std::string_view s) {
  if (furn::text::iequals(s, "day")) return Mode::Day;
  if (furn::text::iequals(s, "dream")) return Mode::Dream;
  if (furn::text::iequals(s, "both") || furn::text::iequals(s, "dreamday")) return Mode::DreamDay;
  return std::nullopt;
}

/// Wire text (Latin-1 bytes with &entities;) -> UTF-8.
inline std::string to_utf8(std::string_view wire) {
  std::string out;
  for (const char32_t cp : furn::protocol::decode_entities(wire)) {
    if (cp < 0x80) out.push_back(static_cast<char>(cp));
    else if (cp < 0x800) { out.push_back(static_cast<char>(0xC0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else if (cp < 0x10000) { out.push_back(static_cast<char>(0xE0 | (cp >> 12))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
    else { out.push_back(static_cast<char>(0xF0 | (cp >> 18))); out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
  }
  return out;
}

inline std::string plain(std::string_view markup) {
  std::string t = to_utf8(furn::text::strip_markup(markup));
  while (!t.empty() && (t.back() == ' ' || t.back() == '\r' || t.back() == '\n')) t.pop_back();
  std::size_t b = 0;
  while (b < t.size() && t[b] == ' ') ++b;
  return t.substr(b);
}

/// "(..." line from the server. Own speech comes back as: You say, "text"
inline std::optional<Entry> classify(std::string_view line, const std::string& self) {
  if (line.size() < 2 || line[0] != '(') return std::nullopt;
  if (const auto w = furn::wire::parse_inbound_whisper(line)) return Entry{Kind::Whisper, furn::wire::display_name(w->from_name), plain(w->message)};
  if (const auto w = furn::wire::parse_whisper_echo(line))
    return Entry{Kind::Whisper, "You -> " + furn::wire::display_name(w->to_name), plain(w->message)};
  const std::string_view body = line.substr(1);
  const auto name_end = body.find("</name>");
  if (body.rfind("<name shortname='", 0) == 0 && name_end != std::string_view::npos && body.compare(name_end + 7, 2, ": ") == 0) {
    const auto gt = body.find('>');
    return Entry{Kind::Say, plain(body.substr(gt + 1, name_end - gt - 1)), plain(body.substr(name_end + 9))};
  }
  const bool emote = body.rfind("<font color='emote'><name", 0) == 0;
  const bool roll = body.rfind("<font color='roll'>", 0) == 0;
  if ((emote || roll) && name_end != std::string_view::npos) {
    const auto nm = body.find("<name");
    const auto gt = body.find('>', nm);
    const std::string who = plain(body.substr(gt + 1, name_end - gt - 1));
    const std::string rest = plain(body.substr(name_end + 7));
    return Entry{emote ? Kind::Emote : Kind::Roll, who, rest};
  }
  const std::string t = plain(body);
  if (t.empty()) return std::nullopt;
  if (t.rfind("You say, \"", 0) == 0 && t.size() > 11 && t.back() == '"') return Entry{Kind::Say, self.empty() ? "You" : self, t.substr(10, t.size() - 11)};
  return Entry{Kind::System, {}, t};
}

inline std::string format(const Entry& e, const std::string& time_text) {
  std::string out = time_text.empty() ? "" : "[" + time_text + "] ";
  switch (e.kind) {
    case Kind::Say: return out + e.who + ": " + e.text;
    case Kind::Whisper: return out + "(whisper) " + e.who + ": " + e.text;
    case Kind::Emote: return out + "* " + e.who + (e.text.empty() || e.text[0] == ' ' || e.text[0] == '\'' || e.text[0] == ',' ? "" : " ") + e.text;
    case Kind::Roll: return out + "* " + e.who + " " + e.text;
    case Kind::System: return out + "-- " + e.text;
  }
  return out;
}

/// Safe as a Windows file or folder name.
inline std::string sanitize(std::string_view s) {
  std::string o;
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (c == '|') o.push_back(' ');  // Furcadia's space
    else if (u < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) o.push_back('_');
    else o.push_back(c);
  }
  while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
  std::size_t b = 0;
  while (b < o.size() && o[b] == ' ') ++b;
  o = o.substr(b);
  if (o.size() > 60) o.resize(60);
  while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
  if (o.empty()) o = "unknown dream";
  return o;
}

/// Where a line goes. `dream` is the display name of the current dream, `date` is YYYY-MM-DD.
inline std::filesystem::path log_path(const std::filesystem::path& root, Mode m, const std::string& dream, const std::string& date) {
  switch (m) {
    case Mode::Day: return root / (date + ".log");
    case Mode::Dream: return root / (sanitize(dream) + ".log");
    case Mode::DreamDay: return root / sanitize(dream) / (date + ".log");
  }
  return root / (date + ".log");
}

/// "]q name id": the dream the player just entered (display name, id).
inline std::optional<std::pair<std::string, std::string>> parse_dream(std::string_view line) {
  if (line.size() < 6 || line.substr(0, 3) != "]q ") return std::nullopt;
  const auto sp = line.rfind(' ');
  if (sp <= 3) return std::nullopt;
  const std::string id(line.substr(sp + 1));
  if (id.empty()) return std::nullopt;
  return std::make_pair(furn::wire::display_name(line.substr(3, sp - 3)), id);
}

/// "]q td2824599586 2824599586 modern": a player dream's temporary folder (td + digits) rather than a name. Main maps carry their file name
/// ("]q pmfurn 2859204865 modern").
inline bool is_temp_dream(std::string_view first_word) {
  if (first_word.size() < 3 || first_word[0] != 't' || first_word[1] != 'd') return false;
  return std::all_of(first_word.begin() + 2, first_word.end(), [](char c) { return c >= '0' && c <= '9'; });
}
/// The first word after "]q " (the map file name or temp folder), or "" if this is not a ]q line.
inline std::string q_key(std::string_view line) {
  if (line.size() < 4 || line.substr(0, 3) != "]q ") return {};
  const auto sp = line.find(' ', 3);
  return std::string(line.substr(3, sp == std::string_view::npos ? std::string_view::npos : sp - 3));
}
/// The server tells you whose dream you entered: "(You enter the dream of Xistri.)" and, from the player list, "One player in the dream of Xistri ."
/// Returns the owner's name.
/// Works on a wire line ("(..."), or on the text of a chat-box line. The sentence has to open the line, so a player saying it cannot fake it.
inline std::optional<std::string> parse_dream_owner(std::string_view line) {
  if (line.size() < 8 || line.find("the dream of ") == std::string_view::npos) return std::nullopt;
  std::string t = plain(line);
  while (!t.empty() && (t[0] == '(' || t[0] == ' ')) t.erase(0, 1);
  std::string key;
  std::size_t from = 0;
  for (const char* lead : {"You enter the dream of ", "One player in the dream of "}) {
    const auto at = t.find(lead);
    // The sentence opens the line; only a time stamp or a bracket may stand in front of it.
    if (at == std::string::npos || at > 14) continue;
    if (t.find_first_not_of("()[]0123456789: ", 0) != at) continue;
    key = lead;
    from = at;
  }
  if (key.empty()) return std::nullopt;
  std::string name = t.substr(from + key.size());
  while (!name.empty() && (name.back() == '.' || name.back() == ')' || name.back() == ' ')) name.pop_back();
  for (auto& c : name) if (c == '|') c = ' ';
  if (name.empty() || name.size() > 40) return std::nullopt;
  return name;
}

/// Follows which dream the player is in. A player dream's owner is announced by a chat line and its temporary folder by "]q", in either
/// order and some seconds apart, so the owner is held for a while and bound to the next folder; a folder seen again keeps its name.
class DreamTracker {
 public:
  /// An owner line was seen ("You enter the dream of X"). Returns true if the current dream name changed.
  bool on_owner(const std::string& owner, std::uint64_t now_ms) {
    const std::string name = owner + "'s dream";
    const bool first_announce = pending_.empty();  // the line is sent twice; only the first one starts a visit
    pending_ = name;
    pending_ms_ = now_ms;
    if (!folder_.empty()) by_folder_[folder_] = name;  // the owner line came after the ]q
    const bool changed = name != current_ || first_announce;
    current_ = name;
    return changed;
  }
  /// "]q <key> ..." was seen. A main map's file name is its name; a temp folder takes the owner announced just before, or the one it had last time.
  /// Returns true if the current dream name changed.
  bool on_q(const std::string& key, std::uint64_t now_ms) {
    folder_ = key;
    std::string name;
    bool announced = false;  // the owner line already told the log about this visit
    if (!is_temp_dream(key)) {
      name = furn::wire::display_name(key);
      folder_.clear();
    } else if (!pending_.empty() && now_ms - pending_ms_ < 20000) {
      name = pending_;
      announced = true;
      by_folder_[key] = name;
    } else if (const auto it = by_folder_.find(key); it != by_folder_.end()) {
      name = it->second;
    }
    pending_.clear();
    current_ = name;
    return !name.empty() && !announced;
  }
  void reset() { current_.clear(); pending_.clear(); folder_.clear(); }
  [[nodiscard]] const std::string& current() const { return current_; }

 private:
  std::string current_, pending_, folder_;
  std::uint64_t pending_ms_ = 0;
  std::map<std::string, std::string> by_folder_;
};

inline std::string date_text(std::time_t t) {
  char b[16];
  std::tm tmv{};
#if defined(_WIN32)
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  std::strftime(b, sizeof b, "%Y-%m-%d", &tmv);
  return b;
}
inline std::string time_text(std::time_t t) {
  char b[16];
  std::tm tmv{};
#if defined(_WIN32)
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  std::strftime(b, sizeof b, "%H:%M:%S", &tmv);
  return b;
}

}  // namespace chatlog
