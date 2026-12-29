#pragma once
// Discord Rich Presence frames and activity text, and the two-way whisper relay rules (what a Discord message means as a Furcadia
// whisper). No I/O, so it is unit-tested natively.
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "furn/protocol.hpp"
#include "furn/text.hpp"

namespace amp::discord {

// ---- Rich Presence over the local Discord IPC pipe -----------------------------------------------------------------------
inline std::string rpc_frame(std::uint32_t op, const std::string& json) {
  std::string f;
  for (int i = 0; i < 4; ++i) f.push_back(static_cast<char>((op >> (8 * i)) & 0xFF));
  const auto n = static_cast<std::uint32_t>(json.size());
  for (int i = 0; i < 4; ++i) f.push_back(static_cast<char>((n >> (8 * i)) & 0xFF));
  return f + json;
}

struct RpcFrame {
  std::uint32_t op = 0;
  std::string json;
  std::size_t used = 0;
};
/// Takes one complete frame from the front of `buf`, if there is one.
inline std::optional<RpcFrame> parse_rpc_frame(std::string_view buf) {
  if (buf.size() < 8) return std::nullopt;
  const auto u32 = [&](std::size_t at) {
    std::uint32_t v = 0;
    for (int i = 3; i >= 0; --i) v = (v << 8) | static_cast<unsigned char>(buf[at + static_cast<std::size_t>(i)]);
    return v;
  };
  const std::uint32_t len = u32(4);
  if (len > (1u << 20)) return RpcFrame{0xFFFFFFFFu, {}, buf.size()};  // garbage: swallow it
  if (buf.size() < 8 + static_cast<std::size_t>(len)) return std::nullopt;
  return RpcFrame{u32(0), std::string(buf.substr(8, len)), 8 + static_cast<std::size_t>(len)};
}

inline std::string json_str(std::string_view s) {
  std::string o = "\"";
  for (const char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (ch == '"') o += "\\\"";
    else if (ch == '\\') o += "\\\\";
    else if (c == '\n') o += "\\n";
    else if (c == '\r') o += "\\r";
    else if (c == '\t') o += "\\t";
    else if (c < 0x20) { static const char* hex = "0123456789abcdef"; o += "\\u00"; o += hex[c >> 4]; o += hex[c & 15]; }
    else o.push_back(ch);
  }
  return o + "\"";
}

struct PresenceInfo {
  std::string dream, character, song, game, title;  ///< title = the Furcadia window's caption
};

/// Replaces %dream %character %song %game. Empty values leave nothing behind; stray separators next to them are trimmed.
inline std::string expand_presence(std::string fmt, const PresenceInfo& p) {
  const auto rep = [&](const char* key, const std::string& val) {
    const std::string k = key;
    for (std::size_t at = 0; (at = fmt.find(k, at)) != std::string::npos;) { fmt.replace(at, k.size(), val); at += val.size(); }
  };
  rep("%dream", p.dream);
  rep("%character", p.character);
  rep("%song", p.song);
  rep("%game", p.game);
  rep("%title", p.title);
  // Trim separators left dangling by an empty value: "In  - " -> "In".
  while (!fmt.empty() && (fmt.back() == ' ' || fmt.back() == '-' || fmt.back() == ',' || fmt.back() == ':' || fmt.back() == '|')) fmt.pop_back();
  std::size_t a = 0;
  while (a < fmt.size() && (fmt[a] == ' ' || fmt[a] == '-' || fmt[a] == ',' || fmt[a] == ':' || fmt[a] == '|')) ++a;
  return fmt.substr(a);
}

/// Discord wants 2..128 characters (bytes counted in UTF-16 units; we clip on a UTF-8 boundary at 120 bytes to stay safe).
inline std::string clip_activity(std::string s) {
  if (s.size() > 120) {
    s.resize(120);
    while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
    if (!s.empty() && static_cast<unsigned char>(s.back()) >= 0xC0) s.pop_back();
  }
  return s.size() < 2 ? std::string() : s;
}

struct Activity {
  std::string details, state, large_image, large_text;
  std::int64_t start = 0;  ///< unix seconds, 0 = none
};

inline std::string set_activity_json(const Activity& a, unsigned long pid, const std::string& nonce) {
  std::string act = "{";
  bool first = true;
  const auto field = [&](const char* k, const std::string& v) { act += std::string(first ? "" : ",") + "\"" + k + "\":" + v; first = false; };
  const std::string d = clip_activity(a.details), s = clip_activity(a.state);
  if (!d.empty()) field("details", json_str(d));
  if (!s.empty()) field("state", json_str(s));
  if (a.start > 0) field("timestamps", "{\"start\":" + std::to_string(a.start) + "}");
  if (!a.large_image.empty()) field("assets", "{\"large_image\":" + json_str(a.large_image) + (a.large_text.empty() ? "" : ",\"large_text\":" + json_str(clip_activity(a.large_text))) + "}");
  act += "}";
  return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid) + ",\"activity\":" + act + "},\"nonce\":" + json_str(nonce) + "}";
}
inline std::string clear_activity_json(unsigned long pid, const std::string& nonce) {
  return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid) + "},\"nonce\":" + json_str(nonce) + "}";
}
inline bool app_id_ok(const std::string& id) {
  if (id.size() < 15 || id.size() > 25) return false;
  return std::all_of(id.begin(), id.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// ---- whisper relay -----------------------------------------------------------------------------------------------------------
/// Keeps Discord markdown and mentions from doing anything surprising in a relayed line.
inline std::string escape_discord(std::string_view s) {
  std::string o;
  for (const char c : s) {
    if (std::string_view("\\*_~`|>").find(c) != std::string_view::npos) { o.push_back('\\'); o.push_back(c); }
    else if (c == '@') { o += "@\xE2\x80\x8B"; }  // a zero-width space defuses @everyone / @here
    else o.push_back(c);
  }
  return o;
}

inline std::string relay_text(const std::string& name, const std::string& text) {
  std::string t = text;
  if (t.size() > 1800) { t.resize(1800); t += "..."; }
  return "**" + escape_discord(name) + "** whispers: " + escape_discord(t);
}

struct WhisperRequest {
  bool ok = false;
  std::string target;  ///< the person's name as we know it ("" if unknown)
  std::string text;
  std::string error;   ///< what to tell the user in Discord when !ok
};

/// What a message the owner typed in the relay channel means.
///   - a Discord reply to a relayed whisper  -> whisper to that person
///   - "Name: text" where Name is someone who whispered recently -> whisper to them
///   - "/w Name: text" or "/w Name text-without-colon" -> whisper to anyone
///   - anything else -> whisper to the last person who whispered
/// `reply_to` = the sender behind the replied-to message ("" if not a reply to one of ours). `contacts` = recent whisperers, newest last.
inline WhisperRequest parse_discord_message(std::string_view content, const std::string& reply_to, const std::vector<std::string>& contacts) {
  WhisperRequest r;
  std::string c(furn::text::trim(content));
  if (c.empty()) { r.error = "Nothing to send."; return r; }
  if (!reply_to.empty()) { r.ok = true; r.target = reply_to; r.text = c; return r; }
  const auto colon = c.find(':');
  const auto known = [&](const std::string& n) -> std::string {
    const std::string s = furn::protocol::make_shortname(n);
    if (s.empty()) return {};
    for (auto it = contacts.rbegin(); it != contacts.rend(); ++it) if (furn::protocol::make_shortname(*it) == s) return *it;
    return {};
  };
  if (c.rfind("/w ", 0) == 0 || c.rfind("/whisper ", 0) == 0) {
    c = std::string(furn::text::trim(c.substr(c.find(' ') + 1)));
    if (colon != std::string::npos) {
      const auto cc = c.find(':');
      const std::string name(furn::text::trim(c.substr(0, cc)));
      const std::string text(furn::text::trim(c.substr(cc + 1)));
      if (name.empty() || text.empty()) { r.error = "Use: /w Name: message"; return r; }
      r.ok = true; r.target = name; r.text = text; return r;
    }
    // Without a colon the target might still be more than one word - a two-word Furcadia name is routine, not
    // the exception - so try matching progressively shorter prefixes of what follows "/w " against contacts we
    // already know, longest first, before falling back to "just the first word". Without this, "/w Roxy Cleo
    // hi there" sent the single word "Roxy" as the whisper target, which the server read as an ambiguous partial
    // match whenever more than one name present started with it ("More than one furre's name begins that way.").
    std::string target, text;
    for (std::size_t cut = c.rfind(' '); cut != std::string::npos && cut > 0; cut = c.rfind(' ', cut - 1)) {
      const std::string cand = known(c.substr(0, cut));
      if (!cand.empty()) {
        target = cand;
        text = std::string(furn::text::trim(c.substr(cut + 1)));
        break;
      }
    }
    if (target.empty()) {
      const auto sp = c.find(' ');
      if (sp == std::string::npos) { r.error = "Use: /w Name: message"; return r; }
      target = c.substr(0, sp);
      text = std::string(furn::text::trim(c.substr(sp + 1)));
    }
    if (text.empty()) { r.error = "Use: /w Name: message"; return r; }
    r.ok = true; r.target = target; r.text = text;
    return r;
  }
  if (colon != std::string::npos && colon > 0 && colon <= 32) {
    const std::string name(furn::text::trim(c.substr(0, colon)));
    const std::string who = known(name);
    const std::string text(furn::text::trim(c.substr(colon + 1)));
    if (!who.empty() && !text.empty()) { r.ok = true; r.target = who; r.text = text; return r; }
  }
  if (contacts.empty()) { r.error = "Nobody has whispered you yet. Start a message with /w Name: to whisper someone."; return r; }
  r.ok = true;
  r.target = contacts.back();
  r.text = c;
  return r;
}

/// Adds `name` as the newest recent contact (dedupes by short name, keeps 50).
inline void remember_contact(std::vector<std::string>& contacts, const std::string& name) {
  const std::string s = furn::protocol::make_shortname(name);
  contacts.erase(std::remove_if(contacts.begin(), contacts.end(), [&](const std::string& n) { return furn::protocol::make_shortname(n) == s; }), contacts.end());
  contacts.push_back(name);
  if (contacts.size() > 50) contacts.erase(contacts.begin());
}

}  // namespace amp::discord
