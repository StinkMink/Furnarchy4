#pragma once
// Discord game detection: reading a user's "Playing" activity from the gateway's presence events, and the wording of the
// description tag. A Discord *bot* (added to a server the user is in, with the Presence intent) receives the events; the
// connection itself is in discord_gateway.hpp.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "winamp_logic.hpp"

namespace amp::discord {

inline constexpr const char* kDefaultTag = "[Playing %game]";
inline constexpr const char* kDefaultAnnounce = ":is playing %game.";

struct Game {
  std::wstring name, details, state;
  [[nodiscard]] bool playing() const { return !name.empty(); }
  friend bool operator==(const Game&, const Game&) = default;
};

/// Expands %game, %details and %state; markup in the values is escaped and the result converted to Latin-1.
inline std::string replace_tags(std::string_view fmt, const Game& g) {
  const std::wstring name = escape_markup(g.name), details = escape_markup(g.details), state = escape_markup(g.state);
  std::string out;
  const auto push = [&](wchar_t c) { out.push_back(c < 256 ? static_cast<char>(static_cast<unsigned char>(c)) : '?'); };
  for (std::size_t i = 0; i < fmt.size(); ++i) {
    if (fmt[i] == '%') {
      const std::wstring* v = nullptr;
      std::size_t len = 0;
      if (fmt.compare(i, 5, "%game") == 0) { v = &name; len = 5; }
      else if (fmt.compare(i, 8, "%details") == 0) { v = &details; len = 8; }
      else if (fmt.compare(i, 6, "%state") == 0) { v = &state; len = 6; }
      if (v) {
        for (const wchar_t c : *v) push(c);
        i += len - 1;
        continue;
      }
    }
    push(static_cast<wchar_t>(static_cast<unsigned char>(fmt[i])));
  }
  return out;
}

/// The text before the first and after the last placeholder (what a stale copy of the tag looks like). Latin-1.
inline std::pair<std::string, std::string> split_format(std::string_view fmt) {
  std::size_t first = std::string_view::npos, last_end = 0;
  for (const std::string_view key : {"%game", "%details", "%state"}) {
    const auto a = fmt.find(key);
    if (a == std::string_view::npos) continue;
    first = std::min(first, a);
    last_end = std::max(last_end, fmt.rfind(key) + key.size());
  }
  if (first == std::string_view::npos) return {replace_tags(fmt, Game{}), {}};
  return {replace_tags(fmt.substr(0, first), Game{}), replace_tags(fmt.substr(last_end), Game{})};
}

/// What @game says in chat: ":text" is an emote, anything else is spoken; empty when no game is being played.
inline std::string broadcast_line(std::string_view fmt, const Game& g) {
  if (fmt.empty() || !g.playing()) return {};
  if (fmt[0] == ':') return ":" + replace_tags(fmt.substr(1), g);
  return "\"" + replace_tags(fmt, g);
}

/// The tag text for a game: empty when no game is being played or the wording is empty.
inline std::string tag_text(std::string_view fmt, const Game& g) { return g.playing() && !fmt.empty() ? replace_tags(fmt, g) : std::string{}; }


// ---- gateway messages ---------------------------------------------------------------------------------------------
// Just enough JSON to read Discord's gateway frames.
struct Json {
  enum class Type { Null, Bool, Num, Str, Arr, Obj } type = Type::Null;
  double num = 0;
  bool b = false;
  std::string str;                 // UTF-8
  std::vector<Json> arr;
  std::vector<std::string> keys;   // objects: keys[i] belongs to arr[i]
  [[nodiscard]] const Json* get(std::string_view key) const {
    if (type != Type::Obj) return nullptr;
    for (std::size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == key) return &arr[i];
    return nullptr;
  }
  [[nodiscard]] std::string str_or(std::string_view key, std::string fallback = {}) const {
    const Json* j = get(key);
    return j && j->type == Type::Str ? j->str : fallback;
  }
};

namespace detail {
inline void put_utf8(std::string& o, std::uint32_t c) {
  if (c < 0x80) o += static_cast<char>(c);
  else if (c < 0x800) { o += static_cast<char>(0xC0 | (c >> 6)); o += static_cast<char>(0x80 | (c & 0x3F)); }
  else if (c < 0x10000) { o += static_cast<char>(0xE0 | (c >> 12)); o += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); o += static_cast<char>(0x80 | (c & 0x3F)); }
  else { o += static_cast<char>(0xF0 | (c >> 18)); o += static_cast<char>(0x80 | ((c >> 12) & 0x3F)); o += static_cast<char>(0x80 | ((c >> 6) & 0x3F)); o += static_cast<char>(0x80 | (c & 0x3F)); }
}
/// UTF-8 -> UTF-16; control characters (line breaks, tabs) become spaces so the text is safe inside a description.
inline std::wstring utf8_to_wide(const std::string& u) {
  std::wstring w;
  for (std::size_t i = 0; i < u.size();) {
    const unsigned char c = static_cast<unsigned char>(u[i]);
    std::uint32_t cp = c;
    std::size_t n = 1;
    if (c >= 0xF0) { cp = c & 0x07; n = 4; }
    else if (c >= 0xE0) { cp = c & 0x0F; n = 3; }
    else if (c >= 0xC0) { cp = c & 0x1F; n = 2; }
    for (std::size_t k = 1; k < n && i + k < u.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(u[i + k]) & 0x3F);
    i += n;
    if (cp < 0x20 || cp == 0x7F) cp = ' ';
    if (cp >= 0x10000) {
      cp -= 0x10000;
      w += static_cast<wchar_t>(0xD800 + (cp >> 10));
      w += static_cast<wchar_t>(0xDC00 + (cp & 0x3FF));
    } else {
      w += static_cast<wchar_t>(cp);
    }
  }
  return w;
}
struct JsonParser {
  std::string_view t;
  std::size_t i = 0;
  int depth = 0;
  void ws() { while (i < t.size() && (t[i] == ' ' || t[i] == '\t' || t[i] == '\r' || t[i] == '\n')) ++i; }
  bool hex4(std::uint32_t& v) {
    if (i + 4 > t.size()) return false;
    v = 0;
    for (int k = 0; k < 4; ++k) {
      const char c = t[i++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= static_cast<std::uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f') v |= static_cast<std::uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= static_cast<std::uint32_t>(c - 'A' + 10);
      else return false;
    }
    return true;
  }
  bool string(std::string& out) {
    if (i >= t.size() || t[i] != '"') return false;
    ++i;
    while (i < t.size()) {
      const char c = t[i++];
      if (c == '"') return true;
      if (c != '\\') { out += c; continue; }
      if (i >= t.size()) return false;
      const char e = t[i++];
      switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'u': {
          std::uint32_t v = 0;
          if (!hex4(v)) return false;
          if (v >= 0xD800 && v < 0xDC00 && i + 1 < t.size() && t[i] == '\\' && t[i + 1] == 'u') {
            i += 2;
            std::uint32_t lo = 0;
            if (!hex4(lo)) return false;
            v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
          }
          put_utf8(out, v);
          break;
        }
        default: out += e; break;  // " \ /
      }
    }
    return false;
  }
  bool value(Json& j) {
    if (++depth > 64) return false;
    struct Pop { int& d; ~Pop() { --d; } } pop{depth};
    ws();
    if (i >= t.size()) return false;
    const char c = t[i];
    if (c == '"') { j.type = Json::Type::Str; return string(j.str); }
    if (c == '{' || c == '[') {
      const bool obj = c == '{';
      j.type = obj ? Json::Type::Obj : Json::Type::Arr;
      ++i;
      ws();
      if (i < t.size() && t[i] == (obj ? '}' : ']')) { ++i; return true; }
      for (;;) {
        ws();
        if (obj) {
          std::string key;
          if (!string(key)) return false;
          ws();
          if (i >= t.size() || t[i] != ':') return false;
          ++i;
          j.keys.push_back(std::move(key));
        }
        j.arr.emplace_back();
        if (!value(j.arr.back())) return false;
        ws();
        if (i >= t.size()) return false;
        if (t[i] == ',') { ++i; continue; }
        if (t[i] == (obj ? '}' : ']')) { ++i; return true; }
        return false;
      }
    }
    if (t.compare(i, 4, "true") == 0) { j.type = Json::Type::Bool; j.b = true; i += 4; return true; }
    if (t.compare(i, 5, "false") == 0) { j.type = Json::Type::Bool; i += 5; return true; }
    if (t.compare(i, 4, "null") == 0) { i += 4; return true; }
    const std::size_t start = i;
    while (i < t.size() && (t[i] == '-' || t[i] == '+' || t[i] == '.' || t[i] == 'e' || t[i] == 'E' || (t[i] >= '0' && t[i] <= '9'))) ++i;
    if (i == start) return false;
    j.type = Json::Type::Num;
    j.num = std::strtod(std::string(t.substr(start, i - start)).c_str(), nullptr);
    return true;
  }
};
}  // namespace detail

inline std::optional<Json> parse_json(std::string_view text) {
  detail::JsonParser p{text};
  Json j;
  if (!p.value(j)) return std::nullopt;
  return j;
}

/// The first "Playing" activity (type 0) of a presence object, as the three helper fields; nothing when the user is offline or not playing.
inline Game game_from_presence(const Json& presence) {
  Game g;
  const std::string status = presence.str_or("status");
  if (status == "offline" || status == "invisible") return g;
  const Json* acts = presence.get("activities");
  if (!acts || acts->type != Json::Type::Arr) return g;
  for (const Json& a : acts->arr) {
    const Json* type = a.get("type");
    if (!type || type->type != Json::Type::Num || static_cast<int>(type->num) != 0) continue;
    g.name = detail::utf8_to_wide(a.str_or("name"));
    g.details = detail::utf8_to_wide(a.str_or("details"));
    g.state = detail::utf8_to_wide(a.str_or("state"));
    if (g.name.empty()) continue;
    return g;
  }
  return Game{};
}

/// A gateway event for `user_id`: the user's presence in PRESENCE_UPDATE, or among the presences of GUILD_CREATE.
/// Returns the game (empty = not playing) when the event says something about the user, nothing otherwise.
inline std::optional<Game> game_from_event(const Json& frame, std::string_view user_id) {
  const Json* t = frame.get("t");
  const Json* d = frame.get("d");
  if (!t || t->type != Json::Type::Str || !d) return std::nullopt;
  const auto is_user = [&](const Json& p) {
    const Json* u = p.get("user");
    return u && u->str_or("id") == user_id;
  };
  if (t->str == "PRESENCE_UPDATE") {
    if (!is_user(*d)) return std::nullopt;
    return game_from_presence(*d);
  }
  if (t->str == "GUILD_CREATE") {
    const Json* list = d->get("presences");
    if (!list || list->type != Json::Type::Arr) return std::nullopt;
    for (const Json& p : list->arr)
      if (is_user(p)) return game_from_presence(p);
  }
  return std::nullopt;
}

// ---- local detection (no bot): match running programs against Discord's public "detectable games" list ---------------
// The list (https://discord.com/api/applications/detectable) is an array of {"name": "...", "executables": [{"os": "win32",
// "name": "game.exe" or "dir/game.exe", "is_launcher": false}, ...]}. It is reduced to a small index and cached as text.
struct DetectEntry {
  std::string suffix;  // lower case, '/' separators: "eldenring.exe" or "game/bin/foo.exe"
  std::string name;    // the game's name (UTF-8)
};
struct DetectIndex {
  std::unordered_map<std::string, std::vector<DetectEntry>> by_base;  // last path component -> entries
  std::size_t count = 0;
  [[nodiscard]] bool empty() const { return count == 0; }
};

inline std::string norm_path(std::string_view p) {
  std::string o(p);
  for (char& c : o) {
    if (c == '\\') c = '/';
    else if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return o;
}
inline std::string base_name(std::string_view norm) {
  const auto at = norm.rfind('/');
  return std::string(at == std::string_view::npos ? norm : norm.substr(at + 1));
}

/// Program names too common to mean one particular game (browsers, launchers, runtimes, generic names); only matched with a folder in front.
inline bool generic_exe(std::string_view base) {
  static const char* const kNames[] = {
      "game.exe", "launcher.exe", "start.exe", "main.exe", "client.exe", "app.exe", "run.exe", "setup.exe", "install.exe", "installer.exe",
      "update.exe", "updater.exe", "bootstrap.exe", "player.exe", "server.exe", "editor.exe", "java.exe", "javaw.exe", "python.exe",
      "pythonw.exe", "node.exe", "steam.exe", "steamwebhelper.exe", "epicgameslauncher.exe", "battle.net.exe", "explorer.exe",
      "chrome.exe", "firefox.exe", "msedge.exe", "opera.exe", "brave.exe", "discord.exe", "notepad.exe", "cmd.exe", "powershell.exe",
      "code.exe", "devenv.exe", "obs64.exe", "obs32.exe", "spotify.exe", "winamp.exe", "furcadia.exe", "furnarchy.exe", "furnarchy4.exe", "curses.exe"};
  for (const char* n : kNames)
    if (base == n) return true;
  return false;
}

inline void add_detect_entry(DetectIndex& idx, std::string exe, std::string name) {
  if (!exe.empty() && exe[0] == '>') exe.erase(0, 1);  // ">" only means "this exact name"
  exe = norm_path(exe);
  if (exe.empty() || name.empty()) return;
  const std::string base = base_name(exe);
  if (base.empty() || (exe.find('/') == std::string::npos && generic_exe(base))) return;
  auto& list = idx.by_base[base];
  for (const auto& e : list)
    if (e.suffix == exe) return;
  list.push_back({exe, std::move(name)});
  ++idx.count;
}

inline DetectIndex index_from_json(const Json& list) {
  DetectIndex idx;
  if (list.type != Json::Type::Arr) return idx;
  for (const Json& app : list.arr) {
    const std::string name = app.str_or("name");
    const Json* exes = app.get("executables");
    if (name.empty() || !exes || exes->type != Json::Type::Arr) continue;
    for (const Json& e : exes->arr) {
      const Json* launcher = e.get("is_launcher");
      if (launcher && launcher->type == Json::Type::Bool && launcher->b) continue;
      const std::string os = e.str_or("os", "win32");
      if (os != "win32") continue;
      add_detect_entry(idx, e.str_or("name"), name);
    }
  }
  return idx;
}

inline std::string index_to_text(const DetectIndex& idx) {
  std::string o = "furn-detect-1\n";
  for (const auto& [base, list] : idx.by_base)
    for (const auto& e : list) o += e.suffix + "\t" + e.name + "\n";
  return o;
}
inline DetectIndex index_from_text(std::string_view text) {
  DetectIndex idx;
  if (text.compare(0, 14, "furn-detect-1\n") != 0) return idx;
  for (std::size_t at = 14; at < text.size();) {
    auto nl = text.find('\n', at);
    if (nl == std::string_view::npos) nl = text.size();
    const std::string_view line = text.substr(at, nl - at);
    at = nl + 1;
    const auto tab = line.find('\t');
    if (tab == std::string_view::npos) continue;
    add_detect_entry(idx, std::string(line.substr(0, tab)), std::string(line.substr(tab + 1)));
  }
  return idx;
}

struct Match {
  std::string name;  // the game's name (UTF-8)
  std::string key;   // the program's file name, lower case: what a renamed/ignored game is remembered by
};

/// The game a running program belongs to, by its full path; the most specific (longest) listed path wins.
inline std::optional<Match> match_process(const DetectIndex& idx, std::string_view path) {
  const std::string norm = norm_path(path);
  const std::string base = base_name(norm);
  const auto it = idx.by_base.find(base);
  if (it == idx.by_base.end()) return std::nullopt;
  const DetectEntry* best = nullptr;
  for (const auto& e : it->second) {
    if (e.suffix.find('/') != std::string::npos) {
      const bool ok = norm == e.suffix || (norm.size() > e.suffix.size() && norm.compare(norm.size() - e.suffix.size(), e.suffix.size(), e.suffix) == 0 &&
                                           norm[norm.size() - e.suffix.size() - 1] == '/');
      if (!ok) continue;
    }
    if (!best || e.suffix.size() > best->suffix.size()) best = &e;
  }
  if (!best) return std::nullopt;
  return Match{best->name, base};
}

/// Remembered renames: program file name (lower case) -> shown name; an empty name means "ignore this program".
struct NameMemory {
  std::unordered_map<std::string, std::string> names;
  [[nodiscard]] bool has(const std::string& key) const { return names.count(key) != 0; }
  [[nodiscard]] std::string text() const {
    std::string o;
    for (const auto& [k, v] : names) o += k + "\t" + v + "\n";
    return o;
  }
  static NameMemory parse(std::string_view text) {
    NameMemory m;
    for (std::size_t at = 0; at < text.size();) {
      auto nl = text.find('\n', at);
      if (nl == std::string_view::npos) nl = text.size();
      std::string_view line = text.substr(at, nl - at);
      at = nl + 1;
      if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
      const auto tab = line.find('\t');
      if (tab == std::string_view::npos || tab == 0) continue;
      m.names[norm_path(line.substr(0, tab))] = std::string(line.substr(tab + 1));
    }
    return m;
  }
};

}  // namespace amp::discord
