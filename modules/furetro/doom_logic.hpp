#pragma once
// Key table for the built-in Doom (portable, unit tested): the keys are Doom's own defaults. The Windows side is in doom.hpp.
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace mapview::doom {

// Doom's own key codes (from the engine).
enum : int { kUp = 0xad, kDown = 0xaf, kLeft = 0xac, kRight = 0xae, kCtrl = 0x9d, kShift = 0xb6, kAlt = 0xb8, kEsc = 27, kEnter = 13, kSpace = 32,
             kTab = 9, kBackspace = 127, kPause = 0xff, kF1 = 0x80 + 0x3b };

/// A Windows virtual key and the Doom key it presses.
struct Bind { unsigned vk; int to; };
inline const std::vector<Bind>& binds() {
  static const std::vector<Bind> b = [] {
    std::vector<Bind> v = {
        {0x26, kUp}, {0x28, kDown}, {0x25, kLeft}, {0x27, kRight},  // arrows: move and turn
        {0x11, kCtrl},                                              // Ctrl: fire
        {0x20, kSpace},                                             // Space: use / open
        {0x10, kShift},                                             // Shift: run
        {0x12, kAlt},                                               // Alt: strafe while turning
        {0xBC, ','}, {0xBE, '.'},                                   // , and . : strafe
        {0x0D, kEnter}, {0x09, kTab}, {0x08, kBackspace}, {0x13, kPause},
        {0xBD, '-'}, {0xBB, '='},                                   // screen size
        {0xDB, '['}, {0xDD, ']'}, {0xBA, ';'}, {0xDE, '\''}, {0xBF, '/'},
    };
    for (unsigned k = 0; k < 12; ++k) v.push_back({0x70 + k, kF1 + static_cast<int>(k == 10 ? 0x57 - 0x3b - 10 : k == 11 ? 0x58 - 0x3b - 11 : 0) + static_cast<int>(k)});  // F1-F12
    for (unsigned k = 0; k < 10; ++k) v.push_back({0x30 + k, '0' + static_cast<int>(k)});   // 0-9: weapons, cheats
    for (unsigned k = 0; k < 26; ++k) v.push_back({0x41 + k, 'a' + static_cast<int>(k)});   // A-Z: cheats, y/n prompts
    return v;
  }();
  return b;
}
/// The Doom key a Windows key presses. With WASD movement on, W/S walk and A/D strafe (the arrows still turn).
inline int target_for(unsigned vk, int normal, bool wasd) {
  if (wasd) switch (vk) { case 0x57: return kUp; case 0x53: return kDown; case 0x41: return ','; case 0x44: return '.'; default: break; }
  return normal;
}
/// True for keys the overlay keeps from the client while Doom is being played (so the avatar does not move and nothing is typed).
/// Esc is handled separately: it opens/closes Doom's menu.
inline bool is_locked_key(unsigned vk) {
  for (const auto& b : binds()) if (vk == b.vk) return true;
  return false;
}


// ---- which Doom games the built-in engine can run ----
// The engine is a vanilla Doom 1.9 port, so it runs the Doom family: Doom (shareware, registered, The Ultimate Doom), Doom II, Final Doom
// (TNT: Evilution, The Plutonia Experiment) and the free Freedoom IWADs, plus map packs (PWADs) on top. It cannot run Heretic, Hexen or Strife.
struct Iwad { const char* file; const char* title; };
inline const std::vector<Iwad>& known_iwads() {
  static const std::vector<Iwad> v = {
      {"doom2.wad", "Doom II: Hell on Earth"},
      {"doomu.wad", "The Ultimate Doom"},
      {"doom.wad", "Doom"},
      {"doom1.wad", "Doom (shareware)"},
      {"tnt.wad", "Final Doom: TNT Evilution"},
      {"plutonia.wad", "Final Doom: The Plutonia Experiment"},
      {"freedoom2.wad", "Freedoom: Phase 2"},
      {"freedoom1.wad", "Freedoom: Phase 1"},
      {"freedm.wad", "FreeDM"},
  };
  return v;
}
inline std::string lower_of(std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
inline std::string base_name(const std::string& p) { const auto i = p.find_last_of("/\\"); return i == std::string::npos ? p : p.substr(i + 1); }
/// The friendly name of a well-known IWAD file name (any folder), or "".
inline std::string iwad_title(const std::string& path) {
  const std::string b = lower_of(base_name(path));
  for (const auto& k : known_iwads()) if (b == k.file) return k.title;
  return "";
}
/// "a.wad;b.wad" -> {"a.wad","b.wad"}: map packs are separated by semicolons (quotes and blanks around a name are dropped).
inline std::vector<std::string> split_wads(const std::string& list) {
  std::vector<std::string> out;
  std::string cur;
  auto flush = [&] {
    std::size_t a = 0, b = cur.size();
    while (a < b && (std::isspace(static_cast<unsigned char>(cur[a])) || cur[a] == '"')) ++a;
    while (b > a && (std::isspace(static_cast<unsigned char>(cur[b - 1])) || cur[b - 1] == '"')) --b;
    if (b > a) out.push_back(cur.substr(a, b - a));
    cur.clear();
  };
  for (char c : list) { if (c == ';') flush(); else cur += c; }
  flush();
  return out;
}
inline std::string join_wads(const std::vector<std::string>& v, char sep) { std::string r; for (const auto& s : v) { if (!r.empty()) r += sep; r += s; } return r; }
/// True when the file starts with "IWAD".
inline bool is_iwad_file(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  char h[4] = {};
  return f.read(h, 4) && h[0] == 'I' && h[1] == 'W' && h[2] == 'A' && h[3] == 'D';
}
struct FoundIwad { std::string path, title; };
/// The IWADs in these folders, best-known first (well-known names, then any other file that is an IWAD).
inline std::vector<FoundIwad> scan_iwads(const std::vector<std::string>& dirs) {
  namespace fs = std::filesystem;
  std::vector<FoundIwad> out;
  std::error_code ec;
  auto have = [&](const std::string& path) { for (const auto& f : out) if (lower_of(f.path) == lower_of(path)) return true; return false; };
  for (const auto& k : known_iwads())
    for (const auto& d : dirs) {
      if (d.empty() || !fs::is_directory(d, ec)) continue;
      for (const auto& e : fs::directory_iterator(d, ec))
        if (e.is_regular_file(ec) && lower_of(e.path().filename().string()) == k.file && !have(e.path().string())) out.push_back({e.path().string(), k.title});
    }
  for (const auto& d : dirs) {
    if (d.empty() || !fs::is_directory(d, ec)) continue;
    for (const auto& e : fs::directory_iterator(d, ec)) {
      if (!e.is_regular_file(ec) || lower_of(e.path().extension().string()) != ".wad" || have(e.path().string())) continue;
      if (is_iwad_file(e.path())) out.push_back({e.path().string(), e.path().filename().string()});
    }
  }
  return out;
}
/// Turns what the user typed into an IWAD path: an existing file, or a name such as "doom2", "tnt" or "freedoom1" found in `dirs`.
/// Returns "" when nothing matches.
inline std::string resolve_iwad(const std::string& spec, const std::vector<std::string>& dirs) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (spec.empty()) return "";
  if (fs::is_regular_file(spec, ec)) return spec;
  std::string want = lower_of(base_name(spec));
  if (want.size() < 4 || want.substr(want.size() - 4) != ".wad") want += ".wad";
  for (const auto& f : scan_iwads(dirs)) if (lower_of(base_name(f.path)) == want) return f.path;
  return "";
}

}  // namespace mapview::doom
