#pragma once
// Outfits: a named description + colour code you can put on with one command.
// Port of outfits.js 1.0.0.
#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace outfits {

struct Outfit {
  std::string name;    ///< trigger word
  std::string text;    ///< description (single line)
  std::string colors;  ///< raw colour code + gsd, as the client holds it (]} payload); may be empty
};

inline std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

inline std::string to_hex(const std::string& raw) {
  static const char* d = "0123456789abcdef";
  std::string o;
  for (const char ch : raw) { const auto c = static_cast<unsigned char>(ch); o += d[c >> 4]; o += d[c & 15]; }
  return o;
}
inline std::string from_hex(const std::string& h) {
  std::string o;
  const auto v = [](char c) { return c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0'; };
  for (std::size_t i = 0; i + 1 < h.size(); i += 2) o += static_cast<char>(v(h[i]) * 16 + v(h[i + 1]));
  return o;
}

/// One line per outfit: name <TAB> hex(colors) <TAB> description.
inline std::string serialize(const std::vector<Outfit>& list) {
  std::string out;
  for (const auto& o : list) out += o.name + '\t' + to_hex(o.colors) + '\t' + o.text + '\n';
  return out;
}
inline std::vector<Outfit> parse(const std::string& text) {
  std::vector<Outfit> list;
  std::size_t pos = 0;
  while (pos < text.size()) {
    auto nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    std::string line = text.substr(pos, nl - pos);
    pos = nl + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto t1 = line.find('\t');
    if (t1 == std::string::npos || t1 == 0) continue;
    const auto t2 = line.find('\t', t1 + 1);
    if (t2 == std::string::npos) continue;
    list.push_back({line.substr(0, t1), line.substr(t2 + 1), from_hex(line.substr(t1 + 1, t2 - t1 - 1))});
  }
  return list;
}

inline Outfit* find(std::vector<Outfit>& list, const std::string& name) {
  const auto k = lower(name);
  for (auto& o : list)
    if (lower(o.name) == k) return &o;
  return nullptr;
}

/// Collapses CR/LF/tabs into single spaces and trims; descriptions are one line on the wire.
inline std::string one_line(const std::string& s) {
  std::string o;
  bool space = false;
  for (const char c : s) {
    if (c == '\r' || c == '\n' || c == '\t' || c == ' ') { space = !o.empty(); continue; }
    if (space) o += ' ';
    space = false;
    o += c;
  }
  return o;
}

/// A trigger word is a single token without whitespace.
inline bool valid_trigger(const std::string& s) {
  return !s.empty() && s.size() <= 40 && std::none_of(s.begin(), s.end(), [](unsigned char c) { return std::isspace(c) || c < 32; });
}

/// The lines to send, in order, to put an outfit on.
inline std::vector<std::string> wear_steps(const Outfit& o) {
  std::vector<std::string> steps;
  if (!o.text.empty()) steps.push_back("desc " + o.text);
  if (!o.colors.empty()) steps.push_back("chcol " + o.colors);
  return steps;
}

// ---- long descriptions (a per-character text file that replaces the short description the client sends at login) ----
// The server keeps about 318 words (2,051 characters). We stop at 300 words / 2000 characters, close to that ceiling so
// descriptions can run long; that leaves only about 18 words (51 characters) for description tags appended afterward
// (Amp's now-playing line, away notices, scripts) before the server itself would cut them off.
constexpr std::size_t kMaxWords = 300;
constexpr std::size_t kMaxChars = 2000;

namespace detail {
// Windows-1252 0x80..0x9F as Unicode (0 = unused).
constexpr unsigned kCp1252[32] = {0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
                                  0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};
inline bool valid_utf8(const std::string& s) {
  for (std::size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n < 0) return false;
    for (int k = 1; k <= n; ++k)
      if (i + static_cast<std::size_t>(k) >= s.size() || (static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]) & 0xC0) != 0x80) return false;
    i += static_cast<std::size_t>(n) + 1;
  }
  return true;
}
inline std::vector<unsigned> codepoints(const std::string& s) {
  std::vector<unsigned> cps;
  if (valid_utf8(s)) {
    for (std::size_t i = 0; i < s.size();) {
      const unsigned char c = static_cast<unsigned char>(s[i]);
      const int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : 3;
      unsigned cp = n == 0 ? c : (c & (0x3Fu >> n));
      for (int k = 1; k <= n; ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]) & 0x3Fu);
      cps.push_back(cp);
      i += static_cast<std::size_t>(n) + 1;
    }
  } else {  // a text file saved as "ANSI"
    for (const unsigned char c : s) cps.push_back(c >= 0x80 && c <= 0x9F && kCp1252[c - 0x80] ? kCp1252[c - 0x80] : c);
  }
  return cps;
}
}  // namespace detail

/// Typographic characters the game turns into "@" (long dashes, curly quotes, ...) become plain ones; other characters in the
/// Latin-1 range are kept, anything else becomes "?". Invisible characters are dropped.
inline std::string wire_safe(const std::string& text) {
  std::string out;
  for (const unsigned cp : detail::codepoints(text)) {
    switch (cp) {
      case 0x2014: case 0x2015: case 0x2E3A: out += "--"; break;
      case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212: case 0x00AD: out += '-'; break;
      case 0x2018: case 0x2019: case 0x201A: case 0x201B: case 0x2032: case 0x02BC: out += '\''; break;
      case 0x201C: case 0x201D: case 0x201E: case 0x201F: case 0x2033: case 0x00AB: case 0x00BB: out += '"'; break;
      case 0x2026: out += "..."; break;
      case 0x2022: case 0x00B7: out += '*'; break;
      case 0x2122: out += "(tm)"; break;
      case 0x00A0: case 0x2002: case 0x2003: case 0x2009: case 0x200A: case 0x202F: case 0x3000: out += ' '; break;
      case 0x200B: case 0x200C: case 0x200D: case 0x2060: case 0xFEFF: break;
      default:
        if (cp == '\t') out += ' ';
        else if (cp < 0x20) out += (cp == '\r' || cp == '\n') ? static_cast<char>(cp) : ' ';
        else if (cp < 0x7F || (cp >= 0xA0 && cp <= 0xFF)) out += static_cast<char>(cp);
        else if (cp == 0x7F) {}
        else out += '?';
    }
  }
  return out;
}

/// The text of the file as one description: lines joined with a single space, blank lines and edge spaces dropped.
inline std::string normalize_long(const std::string& file) {
  const std::string safe = wire_safe(file);
  std::string out, line;
  auto flush = [&] {
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
    std::size_t b = 0;
    while (b < line.size() && std::isspace(static_cast<unsigned char>(line[b]))) ++b;
    if (b < line.size()) { if (!out.empty()) out += ' '; out.append(line, b, std::string::npos); }
    line.clear();
  };
  for (const char c : safe) {
    if (c == '\r' || c == '\n') flush();
    else line += c;
  }
  flush();
  return out;
}

/// Cuts `text` to the limits (whole words only). `why` says which limit applied ("" if none did).
inline std::string limit_long(const std::string& text, std::string* why = nullptr) {
  if (why) why->clear();
  std::size_t words = 0, i = 0, end = 0;
  const std::size_t n = text.size();
  while (i < n) {
    while (i < n && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    if (i >= n) break;
    std::size_t j = i;
    while (j < n && !std::isspace(static_cast<unsigned char>(text[j]))) ++j;
    if (words + 1 > kMaxWords) { if (why) *why = "words"; return text.substr(0, end); }
    if (j > kMaxChars) { if (why) *why = "characters"; return text.substr(0, end); }
    ++words;
    end = j;
    i = j;
  }
  return text;
}

/// File name for a character's long description: letters and digits, everything else becomes "_".
inline std::string long_file_name(const std::string& character) {
  std::string n;
  for (const unsigned char c : character) n += std::isalnum(c) ? static_cast<char>(std::tolower(c)) : '_';
  return (n.empty() ? "unknown" : n) + ".txt";
}

}  // namespace outfits
