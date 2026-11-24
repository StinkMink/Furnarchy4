#pragma once
// Small HTTPS downloader (WinHTTP) and a one-thread job queue, used for libretro-database names, thumbnails and cheats.
// Windows only. Nothing here ever blocks the UI: callers post jobs and are told through a window message when they finish.
#include <windows.h>
#include <winhttp.h>

#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace mapview::retro {

/// GET `url` into `body`. Returns the HTTP status (200, 404, ...) or 0 if the network was unreachable. Follows redirects; gives up after `max_bytes`.
/// The Windows error of the last failed request on this thread (for the debug log).
inline DWORD& http_last_error() { static thread_local DWORD e = 0; return e; }
inline int http_get(const std::string& url, std::string& body, std::size_t max_bytes = 96u << 20) {
  body.clear();
  http_last_error() = 0;
  std::wstring wurl(url.begin(), url.end());
  URL_COMPONENTS uc{};
  uc.dwStructSize = sizeof uc;
  wchar_t host[256] = {}, path[2048] = {};
  uc.lpszHostName = host; uc.dwHostNameLength = 255;
  uc.lpszUrlPath = path; uc.dwUrlPathLength = 2047;
  if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) return 0;
  if (uc.nScheme != INTERNET_SCHEME_HTTPS) return 0;  // downloads are HTTPS only
  int status = 0;
  if (HINTERNET s = WinHttpOpen(L"Furnarchy4-MapOverlay", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0)) {
    WinHttpSetTimeouts(s, 8000, 8000, 15000, 20000);
    if (HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0)) {
      if (HINTERNET r = WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)) {
        if (WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
          DWORD code = 0, len = sizeof code;
          if (WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX)) status = static_cast<int>(code);
          if (status == 200) {
            char buf[16384];
            DWORD got = 0;
            while (WinHttpReadData(r, buf, sizeof buf, &got) && got) {
              body.append(buf, got);
              if (body.size() > max_bytes) { status = 0; body.clear(); break; }
            }
          }
        } else {
          http_last_error() = GetLastError();
        }
        WinHttpCloseHandle(r);
      }
      WinHttpCloseHandle(c);
    }
    WinHttpCloseHandle(s);
  }
  return status;
}
/// GET into a file (written through a temporary name, so a half download never looks finished). Returns the HTTP status, 0 = network error, -1 = could not write.
inline int http_download(const std::string& url, const std::string& dest) {
  std::string body;
  const int st = http_get(url, body);
  if (st != 200) return st;
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::create_directories(fs::path(dest).parent_path(), ec);
  const std::string tmp = dest + ".part";
  { std::ofstream f(tmp, std::ios::binary | std::ios::trunc); if (!f) return -1; f.write(body.data(), static_cast<std::streamsize>(body.size())); if (!f) return -1; }
  fs::rename(tmp, dest, ec);
  if (ec) { fs::remove(dest, ec); ec.clear(); fs::rename(tmp, dest, ec); }
  return ec ? -1 : 200;
}

/// Runs posted jobs one at a time on its own thread. Dropping it (or stop()) discards queued jobs; a job already running finishes by itself.
class Online {
 public:
  Online() : s_(std::make_shared<State>()) {
    auto s = s_;
    std::thread([s] {
      for (;;) {
        std::function<void()> job;
        {
          std::unique_lock<std::mutex> lk(s->mu);
          s->cv.wait(lk, [&] { return s->stop || !s->q.empty(); });
          if (s->stop) return;
          job = std::move(s->q.front());
          s->q.pop_front();
        }
        try { job(); } catch (...) {}  // a failed download must never take the program down
      }
    }).detach();
  }
  ~Online() { stop(); }
  Online(const Online&) = delete;
  Online& operator=(const Online&) = delete;
  void post(std::function<void()> job) {
    std::lock_guard<std::mutex> lk(s_->mu);
    if (s_->stop) return;
    s_->q.push_back(std::move(job));
    s_->cv.notify_one();
  }
  void stop() {
    std::lock_guard<std::mutex> lk(s_->mu);
    s_->stop = true;
    s_->q.clear();
    s_->cv.notify_all();
  }
  [[nodiscard]] std::size_t pending() const { std::lock_guard<std::mutex> lk(s_->mu); return s_->q.size(); }

 private:
  struct State { mutable std::mutex mu; std::condition_variable cv; std::deque<std::function<void()>> q; bool stop = false; };
  std::shared_ptr<State> s_;
};

}  // namespace mapview::retro
