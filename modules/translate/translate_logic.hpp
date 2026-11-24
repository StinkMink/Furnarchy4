#pragma once
// Translator: request building and response parsing for DeepL and Google Cloud Translation, and the text conversions
// between Furcadia's wire text and UTF-8. No I/O; unit-tested natively.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "furn/text.hpp"

namespace translate {

enum class Service { DeepL, Google };

inline std::string json_escape(std::string_view s) {
  std::string o;
  for (const char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) { static const char* hex = "0123456789abcdef"; o += "\\u00"; o += hex[c >> 4]; o += hex[c & 15]; }
        else o.push_back(ch);
    }
  }
  return o;
}

inline void append_utf8(std::string& o, std::uint32_t cp) {
  if (cp < 0x80) o.push_back(static_cast<char>(cp));
  else if (cp < 0x800) { o.push_back(static_cast<char>(0xC0 | (cp >> 6))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
  else if (cp < 0x10000) { o.push_back(static_cast<char>(0xE0 | (cp >> 12))); o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
  else { o.push_back(static_cast<char>(0xF0 | (cp >> 18))); o.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); o.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); o.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
}

/// The string value of the first `"key":"..."` in a JSON text (unescaped, UTF-8). Good enough for the two flat replies we read.
inline std::optional<std::string> json_string(std::string_view json, std::string_view key) {
  const std::string needle = "\"" + std::string(key) + "\"";
  std::size_t at = 0;
  while ((at = json.find(needle, at)) != std::string_view::npos) {
    std::size_t i = at + needle.size();
    while (i < json.size() && (json[i] == ' ' || json[i] == ':')) ++i;
    if (i >= json.size() || json[i] != '"') { at = i; continue; }
    ++i;
    std::string out;
    while (i < json.size() && json[i] != '"') {
      if (json[i] != '\\') { out.push_back(json[i++]); continue; }
      if (++i >= json.size()) break;
      const char e = json[i++];
      switch (e) {
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'b': case 'f': break;
        case 'u': {
          const auto hex4 = [&](std::size_t p) -> int {
            if (p + 4 > json.size()) return -1;
            int v = 0;
            for (std::size_t k = 0; k < 4; ++k) {
              const char c = json[p + k];
              v = v * 16 + (c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0);
            }
            return v;
          };
          int cp = hex4(i);
          if (cp < 0) return std::nullopt;
          i += 4;
          if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= json.size() && json[i] == '\\' && json[i + 1] == 'u') {
            const int lo = hex4(i + 2);
            if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
          }
          append_utf8(out, static_cast<std::uint32_t>(cp));
          break;
        }
        default: out.push_back(e);
      }
    }
    return out;
  }
  return std::nullopt;
}

/// Languages offered in the settings window: code, name. (DeepL and Google both support these.)
struct Lang { const char* code; const char* name; };
inline constexpr Lang kLangs[] = {{"en", "English"}, {"de", "German"}, {"fr", "French"}, {"es", "Spanish"}, {"it", "Italian"}, {"pt", "Portuguese"},
                                  {"nl", "Dutch"}, {"pl", "Polish"}, {"ru", "Russian"}, {"ja", "Japanese"}, {"zh", "Chinese"}, {"ko", "Korean"},
                                  {"sv", "Swedish"}, {"da", "Danish"}, {"fi", "Finnish"}, {"nb", "Norwegian"}, {"tr", "Turkish"}, {"uk", "Ukrainian"},
                                  {"cs", "Czech"}, {"el", "Greek"}, {"hu", "Hungarian"}, {"id", "Indonesian"}};

/// "EN", "en-us", "english" -> "en" (base code of one of kLangs), or "" if unknown.
inline std::string normalize_lang(std::string_view in) {
  std::string s = furn::text::to_lower(in);
  for (const auto& l : kLangs)
    if (s == l.code || furn::text::to_lower(l.name) == s) return l.code;
  const auto dash = s.find_first_of("-_");
  if (dash != std::string::npos) return normalize_lang(s.substr(0, dash));
  return {};
}

inline std::string lang_label(std::string_view code) {
  for (const auto& l : kLangs) if (code == l.code) return l.name;
  return std::string(code);
}

/// DeepL wants upper-case codes, and a variant for English/Portuguese targets.
inline std::string deepl_target(std::string_view code) {
  if (code == "en") return "EN-US";
  if (code == "pt") return "PT-BR";
  if (code == "nb") return "NB";
  if (code == "zh") return "ZH";
  std::string u(code);
  for (auto& c : u) c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c);
  return u;
}

struct Request {
  std::string host, path, headers, body;
};

inline Request build_request(Service s, const std::string& key, bool deepl_free, const std::string& text_utf8, const std::string& target) {
  Request r;
  if (s == Service::DeepL) {
    r.host = deepl_free ? "api-free.deepl.com" : "api.deepl.com";
    r.path = "/v2/translate";
    r.headers = "Content-Type: application/json\r\nAuthorization: DeepL-Auth-Key " + key;
    r.body = "{\"text\":[\"" + json_escape(text_utf8) + "\"],\"target_lang\":\"" + deepl_target(target) + "\"}";
  } else {
    r.host = "translation.googleapis.com";
    r.path = "/language/translate/v2";  // the key goes in a header, not the address, so it cannot end up in logs or proxies' records
    r.headers = "Content-Type: application/json\r\nX-Goog-Api-Key: " + key;
    r.body = "{\"q\":\"" + json_escape(text_utf8) + "\",\"target\":\"" + target + "\",\"format\":\"text\"}";
  }
  return r;
}

struct Result {
  bool ok = false;
  std::string text;      ///< UTF-8
  std::string detected;  ///< base language code, lower case ("" if unknown)
  std::string error;
};

inline std::string base_code(std::string s) {
  s = furn::text::to_lower(s);
  const auto d = s.find_first_of("-_");
  return d == std::string::npos ? s : s.substr(0, d);
}

inline Result parse_response(Service s, int status, const std::string& body) {
  Result r;
  if (status == 0) { r.error = "could not reach the translation service"; return r; }
  if (status != 200) {
    r.error = "the service answered " + std::to_string(status) +
              (status == 403 || status == 401 ? " (check the API key" + std::string(s == Service::DeepL ? " and the Free/Pro setting)" : ")")
               : status == 456 ? " (DeepL quota used up)" : status == 429 ? " (too many requests)" : "");
    return r;
  }
  const auto t = json_string(body, s == Service::DeepL ? "text" : "translatedText");
  if (!t) { r.error = "unreadable reply"; return r; }
  r.ok = true;
  r.text = *t;
  if (const auto d = json_string(body, s == Service::DeepL ? "detected_source_language" : "detectedSourceLanguage")) r.detected = base_code(*d);
  return r;
}

/// UTF-8 -> text safe to show in the chat box: markup escaped, everything above ASCII as numeric entities.
inline std::string to_chat_markup(std::string_view utf8) {
  std::string o;
  for (std::size_t i = 0; i < utf8.size();) {
    const unsigned char c = static_cast<unsigned char>(utf8[i]);
    std::uint32_t cp = c;
    std::size_t n = 1;
    if (c >= 0xF0 && i + 3 < utf8.size() + 0) { cp = (c & 7u) << 18; n = 4; }
    else if (c >= 0xE0) { cp = (c & 15u) << 12; n = 3; }
    else if (c >= 0xC0) { cp = (c & 31u) << 6; n = 2; }
    if (n > 1) {
      if (i + n > utf8.size()) break;
      for (std::size_t k = 1; k < n; ++k) cp |= (static_cast<unsigned char>(utf8[i + k]) & 0x3Fu) << (6 * (n - 1 - k));
    }
    i += n;
    if (cp == '<') o += "&lt;";
    else if (cp == '>') o += "&gt;";
    else if (cp == '&') o += "&amp;";
    else if (cp < 0x80) o.push_back(static_cast<char>(cp));
    else o += "&#" + std::to_string(cp) + ";";
  }
  return o;
}

/// UTF-8 -> bytes the Furcadia server accepts (Latin-1); other characters become '?'. Newlines become spaces.
inline std::string to_latin1(std::string_view utf8) {
  std::string o;
  for (std::size_t i = 0; i < utf8.size();) {
    const unsigned char c = static_cast<unsigned char>(utf8[i]);
    std::uint32_t cp = c;
    std::size_t n = 1;
    if (c >= 0xF0) { cp = (c & 7u) << 18; n = 4; }
    else if (c >= 0xE0) { cp = (c & 15u) << 12; n = 3; }
    else if (c >= 0xC0) { cp = (c & 31u) << 6; n = 2; }
    if (n > 1) {
      if (i + n > utf8.size()) break;
      for (std::size_t k = 1; k < n; ++k) cp |= (static_cast<unsigned char>(utf8[i + k]) & 0x3Fu) << (6 * (n - 1 - k));
    }
    i += n;
    o.push_back(cp == '\n' || cp == '\r' ? ' ' : cp < 256 ? static_cast<char>(cp) : '?');
  }
  return o;
}

/// Worth sending to a translator: has at least two letters.
inline bool worth_translating(std::string_view utf8) {
  int letters = 0;
  for (const char ch : utf8) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80) ++letters;
  }
  return letters >= 2;
}

}  // namespace translate
