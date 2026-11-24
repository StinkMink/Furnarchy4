#include "win_util.hpp"

#include <cstdio>
#include <mutex>

namespace furn::win {

std::wstring widen(std::string_view s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

std::string narrow(std::wstring_view w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<std::size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

std::filesystem::path module_dir(HMODULE m) {
  wchar_t buf[MAX_PATH * 2];
  const DWORD n = GetModuleFileNameW(m, buf, static_cast<DWORD>(sizeof buf / sizeof buf[0]));
  return std::filesystem::path(std::wstring(buf, n)).parent_path();
}

namespace {
std::mutex g_log_mutex;
std::filesystem::path g_log_dir;
}  // namespace

void set_log_dir(const std::filesystem::path& dir) {
  std::lock_guard lock(g_log_mutex);
  g_log_dir = dir;
}

void log(std::string_view line) {
  std::string msg = "[furnarchy] ";
  msg.append(line);
  msg.push_back('\n');
  OutputDebugStringA(msg.c_str());
  std::lock_guard lock(g_log_mutex);
  if (g_log_dir.empty()) return;
  if (std::FILE* f = _wfopen((g_log_dir / L"furnarchy.log").c_str(), L"ab")) {
    std::fwrite(msg.data(), 1, msg.size(), f);
    std::fclose(f);
  }
}

std::string latin1_to_utf8(std::string_view s) {
  std::string out;
  for (const char ch : s) {
    const auto c = static_cast<unsigned char>(ch);
    if (c < 0x80) out.push_back(static_cast<char>(c));
    else {
      out.push_back(static_cast<char>(0xC0 | (c >> 6)));
      out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
  }
  return out;
}

}  // namespace furn::win
