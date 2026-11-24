#pragma once
// Hides secrets in web addresses before they are written to a log: query values whose name looks like a secret, any long
// token-like value, and long token-like path segments (session keys, signed links).
#include <cctype>
#include <string>

namespace furn {

inline bool url_secret_name(std::string k) {
  for (auto& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  for (const char* s : {"token", "pass", "pw", "auth", "key", "sig", "session", "secret", "cookie", "ctoken", "login", "hash", "code", "bearer", "credential"})
    if (k.find(s) != std::string::npos) return true;
  return false;
}

/// 24+ characters of letters, digits and - _ + / = . with at least one digit and one letter: looks like a key, not a word or a file name.
inline bool url_token_like(const std::string& v) {
  if (v.size() < 24) return false;
  bool digit = false, alpha = false;
  for (const unsigned char c : v) {
    if (std::isdigit(c)) digit = true;
    else if (std::isalpha(c)) alpha = true;
    else if (c != '-' && c != '_' && c != '+' && c != '/' && c != '=' && c != '.') return false;
  }
  return digit && alpha;
}

inline std::string redact_url(const std::string& u) {
  const auto q = u.find('?');
  std::string o;
  // path: every segment that looks like a token
  const std::string path = u.substr(0, q == std::string::npos ? u.size() : q);
  for (std::size_t i = 0; i <= path.size();) {
    auto slash = path.find('/', i);
    if (slash == std::string::npos) slash = path.size();
    const std::string seg = path.substr(i, slash - i);
    o += url_token_like(seg) && seg.find('.') == std::string::npos ? "<hidden>" : seg;
    if (slash < path.size()) o += '/';
    i = slash + 1;
  }
  if (q == std::string::npos) return o;
  o += '?';
  std::size_t i = q + 1;
  while (i <= u.size()) {
    auto amp = u.find('&', i);
    if (amp == std::string::npos) amp = u.size();
    const std::string pair = u.substr(i, amp - i);
    const auto eq = pair.find('=');
    if (eq == std::string::npos) o += pair;
    else {
      const std::string val = pair.substr(eq + 1);
      o += pair.substr(0, eq + 1) + (url_secret_name(pair.substr(0, eq)) || url_token_like(val) ? "<hidden>" : val);
    }
    if (amp < u.size()) o += '&';
    i = amp + 1;
  }
  return o;
}

}  // namespace furn
