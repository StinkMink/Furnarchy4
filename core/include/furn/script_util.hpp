#pragma once
// Pure helpers for the GameMonkey scripting module (no gm, no Windows) so they can be unit tested.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "furn/protocol.hpp"
#include "furn/text.hpp"
#include "furn/wire.hpp"

namespace scripts {

using ScanItem = std::variant<int, std::string>;

/// netScan: a scanf-like matcher for Furcadia protocol lines. See the Furnarchy 2 script API:
/// %c %Nc %*c characters, %s byte-string, %k %K colour codes, %n %Nn base-95, %N %NN base-220, %% literal.
[[nodiscard]] inline std::optional<std::vector<ScanItem>> net_scan(std::string_view pat, std::string_view s) {
  std::vector<ScanItem> out;
  std::size_t p = 0, i = 0;
  while (p < pat.size()) {
    if (pat[p] != '%') {
      if (i >= s.size() || s[i] != pat[p]) return std::nullopt;
      ++i; ++p;
      continue;
    }
    ++p;
    if (p >= pat.size()) return std::nullopt;
    if (pat[p] == '%') {
      if (i >= s.size() || s[i] != '%') return std::nullopt;
      ++i; ++p;
      continue;
    }
    int width = 1;
    bool star = false;
    if (pat[p] == '*') { star = true; ++p; }
    else if (pat[p] >= '0' && pat[p] <= '9') {
      width = 0;
      while (p < pat.size() && pat[p] >= '0' && pat[p] <= '9') width = width * 10 + (pat[p++] - '0');
    }
    if (p >= pat.size()) return std::nullopt;
    const char t = pat[p++];
    switch (t) {
      case 'c': {
        const std::size_t n = star ? s.size() - i : static_cast<std::size_t>(width);
        if (i + n > s.size()) return std::nullopt;
        out.emplace_back(std::string(s.substr(i, n)));
        i += n;
        break;
      }
      case 's': {
        if (i >= s.size()) return std::nullopt;
        const int len = static_cast<unsigned char>(s[i]) - 35;
        if (len < 0 || i + 1 + static_cast<std::size_t>(len) > s.size()) return std::nullopt;
        out.emplace_back(std::string(s.substr(i + 1, static_cast<std::size_t>(len))));
        i += 1 + static_cast<std::size_t>(len);
        break;
      }
      case 'k': {
        if (i + 10 > s.size()) return std::nullopt;
        out.emplace_back(std::string(s.substr(i, 10)));
        i += 10;
        break;
      }
      case 'K': {  // new-style: 't' + 10, 'w' + 12; anything else is an old 10-byte code
        std::size_t n = 10;
        if (i < s.size() && s[i] == 't') n = 11;
        else if (i < s.size() && s[i] == 'w') n = 13;
        if (i + n > s.size()) return std::nullopt;
        out.emplace_back(std::string(s.substr(i, n)));
        i += n;
        break;
      }
      case 'n': case 'N': {
        if (i + static_cast<std::size_t>(width) > s.size()) return std::nullopt;
        const auto digits = s.substr(i, static_cast<std::size_t>(width));
        out.emplace_back(static_cast<int>(t == 'n' ? furn::protocol::decode_b95(digits) : furn::protocol::decode_b220(digits)));
        i += static_cast<std::size_t>(width);
        break;
      }
      default: return std::nullopt;
    }
  }
  return out;
}

struct Chat {
  int type = -1;  ///< CHAT_* constants of the "parsechat" import
  std::string from, from_short, message;
};
inline constexpr int kWhisper = 0, kShout = 1, kSpeech = 2, kEmote = 3, kEmit = 5;

namespace detail {
inline std::optional<Chat> name_then(std::string_view line, std::size_t at, int type, std::string_view sep) {
  constexpr std::string_view open = "<name shortname='";
  if (line.substr(at, open.size()) != open) return std::nullopt;
  at += open.size();
  const auto q = line.find('\'', at);
  if (q == std::string_view::npos) return std::nullopt;
  Chat c;
  c.type = type;
  c.from_short = std::string(line.substr(at, q - at));
  const auto gt = line.find('>', q);
  const auto close = gt == std::string_view::npos ? gt : line.find("</name>", gt);
  if (close == std::string_view::npos) return std::nullopt;
  c.from = std::string(line.substr(gt + 1, close - gt - 1));
  auto rest = line.substr(close + 7);
  if (!rest.starts_with(sep)) return std::nullopt;
  rest.remove_prefix(sep.size());
  if (rest.ends_with("</font>")) rest.remove_suffix(7);
  c.message = std::string(rest);
  return c;
}
}  // namespace detail

/// Speech, shouts, emotes, whispers and emits. Other chat kinds are not recognised (returns nullopt).
[[nodiscard]] inline std::optional<Chat> parse_chat(std::string_view line) {
  if (line.empty() || line[0] != '(') return std::nullopt;
  if (auto w = furn::wire::parse_inbound_whisper(line)) {
    Chat c;
    c.type = kWhisper; c.from = w->from_name; c.from_short = w->from_short; c.message = w->message;
    return c;
  }
  if (line.starts_with("(<font color='shout'>")) return detail::name_then(line, 21, kShout, " shouts: ");
  if (line.starts_with("(<font color='emote'>")) return detail::name_then(line, 21, kEmote, " ");
  if (line.starts_with("(<font color='emit'>")) {
    Chat c;
    c.type = kEmit;
    c.message = std::string(line.substr(20));
    if (line.ends_with("</font>")) c.message.resize(c.message.size() - 7);
    return c;
  }
  return detail::name_then(line, 1, kSpeech, ": ");
}

/// Makes a regular expression case-insensitive without std::regex::icase (which crashes with libc++ here):
/// every ASCII letter outside an escape becomes a [xX] class (or "xX" inside an existing class).
[[nodiscard]] inline std::string fold_case(std::string_view pat) {
  std::string out;
  bool in_class = false;
  for (std::size_t i = 0; i < pat.size(); ++i) {
    const char c = pat[i];
    if (c == '\\' && i + 1 < pat.size()) { out += c; out += pat[++i]; continue; }
    if (in_class) {
      if (c == ']') in_class = false;
      const bool lo = c >= 'a' && c <= 'z', up = c >= 'A' && c <= 'Z';
      if ((lo || up) && i + 2 < pat.size() && pat[i + 1] == '-' && pat[i + 2] != ']') {  // a range: add both cases
        const char e = pat[i + 2];
        out += c; out += '-'; out += e;
        const char c2 = lo ? static_cast<char>(c - 32) : static_cast<char>(c + 32);
        const char e2 = (e >= 'a' && e <= 'z') ? static_cast<char>(e - 32) : (e >= 'A' && e <= 'Z') ? static_cast<char>(e + 32) : e;
        out += c2; out += '-'; out += e2;
        i += 2;
        continue;
      }
      out += c;
      if (lo) out += static_cast<char>(c - 32); else if (up) out += static_cast<char>(c + 32);
      continue;
    }
    if (c == '[') {
      in_class = true;
      out += c;
      if (i + 1 < pat.size() && pat[i + 1] == '^') out += pat[++i];
      if (i + 1 < pat.size() && pat[i + 1] == ']') out += pat[++i];
      continue;
    }
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
      const char lo = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
      out += '['; out += lo; out += static_cast<char>(lo - 32); out += ']';
    } else {
      out += c;
    }
  }
  return out;
}

/// strTokArgs: split on whitespace, honouring '..', "..", `..` quotes and backslash escapes.
[[nodiscard]] inline std::vector<std::string> tok_args(std::string_view s) {
  std::vector<std::string> out;
  std::string cur;
  bool have = false;
  char quote = 0;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '\\' && i + 1 < s.size()) { cur += s[++i]; have = true; continue; }
    if (quote) { if (c == quote) quote = 0; else cur += c; continue; }
    if (c == '"' || c == '\'' || c == '`') { quote = c; have = true; continue; }
    if (c == ' ' || c == '\t') { if (have) { out.push_back(cur); cur.clear(); have = false; } continue; }
    cur += c; have = true;
  }
  if (have) out.push_back(cur);
  return out;
}

/// asciiToLatin: &amp; &lt; &gt; &quot; &apos; &nbsp; and numeric &#NN; entities (< 256).
[[nodiscard]] inline std::string ascii_to_latin(std::string_view s) {
  std::string out;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '&') {
      const auto semi = s.find(';', i);
      if (semi != std::string_view::npos && semi - i <= 8) {
        const auto name = s.substr(i + 1, semi - i - 1);
        char rep = 0;
        if (name == "amp") rep = '&'; else if (name == "lt") rep = '<'; else if (name == "gt") rep = '>';
        else if (name == "quot") rep = '"'; else if (name == "apos") rep = '\''; else if (name == "nbsp") rep = ' ';
        else if (name.size() > 1 && name[0] == '#') {
          int v = 0;
          bool ok = true;
          for (std::size_t k = 1; k < name.size(); ++k) { if (name[k] < '0' || name[k] > '9') { ok = false; break; } v = v * 10 + (name[k] - '0'); }
          if (ok && v > 0 && v < 256) rep = static_cast<char>(v);
        }
        if (rep) { out += rep; i = semi; continue; }
      }
    }
    out += s[i];
  }
  return out;
}

/// Species number stored in a colour code ('t' codes: one digit holding number-1; 'w' codes: low and high digits).
/// Returns 0 if `code` isn't a colour code.
[[nodiscard]] inline int colour_species(std::string_view c) {
  if (c.size() >= 14 && c[0] == 't') return static_cast<unsigned char>(c[12]) - 35 + 1;
  if (c.size() >= 16 && c[0] == 'w') return (static_cast<unsigned char>(c[14]) - 35) + 220 * (static_cast<unsigned char>(c[15]) - 35);
  return 0;
}
/// The colour code with the species replaced (colours and gender kept). Anything that isn't a valid code, or a species a
/// 't' code can't hold (it has one digit), comes back unchanged.
[[nodiscard]] inline std::string colour_set_species(std::string_view c, int species) {
  std::string s(c);
  if (species < 1) return s;
  if (c.size() >= 14 && c[0] == 't' && species <= 220) {
    s[12] = static_cast<char>(35 + species - 1);
    s[13] = static_cast<char>(35);
  } else if (c.size() >= 16 && c[0] == 'w' && species < 220 * 220) {
    s[14] = static_cast<char>(35 + species % 220);
    s[15] = static_cast<char>(35 + species / 220);
  }
  return s;
}

}  // namespace scripts
