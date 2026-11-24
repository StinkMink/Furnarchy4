#include "http_log.hpp"
#include "furn/url_redact.hpp"

#include <winhttp.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>

#include "iat.hpp"
#include "win_util.hpp"

namespace furn::win {
namespace {

using Handle = void*;
std::mutex g_mu;
std::atomic<bool> g_secrets{false}, g_headers{false}, g_bodies{false};
std::map<Handle, std::string> g_conn;     // connection handle -> "host:port"
std::map<Handle, std::string> g_req;      // request handle -> "METHOD host/path"
std::map<Handle, unsigned long long> g_bytes;
int g_budget = 600;                       // never write more than this many http lines per run

std::string narrow(const wchar_t* w, int n = -1) {
  std::string o;
  if (!w) return o;
  for (int i = 0; (n < 0 ? w[i] != 0 : i < n) && i < 1500; ++i) o += w[i] < 128 && w[i] >= 32 ? static_cast<char>(w[i]) : '?';
  return o;
}

// Hides secret-looking query values and token-like path segments (unless the user switched secret logging on).
std::string redact(const std::string& u) { return g_secrets ? u : furn::redact_url(u); }

std::string printable(const unsigned char* p, std::size_t n) {
  std::string o;
  for (std::size_t i = 0; i < n && i < 1500; ++i) {
    if (p[i] >= 32 && p[i] < 127) o += static_cast<char>(p[i]);
    else { char b[8]; std::snprintf(b, sizeof b, "\\x%02X", p[i]); o += b; }
  }
  if (n > 1500) o += "... (" + std::to_string(n) + " bytes)";
  return o;
}

void out(const std::string& s) {
  if (g_budget <= 0) return;
  if (--g_budget == 0) { log("[http] (log limit reached; no more http lines this run)"); return; }
  log("[http] " + s);
}

// ---- WinHTTP ----
using CrackUrlFn = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPURL_COMPONENTS);
using ConnectFn = HINTERNET(WINAPI*)(HINTERNET, LPCWSTR, INTERNET_PORT, DWORD);
using OpenReqFn = HINTERNET(WINAPI*)(HINTERNET, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR*, DWORD);
using SendFn = BOOL(WINAPI*)(HINTERNET, LPCWSTR, DWORD, LPVOID, DWORD, DWORD, DWORD_PTR);
using RecvRespFn = BOOL(WINAPI*)(HINTERNET, LPVOID);
using QueryHdrFn = BOOL(WINAPI*)(HINTERNET, DWORD, LPCWSTR, LPVOID, LPDWORD, LPDWORD);
using ReadFn = BOOL(WINAPI*)(HINTERNET, LPVOID, DWORD, LPDWORD);
using CloseFn = BOOL(WINAPI*)(HINTERNET);
using WriteFn = BOOL(WINAPI*)(HINTERNET, LPCVOID, DWORD, LPDWORD);
WriteFn r_write;
CrackUrlFn r_crack; ConnectFn r_connect; OpenReqFn r_open; SendFn r_send; RecvRespFn r_recv; QueryHdrFn r_query; ReadFn r_read; CloseFn r_close;

BOOL WINAPI h_crack(LPCWSTR url, DWORD len, DWORD flags, LPURL_COMPONENTS uc) {
  out("url: " + redact(narrow(url, len ? static_cast<int>(len) : -1)));
  return r_crack(url, len, flags, uc);
}

HINTERNET WINAPI h_connect(HINTERNET s, LPCWSTR host, INTERNET_PORT port, DWORD res) {
  HINTERNET h = r_connect(s, host, port, res);
  const std::string hp = narrow(host) + ":" + std::to_string(port);
  { std::lock_guard<std::mutex> l(g_mu); if (h) g_conn[h] = hp; }
  out("connect " + hp + (h ? "" : " FAILED err " + std::to_string(GetLastError())));
  return h;
}

HINTERNET WINAPI h_open(HINTERNET c, LPCWSTR verb, LPCWSTR obj, LPCWSTR ver, LPCWSTR ref, LPCWSTR* types, DWORD flags) {
  HINTERNET h = r_open(c, verb, obj, ver, ref, types, flags);
  std::string host;
  { std::lock_guard<std::mutex> l(g_mu); if (auto it = g_conn.find(c); it != g_conn.end()) host = it->second; }
  const std::string line = (verb ? narrow(verb) : std::string("GET")) + " " + host + redact(narrow(obj));
  { std::lock_guard<std::mutex> l(g_mu); if (h) g_req[h] = line; }
  out("request " + line + ((flags & WINHTTP_FLAG_SECURE) ? " [https]" : " [http]") + (h ? "" : " FAILED"));
  return h;
}

BOOL WINAPI h_send(HINTERNET r, LPCWSTR hdr, DWORD hlen, LPVOID opt, DWORD olen, DWORD total, DWORD_PTR ctx) {
  std::string what;
  { std::lock_guard<std::mutex> l(g_mu); if (auto it = g_req.find(r); it != g_req.end()) what = it->second; }
  // Only these header names are ever written out; everything else (cookies, tokens, ...) is dropped.
  std::string keep;
  const std::string h = hdr ? narrow(hdr, hlen == static_cast<DWORD>(-1) ? -1 : static_cast<int>(hlen)) : "";
  std::size_t i = 0;
  while (i < h.size()) {
    auto e = h.find("\r\n", i);
    if (e == std::string::npos) e = h.size();
    std::string ln = h.substr(i, e - i), low = ln;
    for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (g_headers) { keep += ln + " | "; i = e + 2; continue; }
    for (const char* ok : {"range:", "content-type:", "content-length:", "user-agent:", "accept:", "host:"})
      if (low.rfind(ok, 0) == 0) { keep += ln + " | "; break; }
    i = e + 2;
  }
  out("send " + what + " headers[" + keep + "] body " + std::to_string(total ? total : olen) + " bytes" + (g_bodies ? "" : " (not logged)"));
  if (g_bodies && opt && olen) out("body " + printable(static_cast<const unsigned char*>(opt), olen));
  return r_send(r, hdr, hlen, opt, olen, total, ctx);
}

BOOL WINAPI h_recv(HINTERNET r, LPVOID res) {
  const BOOL ok = r_recv(r, res);
  out(std::string("receive-response ") + (ok ? "started" : "FAILED err " + std::to_string(GetLastError())));
  return ok;
}

BOOL WINAPI h_query(HINTERNET r, DWORD level, LPCWSTR name, LPVOID buf, LPDWORD len, LPDWORD idx) {
  const BOOL ok = r_query(r, level, name, buf, len, idx);
  if (ok && buf) {
    const DWORD what = level & 0xFFFF;
    const bool num = (level & WINHTTP_QUERY_FLAG_NUMBER) != 0;
    std::string v;
    if (num && len && *len >= 4) v = std::to_string(*static_cast<DWORD*>(buf));
    else if (!num && len) v = narrow(static_cast<const wchar_t*>(buf), static_cast<int>(*len / 2));
    const char* nm = what == WINHTTP_QUERY_STATUS_CODE ? "status" : what == WINHTTP_QUERY_CONTENT_LENGTH ? "content-length"
                   : what == WINHTTP_QUERY_CONTENT_TYPE ? "content-type" : what == WINHTTP_QUERY_LOCATION ? "location"
                   : what == WINHTTP_QUERY_LAST_MODIFIED ? "last-modified" : what == WINHTTP_QUERY_SERVER ? "server"
                   : what == WINHTTP_QUERY_RAW_HEADERS_CRLF ? "headers" : what == WINHTTP_QUERY_CONTENT_DISPOSITION ? "content-disposition" : nullptr;
    if (nm) {
      if (what == WINHTTP_QUERY_LOCATION) v = redact(v);
      if (what == WINHTTP_QUERY_RAW_HEADERS_CRLF) {  // drop cookie lines
        std::string k; std::size_t i = 0;
        while (i < v.size()) {
          auto e = v.find("\r\n", i); if (e == std::string::npos) e = v.size();
          std::string ln = v.substr(i, e - i), low = ln;
          for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
          if (g_headers || (low.find("cookie") == std::string::npos && low.find("authorization") == std::string::npos)) k += ln + " | ";
          i = e + 2;
        }
        v = k;
      }
      out(std::string("response ") + nm + ": " + v);
    }
  }
  return ok;
}

BOOL WINAPI h_write(HINTERNET r, LPCVOID buf, DWORD n, LPDWORD wrote) {
  if (g_bodies && buf && n) out("body (write) " + printable(static_cast<const unsigned char*>(buf), n));
  else out("body (write) " + std::to_string(n) + " bytes (not logged)");
  return r_write(r, buf, n, wrote);
}

BOOL WINAPI h_read(HINTERNET r, LPVOID buf, DWORD n, LPDWORD got) {
  const BOOL ok = r_read(r, buf, n, got);
  if (ok && got && *got) { std::lock_guard<std::mutex> l(g_mu); g_bytes[r] += *got; }
  return ok;
}

BOOL WINAPI h_close(HINTERNET h) {
  std::string what; unsigned long long b = 0; bool was_req = false;
  {
    std::lock_guard<std::mutex> l(g_mu);
    if (auto it = g_req.find(h); it != g_req.end()) { what = it->second; was_req = true; g_req.erase(it); }
    g_conn.erase(h);
    if (auto it = g_bytes.find(h); it != g_bytes.end()) { b = it->second; g_bytes.erase(it); }
  }
  if (was_req) out("done " + what + " - " + std::to_string(b) + " bytes read");
  return r_close(h);
}

// ---- files the client opens that look like dream data ----
using CreateWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
CreateWFn r_createw; CreateAFn r_createa;

bool dreamish(std::string p) {
  for (auto& c : p) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  for (const char* s : {".map", ".ds", ".dsc", "dream", "tempdream", "\\dynamic", "/dynamic", ".fdz", ".fsh.", ".zip", ".fbp"}) {
    const std::string n = s;
    if (p.find(n) != std::string::npos) return true;
  }
  return false;
}

void file_note(const std::string& p, DWORD access, DWORD disp) {
  static int n = 0;
  if (n > 150 || !dreamish(p)) return;
  ++n;
  out(std::string("file ") + ((access & GENERIC_WRITE) || (access & FILE_WRITE_DATA) ? "write " : "open ") +
      (disp == CREATE_ALWAYS || disp == CREATE_NEW ? "(create) " : "") + p);
}

HANDLE WINAPI h_createw(LPCWSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) {
  file_note(narrow(n), a, d);
  return r_createw(n, a, s, sa, d, f, t);
}
HANDLE WINAPI h_createa(LPCSTR n, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t) {
  file_note(n ? n : "", a, d);
  return r_createa(n, a, s, sa, d, f, t);
}

template <class F> bool hk(HMODULE exe, const char* dll, const char* name, F& real, void* repl) {
  real = reinterpret_cast<F>(hook_import(exe, dll, name, repl));
  return real != nullptr;
}

}  // namespace

void HttpLog::set_log_secrets(bool on) { g_secrets = on; }
bool HttpLog::log_secrets() { return g_secrets; }
void HttpLog::set_log_headers(bool on) { g_headers = on; }
bool HttpLog::log_headers() { return g_headers; }
void HttpLog::set_log_bodies(bool on) { g_bodies = on; }
bool HttpLog::log_bodies() { return g_bodies; }

bool HttpLog::install(HMODULE exe) {
  int n = 0;
  if (const char* e = std::getenv("FURNARCHY4_LOG_SECRETS")) g_secrets = e[0] == '1';
  if (const char* e = std::getenv("FURNARCHY4_LOG_HEADERS")) g_headers = e[0] == '1';
  if (const char* e = std::getenv("FURNARCHY4_LOG_BODIES")) g_bodies = e[0] == '1';
  n += hk(exe, "winhttp.dll", "WinHttpCrackUrl", r_crack, reinterpret_cast<void*>(&h_crack));
  n += hk(exe, "winhttp.dll", "WinHttpConnect", r_connect, reinterpret_cast<void*>(&h_connect));
  n += hk(exe, "winhttp.dll", "WinHttpOpenRequest", r_open, reinterpret_cast<void*>(&h_open));
  n += hk(exe, "winhttp.dll", "WinHttpSendRequest", r_send, reinterpret_cast<void*>(&h_send));
  n += hk(exe, "winhttp.dll", "WinHttpReceiveResponse", r_recv, reinterpret_cast<void*>(&h_recv));
  n += hk(exe, "winhttp.dll", "WinHttpQueryHeaders", r_query, reinterpret_cast<void*>(&h_query));
  n += hk(exe, "winhttp.dll", "WinHttpWriteData", r_write, reinterpret_cast<void*>(&h_write));
  n += hk(exe, "winhttp.dll", "WinHttpReadData", r_read, reinterpret_cast<void*>(&h_read));
  n += hk(exe, "winhttp.dll", "WinHttpCloseHandle", r_close, reinterpret_cast<void*>(&h_close));
  const int nf = hk(exe, "kernel32.dll", "CreateFileW", r_createw, reinterpret_cast<void*>(&h_createw)) +
                 hk(exe, "kernel32.dll", "CreateFileA", r_createa, reinterpret_cast<void*>(&h_createa));
  log("http log: " + std::to_string(n) + " of 9 WinHTTP imports and " + std::to_string(nf) + " of 2 file-open imports hooked");
  return n > 0;
}

}  // namespace furn::win
