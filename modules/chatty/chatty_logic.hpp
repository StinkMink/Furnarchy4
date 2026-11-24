#pragma once
// Chatty: the parts that need no window - text wrapping for the "Format text" boxes and the player colour list.
#include <algorithm>
#include <sstream>
#include <string>
#include <vector>

#include "notify_logic.hpp"

namespace chatty {

/// What the Format boxes put in the chat input box. An empty input becomes the word "text" so the markers are
/// never left bare.
inline std::string wrap(char kind, const std::string& in) {
  const std::string t = in.empty() ? "text" : in;
  switch (kind) {
    case 'b': return "**" + t + "**";
    case 'i': return "*" + t + "*";
    case 'u': return "_" + t + "_";
    default: return t;
  }
}
inline std::string link(const std::string& words, const std::string& address) {
  std::string a = address.empty() ? "http://" : address;
  if (a.find("://") == std::string::npos) a = "http://" + a;
  return "[" + (words.empty() ? std::string("link") : words) + "](" + a + ")";
}

/// Case-insensitive name used to compare player names ('|' and spaces are the same, as in the game).
inline std::string norm_name(const std::string& n) {
  std::string o;
  for (char c : n) {
    if (c == '|') c = ' ';
    o += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
  }
  while (!o.empty() && o.back() == ' ') o.pop_back();
  std::size_t b = 0;
  while (b < o.size() && o[b] == ' ') ++b;
  return o.substr(b);
}

struct PlayerColor {
  std::string name, color;
};

inline std::string serialize_players(const std::vector<PlayerColor>& v) {
  std::ostringstream o;
  for (const auto& p : v) o << p.name << '\t' << p.color << '\n';
  return o.str();
}
inline std::vector<PlayerColor> parse_players(const std::string& text) {
  std::vector<PlayerColor> v;
  std::istringstream in(text);
  for (std::string l; std::getline(in, l);) {
    while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
    const auto t = l.find('\t');
    if (t == std::string::npos || t == 0) continue;
    v.push_back({l.substr(0, t), l.substr(t + 1)});
  }
  return v;
}
/// Adds or replaces (by name) a player's colour.
inline void set_player(std::vector<PlayerColor>& v, const std::string& name, const std::string& color) {
  const auto key = norm_name(name);
  for (auto& p : v)
    if (norm_name(p.name) == key) { p.name = name; p.color = color; return; }
  v.push_back({name, color});
}
inline bool remove_player(std::vector<PlayerColor>& v, const std::string& name) {
  const auto key = norm_name(name);
  const auto n = v.size();
  v.erase(std::remove_if(v.begin(), v.end(), [&](const PlayerColor& p) { return norm_name(p.name) == key; }), v.end());
  return v.size() < n;
}
inline const PlayerColor* find_player(const std::vector<PlayerColor>& v, const std::string& name) {
  const auto key = norm_name(name);
  for (const auto& p : v)
    if (norm_name(p.name) == key) return &p;
  return nullptr;
}

/// Every colour or style name the dropdowns offer. Players can also use #rrggbb.
inline const std::vector<std::string>& colour_names() {
  static const std::vector<std::string> v = {"red",   "green",  "blue",    "orange",  "yellow", "purple", "pink",
                                              "cyan",  "gray",   "white",   "black",   "error",  "success", "warning",
                                              "whisper", "shout", "query",  "emit",    "roll",   "emote"};
  return v;
}
inline const std::vector<std::string>& style_names() {
  static const std::vector<std::string> v = {"bold", "italic", "underline"};
  return v;
}

/// Colours the whole message of `line` for a coloured player; empty if the sender is not in the list or the
/// line is not chat.
inline std::string colorize_player(const std::string& line, const std::vector<PlayerColor>& players) {
  const auto chat = notifier::parse_inbound(line);
  if (!chat) return {};
  const auto* p = find_player(players, chat->sender);
  if (!p) return {};
  return notifier::colorize(line, *chat, {notifier::Entry{"*", p->color, "", ""}});
}

}  // namespace chatty
