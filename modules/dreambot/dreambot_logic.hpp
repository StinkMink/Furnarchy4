#pragma once
// Dream Bot logic that needs no I/O: reading staff whispers, splitting "name reason", greeting templates, and
// picking names out of the game's "Current players" line.
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "furn/protocol.hpp"
#include "furn/text.hpp"

namespace dreambot {

inline std::string clean(std::string_view s) {
  std::string o;
  bool space = true;
  for (char c : s) {
    const bool ws = static_cast<unsigned char>(c) < 32 || c == 127 || c == ' ';
    if (ws) { if (!space) o.push_back(' '); space = true; }
    else { o.push_back(c); space = false; }
  }
  while (!o.empty() && o.back() == ' ') o.pop_back();
  return o;
}

/// A name the way the client writes it on the wire: "|" for spaces.
inline std::string wire_name(std::string_view name) {
  std::string o = clean(name);
  for (auto& c : o) if (c == ' ') c = '|';
  return o;
}

struct NameReason {
  std::string name, reason;
};
/// "Name reason", "Name: reason", "Name - reason", "\"Two Words\" reason" or "Two|Words reason".
inline std::string straight_quotes(std::string s) {
  for (const auto& [from, to] : {std::pair<const char*, const char*>{"&quot;", "\""}, {"\xE2\x80\x9C", "\""}, {"\xE2\x80\x9D", "\""}}) {
    const std::string f = from;
    for (std::size_t at = 0; (at = s.find(f, at)) != std::string::npos; ++at) s.replace(at, f.size(), to);
  }
  return s;
}
inline NameReason split_name_reason(std::string_view arg_in) {
  const std::string arg = clean(straight_quotes(std::string(arg_in)));
  // a quoted name ("Bad Wolf" or curly quotes) ends at the closing quote
  if (!arg.empty() && (arg[0] == '"' || arg[0] == '\'')) {
    const auto close = arg.find(arg[0], 1);
    if (close != std::string::npos && close > 1) {
      std::string rest = clean(std::string_view(arg).substr(close + 1));
      if (!rest.empty() && rest[0] == ':') rest = clean(std::string_view(rest).substr(1));
      if (rest.rfind("- ", 0) == 0) rest = clean(std::string_view(rest).substr(2));
      return {clean(std::string_view(arg).substr(1, close - 1)), rest};
    }
  }
  if (const auto c = arg.find(':'); c != std::string::npos && c > 0) return {clean(arg.substr(0, c)), clean(arg.substr(c + 1))};
  if (const auto d = arg.find(" - "); d != std::string::npos && d > 0) return {clean(arg.substr(0, d)), clean(arg.substr(d + 3))};
  const auto sp = arg.find(' ');
  std::string name = sp == std::string::npos ? arg : arg.substr(0, sp);
  for (auto& ch : name) if (ch == '|') ch = ' ';
  return {clean(name), sp == std::string::npos ? std::string() : clean(arg.substr(sp + 1))};
}

struct StaffCommand {
  std::string verb;  ///< "ban", "unban" or "banlist"
  std::string arg;
};
/// A whisper that starts with Ban / Unban / Banlist.
inline std::optional<StaffCommand> parse_staff_command(std::string_view message) {
  const std::string m = clean(straight_quotes(std::string(message)));
  for (const char* v : {"banlist", "unban", "ban"}) {
    const std::string_view vv = v;
    if (m.size() < vv.size() || !furn::text::iequals(std::string_view(m).substr(0, vv.size()), vv)) continue;
    if (m.size() > vv.size() && std::isalnum(static_cast<unsigned char>(m[vv.size()]))) continue;  // "banana" is not "ban"
    std::string verb = v;
    return StaffCommand{verb, clean(std::string_view(m).substr(vv.size()))};
  }
  return std::nullopt;
}

/// Fills {name}, {dream} and {me} into a greeting.
inline std::string expand_greeting(std::string tpl, const std::string& name, const std::string& dream, const std::string& me) {
  const auto repl = [&](const std::string& tag, const std::string& val) {
    for (std::size_t at = 0; (at = tpl.find(tag, at)) != std::string::npos; at += val.size()) tpl.replace(at, tag.size(), val);
  };
  repl("{name}", name);
  repl("{dream}", dream.empty() ? "the dream" : dream);
  repl("{me}", me);
  if (tpl.size() > 200) tpl.resize(200);
  return tpl;
}

/// Names tagged <name shortname='x'>Display</name> in a line.
inline std::vector<std::string> tagged_names(std::string_view line) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while ((at = line.find("<name ", at)) != std::string_view::npos) {
    const auto gt = line.find('>', at);
    const auto end = line.find("</name>", at);
    if (gt == std::string_view::npos || end == std::string_view::npos || end < gt) break;
    out.emplace_back(line.substr(gt + 1, end - gt - 1));
    at = end + 7;
  }
  return out;
}

/// The answer to the game's `who`: "Current players: <name>A</name>, <name>B</name>." -> names, else nullopt.
inline std::optional<std::vector<std::string>> parse_current_players(std::string_view line) {
  if (line.find("Current players") == std::string_view::npos) return std::nullopt;
  return tagged_names(line);
}

/// A "wants to join you" notice: a system line that asks to join and names one player. Lines that say somebody HAS joined (or
/// was summoned, accepted, declined) are not requests, so nobody is summoned twice.
inline std::optional<std::string> parse_join_request(std::string_view plain_line, std::string_view raw_line) {
  std::string low(plain_line);
  for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  const auto has = [&](const char* w) { return low.find(w) != std::string::npos; };
  if (!has("join")) return std::nullopt;
  if (has("joined") || has("joins you") || has("summoned") || has("accepted") || has("declined") || has("you summon") || has("has been")) return std::nullopt;
  if (!(has("wants") || has("asks") || has("request") || has("would like") || has("asked"))) return std::nullopt;
  const auto names = tagged_names(raw_line);
  if (names.size() != 1) return std::nullopt;
  return names[0];
}

}  // namespace dreambot
