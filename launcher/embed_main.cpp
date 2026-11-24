// furnarchy4-embed.exe: makes Furcadia.exe load Furnarchy 4 by itself, so starting Furcadia any normal way
// (its own launcher, a shortcut, a character file) runs with Furnarchy.
//   furnarchy4-embed.exe                 asks what to do (install, or remove if already installed)
//   furnarchy4-embed.exe --install       patch Furcadia.exe in place (the original is kept as Furcadia.exe.f4orig)
//   furnarchy4-embed.exe --restore       put the original Furcadia.exe back
//   furnarchy4-embed.exe --out FILE      write a patched copy to FILE and leave Furcadia.exe alone
//   --client PATH                        which Furcadia.exe (default: launch.ini, then the usual folders)
// The path of furn4.dll next to this tool is written into the patched file, so do not move the Furnarchy folder
// afterwards (run --install again if you do).
#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "furn/ini.hpp"
#include "furn/pe_embed.hpp"
#include "win_util.hpp"

namespace fs = std::filesystem;

namespace {
void say(const std::wstring& text, UINT icon = MB_ICONINFORMATION) { MessageBoxW(nullptr, text.c_str(), L"Furnarchy embed", MB_OK | icon); }

fs::path default_client() {
  const fs::path here = furn::win::module_dir(nullptr);
  if (auto ini = furn::IniFile::load(here / "launch.ini"))
    if (auto c = ini->get("client")) return furn::win::widen(*c);
  for (const wchar_t* env : {L"ProgramFiles(x86)", L"ProgramFiles", L"LOCALAPPDATA"}) {
    wchar_t buf[MAX_PATH];
    if (!GetEnvironmentVariableW(env, buf, MAX_PATH)) continue;
    for (const wchar_t* sub : {L"Furcadia\\Furcadia.exe", L"Programs\\Furcadia\\Furcadia.exe"}) {
      const fs::path p = fs::path(buf) / sub;
      if (fs::exists(p)) return p;
    }
  }
  HKEY key;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Dragon's Eye Productions\\Furcadia\\Programs", 0, KEY_READ | KEY_WOW64_32KEY, &key) == ERROR_SUCCESS) {
    wchar_t buf[MAX_PATH] = {};
    DWORD size = sizeof buf - sizeof(wchar_t), type = REG_SZ;
    const bool ok = RegQueryValueExW(key, L"Path", nullptr, &type, reinterpret_cast<BYTE*>(buf), &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    if (ok) {
      const fs::path p = fs::path(buf) / L"Furcadia.exe";
      if (fs::exists(p)) return p;
    }
  }
  return {};
}

bool read_all(const fs::path& p, std::vector<std::uint8_t>& out) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return !out.empty();
}
// Writes next to the target and then swaps it in, so a crash or a full disk never leaves a half-written Furcadia.exe.
bool write_all(const fs::path& p, const std::vector<std::uint8_t>& data) {
  const fs::path tmp = fs::path(p).concat(L".f4tmp");
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    f.flush();
    if (!f) { f.close(); std::error_code ec; fs::remove(tmp, ec); return false; }
  }
  std::error_code ec;
  if (fs::file_size(tmp, ec) != data.size() || ec) { fs::remove(tmp, ec); return false; }
  if (!MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { fs::remove(tmp, ec); return false; }
  return true;
}
}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  fs::path client, out;
  enum class Mode { Ask, Install, Restore, Copy } mode = Mode::Ask;
  for (int i = 1; i < argc; ++i) {
    const std::wstring a = argv[i];
    if (a == L"--client" && i + 1 < argc) client = argv[++i];
    else if (a == L"--out" && i + 1 < argc) { out = argv[++i]; mode = Mode::Copy; }
    else if (a == L"--install") mode = Mode::Install;
    else if (a == L"--restore") mode = Mode::Restore;
  }
  LocalFree(argv);
  if (client.empty()) client = default_client();
  if (client.empty() || !fs::exists(client)) {
    say(L"Could not find Furcadia.exe.\n\nRun furnarchy4-embed.exe --client \"C:\\path\\to\\Furcadia.exe\" or put the line\nclient=C:\\path\\to\\Furcadia.exe\nin launch.ini next to this tool.", MB_ICONERROR);
    return 1;
  }
  const fs::path dll = furn::win::module_dir(nullptr) / L"furn4.dll";
  const fs::path backup = fs::path(client).concat(L".f4orig");
  std::vector<std::uint8_t> exe;
  if (!read_all(client, exe)) {
    say(L"Could not read " + client.wstring(), MB_ICONERROR);
    return 1;
  }
  const bool embedded = furn::is_embedded(exe);
  if (mode == Mode::Ask) {
    if (embedded) {
      const auto path = furn::embedded_path(exe);
      const std::wstring have(path.begin(), path.end());
      const int a = MessageBoxW(nullptr,
                                (client.wstring() + L"\n\nalready loads Furnarchy 4 from:\n" + have +
                                 L"\n\nYes = reinstall (use this folder's furn4.dll)\nNo = remove it again\nCancel = do nothing").c_str(),
                                L"Furnarchy embed", MB_YESNOCANCEL | MB_ICONQUESTION);
      if (a == IDCANCEL) return 0;
      mode = a == IDYES ? Mode::Install : Mode::Restore;
    } else {
      const int a = MessageBoxW(nullptr,
                                (L"Make Furcadia always start with Furnarchy 4?\n\n" + client.wstring() +
                                 L"\n\nThe original is kept as Furcadia.exe.f4orig and this tool can put it back. "
                                 L"If Furcadia updates itself, run this tool again.").c_str(),
                                L"Furnarchy embed", MB_YESNO | MB_ICONQUESTION);
      if (a != IDYES) return 0;
      mode = Mode::Install;
    }
  }

  if (mode == Mode::Restore) {
    if (!embedded) {
      say(L"Furcadia.exe has no Furnarchy loader; nothing to remove.");
      return 0;
    }
    std::vector<std::uint8_t> original;
    furn::EmbedResult r;
    // Take the loader out of the exe as it is now. The saved backup is only a fallback: it may be from an older Furcadia version.
    r = furn::remove_loader(exe);
    if (!r.ok() && fs::exists(backup) && read_all(backup, original) && !furn::is_embedded(original)) { r = furn::EmbedResult{}; r.image = original; }
    std::error_code ec;
    if (!r.ok() || !write_all(client, r.image)) {
      say(L"Could not restore Furcadia.exe" + (r.error.empty() ? std::wstring() : L": " + furn::win::widen(r.error)) +
              L"\n\nIf it is in Program Files, run this tool as administrator.", MB_ICONERROR);
      return 1;
    }
    fs::remove(backup, ec);
    say(L"Furcadia.exe is back to the original.");
    return 0;
  }

  if (!fs::exists(dll)) {
    say(L"furn4.dll is missing next to furnarchy4-embed.exe.", MB_ICONERROR);
    return 1;
  }
  // Start from the pristine file when reinstalling.
  if (embedded) {
    auto clean = furn::remove_loader(exe);
    if (!clean.ok()) {
      say(L"Could not prepare Furcadia.exe: " + furn::win::widen(clean.error), MB_ICONERROR);
      return 1;
    }
    exe = std::move(clean.image);
  }
  const std::u16string dll16(dll.wstring().begin(), dll.wstring().end());
  const auto r = furn::embed_loader(exe, dll16);
  if (!r.ok()) {
    say(L"Could not patch Furcadia.exe:\n" + furn::win::widen(r.error), MB_ICONERROR);
    return 1;
  }
  if (mode == Mode::Copy) {
    if (!write_all(out, r.image)) {
      say(L"Could not write " + out.wstring(), MB_ICONERROR);
      return 1;
    }
    say(L"Wrote " + out.wstring() + L"\n\nIt loads\n" + dll.wstring());
    return 0;
  }
  std::error_code ec;
  if (!embedded) {  // a clean exe: keep a copy of exactly this version (replacing an older backup, which a Furcadia update made stale)
    fs::copy_file(client, backup, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      say(L"Could not make a backup copy (" + furn::win::widen(ec.message()) + L").\n\nIf Furcadia is in Program Files, run this tool as administrator.", MB_ICONERROR);
      return 1;
    }
  }
  if (!write_all(client, r.image)) {
    say(L"Could not write " + client.wstring() + L".\n\nIf Furcadia is in Program Files, run this tool as administrator.", MB_ICONERROR);
    return 1;
  }
  say(L"Done. Furcadia now starts with Furnarchy 4 however you open it.\n\nIt loads\n" + dll.wstring() +
      L"\n\nDo not move the Furnarchy folder (or run this tool again if you do). To remove it, run this tool again.");
  return 0;
}
