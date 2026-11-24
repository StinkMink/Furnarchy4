#pragma once
// Small Windows helpers shared by the native modules: DPAPI-protected secrets and a blocking WinHTTP request.
// Call http_request from a worker thread only.
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>

#include <string>
#include <vector>

namespace furnnet {

// Secrets are protected with DPAPI for this Windows account plus an application-specific "entropy" value, so another program running as
// the same user cannot simply call CryptUnprotectData on a copy of settings.ini. Data written by older builds (without the entropy)
// is still read, and callers re-save it when `legacy` comes back true.
inline DATA_BLOB entropy_blob() {
  static BYTE e[] = {'F', 'u', 'r', 'n', 'a', 'r', 'c', 'h', 'y', '4', '/', 's', 'e', 'c', 'r', 'e', 't', '/', 'v', '2'};
  return DATA_BLOB{static_cast<DWORD>(sizeof e), e};
}
inline void wipe(std::string& s) {
  if (!s.empty()) SecureZeroMemory(s.data(), s.size());
  s.clear();
}

inline std::string protect_hex(const std::string& plain, const wchar_t* label = L"Furnarchy") {
  if (plain.empty()) return {};
  DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))}, out{};
  DATA_BLOB ent = entropy_blob();
  if (!CryptProtectData(&in, label, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};
  static const char* hex = "0123456789abcdef";
  std::string h;
  for (DWORD i = 0; i < out.cbData; ++i) { h += hex[out.pbData[i] >> 4]; h += hex[out.pbData[i] & 15]; }
  LocalFree(out.pbData);
  return h;
}
inline std::string unprotect_hex(const std::string& hex, bool* legacy = nullptr) {
  if (legacy) *legacy = false;
  if (hex.empty() || hex.size() % 2) return {};
  std::vector<BYTE> raw;
  const auto nib = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    const int a = nib(hex[i]), b = nib(hex[i + 1]);
    if (a < 0 || b < 0) return {};
    raw.push_back(static_cast<BYTE>(a * 16 + b));
  }
  DATA_BLOB in{static_cast<DWORD>(raw.size()), raw.data()}, out{};
  DATA_BLOB ent = entropy_blob();
  if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return {};  // written by an older build
    if (legacy) *legacy = true;
  }
  std::string plain(reinterpret_cast<char*>(out.pbData), out.cbData);
  SecureZeroMemory(out.pbData, out.cbData);
  LocalFree(out.pbData);
  return plain;
}

inline std::wstring widen_utf8(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

struct HttpResult {
  int status = 0;  ///< 0 = could not connect / send
  std::string body;
};

/// HTTPS request to https://host/path. `headers` are lines like "Content-Type: application/json" joined with \r\n.
inline HttpResult http_request(const std::string& method, const std::string& host, const std::string& path, const std::string& headers,
                               const std::string& body, DWORD timeout_ms = 15000) {
  HttpResult r;
  HINTERNET ses = WinHttpOpen(L"Furnarchy/4", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!ses) return r;
  WinHttpSetTimeouts(ses, static_cast<int>(timeout_ms), static_cast<int>(timeout_ms), static_cast<int>(timeout_ms), static_cast<int>(timeout_ms));
  HINTERNET con = WinHttpConnect(ses, widen_utf8(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
  HINTERNET req = con ? WinHttpOpenRequest(con, widen_utf8(method).c_str(), widen_utf8(path).c_str(), nullptr, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                      : nullptr;
  if (req) {
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP, hops = 5;  // never follow a redirect down to plain http
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
    WinHttpSetOption(req, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &hops, sizeof hops);
    const std::wstring h = widen_utf8(headers);
    if (WinHttpSendRequest(req, h.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : h.c_str(), h.empty() ? 0 : static_cast<DWORD>(-1L),
                           body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                           static_cast<DWORD>(body.size()), 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
      DWORD code = 0, len = sizeof code;
      WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX);
      r.status = static_cast<int>(code);
      for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
        std::string chunk(avail, '\0');
        DWORD got = 0;
        if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) break;
        r.body.append(chunk, 0, got);
        if (r.body.size() > (4u << 20)) break;
      }
    }
  }
  if (req) WinHttpCloseHandle(req);
  if (con) WinHttpCloseHandle(con);
  WinHttpCloseHandle(ses);
  return r;
}

}  // namespace furnnet
