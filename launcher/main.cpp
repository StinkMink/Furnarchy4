// furnarchy4.exe: finds Furcadia, starts it with Furnarchy 4 injected.
//   furnarchy4.exe [--client "C:\path\Furcadia.exe"] [--plain] [-- <arguments passed to Furcadia>]
//   --plain starts Furcadia without Furnarchy (used by Curses when "Start with Furnarchy" is off).
#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <string>

#include "furn/ini.hpp"
#include "injector.hpp"
#include "win_util.hpp"

namespace fs = std::filesystem;

namespace {
// One argument as it must appear on a Windows command line (quoted when it has spaces or quotes).
std::wstring quote_arg(const std::wstring& a) {
  if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
  std::wstring out = L"\"";
  std::size_t slashes = 0;
  for (const wchar_t c : a) {
    if (c == L'\\') { ++slashes; continue; }
    if (c == L'"') out.append(slashes * 2 + 1, L'\\');
    else out.append(slashes, L'\\');
    slashes = 0;
    out += c;
  }
  out.append(slashes * 2, L'\\');
  return out + L"\"";
}

fs::path default_client() {
  // 1. launch.ini next to the launcher: client=C:\...\Furcadia.exe
  const fs::path here = furn::win::module_dir(nullptr);
  if (auto ini = furn::IniFile::load(here / "launch.ini"))
    if (auto c = ini->get("client")) return furn::win::widen(*c);
  // 2. Common install locations.
  for (const wchar_t* env : {L"ProgramFiles(x86)", L"ProgramFiles", L"LOCALAPPDATA"}) {
    wchar_t buf[MAX_PATH];
    if (!GetEnvironmentVariableW(env, buf, MAX_PATH)) continue;
    for (const wchar_t* sub : {L"Furcadia\\Furcadia.exe", L"Programs\\Furcadia\\Furcadia.exe"}) {
      const fs::path p = fs::path(buf) / sub;
      if (fs::exists(p)) return p;
    }
  }
  return {};
}
}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  fs::path client;
  std::wstring extra;
  bool plain = false;
  for (int i = 1; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--client" && i + 1 < argc) client = argv[++i];
    else if (a == L"--plain") plain = true;
    else if (a == L"--") {
      for (int j = i + 1; j < argc; ++j) extra += (extra.empty() ? L"" : L" ") + quote_arg(argv[j]);
      break;
    }
  }
  LocalFree(argv);
  if (client.empty()) client = default_client();
  if (client.empty() || !fs::exists(client)) {
    MessageBoxW(nullptr,
                L"Could not find Furcadia.exe.\n\nRun furnarchy4.exe --client \"C:\\path\\to\\Furcadia.exe\" "
                L"or create launch.ini next to the launcher with the line:\nclient=C:\\path\\to\\Furcadia.exe",
                L"Furnarchy", MB_ICONERROR);
    return 1;
  }
  if (plain) {
    SetEnvironmentVariableW(L"FURNARCHY4_OFF", L"1");  // in case Furcadia.exe has the Furnarchy loader embedded
    std::wstring cmd = quote_arg(client.wstring()) + (extra.empty() ? L"" : L" " + extra);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const std::wstring dir = client.parent_path().wstring();
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
      MessageBoxW(nullptr, L"Could not start Furcadia.", L"Furnarchy", MB_ICONERROR);
      return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
  }
  const fs::path dll = furn::win::module_dir(nullptr) / L"furn4.dll";
  if (!fs::exists(dll)) {
    MessageBoxW(nullptr, L"furn4.dll is missing next to furnarchy4.exe.", L"Furnarchy", MB_ICONERROR);
    return 1;
  }
  std::string err;
  const DWORD rc = furn::win::launch_with_furnarchy({client, dll, extra}, &err);
  if (rc != 0) {
    MessageBoxA(nullptr, ("Could not start Furcadia:\n" + err).c_str(), "Furnarchy", MB_ICONERROR);
    return 1;
  }
  return 0;
}
