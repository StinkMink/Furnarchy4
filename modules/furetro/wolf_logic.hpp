#pragma once
// Wolfenstein 3D for the Furetro: which keys are forwarded, and what they become. Pure logic (no Windows headers) so it is tested natively.
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace mapview::wolf {

// SDL2 scancodes
enum Sc : int {
  kA = 4, kD = 7, kE = 8, kQ = 20, kS = 22, kW = 26, k1 = 30, k0 = 39, kReturn = 40, kEscape = 41, kBackspace = 42, kTab = 43, kSpace = 44,
  kMinus = 45, kEquals = 46, kF1 = 58, kPause = 72, kInsert = 73, kHome = 74, kPageUp = 75, kDelete = 76, kEnd = 77, kPageDown = 78,
  kRight = 79, kLeft = 80, kDown = 81, kUp = 82, kLCtrl = 224, kLShift = 225, kLAlt = 226,
};

/// Windows virtual-key code -> SDL scancode (0 = not forwarded).
inline int scancode_for_vk(unsigned vk) {
  if (vk >= 'A' && vk <= 'Z') return 4 + static_cast<int>(vk - 'A');
  if (vk >= '1' && vk <= '9') return k1 + static_cast<int>(vk - '1');
  if (vk == '0') return k0;
  if (vk >= 0x70 && vk <= 0x7B) return kF1 + static_cast<int>(vk - 0x70);  // F1-F12
  switch (vk) {
    case 0x0D: return kReturn;
    case 0x1B: return kEscape;
    case 0x08: return kBackspace;
    case 0x09: return kTab;
    case 0x20: return kSpace;
    case 0xBD: return kMinus;
    case 0xBB: return kEquals;
    case 0x13: return kPause;
    case 0x2D: return kInsert;
    case 0x24: return kHome;
    case 0x21: return kPageUp;
    case 0x2E: return kDelete;
    case 0x23: return kEnd;
    case 0x22: return kPageDown;
    case 0x27: return kRight;
    case 0x25: return kLeft;
    case 0x28: return kDown;
    case 0x26: return kUp;
    case 0x11: case 0xA2: case 0xA3: return kLCtrl;
    case 0x10: case 0xA0: case 0xA1: return kLShift;
    case 0x12: case 0xA4: case 0xA5: return kLAlt;
    default: return 0;
  }
}

/// Keys the overlay swallows while the game has control (so Furcadia never sees them): everything the game can use.
inline bool is_locked_key(unsigned vk) { return scancode_for_vk(vk) != 0; }

/// Virtual keys polled every tick.
inline const std::vector<unsigned>& polled_keys() {
  static const std::vector<unsigned> v = [] {
    std::vector<unsigned> k;
    for (unsigned c = 'A'; c <= 'Z'; ++c) k.push_back(c);
    for (unsigned c = '0'; c <= '9'; ++c) k.push_back(c);
    for (unsigned c = 0x70; c <= 0x7B; ++c) k.push_back(c);
    for (unsigned c : {0x0Du, 0x1Bu, 0x08u, 0x09u, 0x20u, 0xBDu, 0xBBu, 0x13u, 0x2Du, 0x24u, 0x21u, 0x2Eu, 0x23u, 0x22u, 0x27u, 0x25u, 0x28u, 0x26u, 0xA2u, 0xA3u, 0xA0u, 0xA1u, 0xA4u, 0xA5u}) k.push_back(c);
    return k;
  }();
  return v;
}

/// The SDL scancodes that should be held, given which virtual keys are physically down. `down(vk)` reports a key. With `wasd`, W/S walk, A/D
/// strafe (Wolfenstein strafes while Alt is held) and Q/E turn; without it the stock arrow/Ctrl/Alt/Shift/Space keys are used.
template <typename DownFn>
std::vector<int> held_scancodes(DownFn down, bool wasd) {
  std::vector<int> out;
  auto add = [&](int sc) { for (int s : out) if (s == sc) return; out.push_back(sc); };
  for (unsigned vk : polled_keys()) {
    if (!down(vk)) continue;
    if (wasd) {
      if (vk == 'W') { add(kUp); continue; }
      if (vk == 'S') { add(kDown); continue; }
      if (vk == 'A') { add(kLAlt); add(kLeft); continue; }
      if (vk == 'D') { add(kLAlt); add(kRight); continue; }
      if (vk == 'Q') { add(kLeft); continue; }
      if (vk == 'E') { add(kRight); continue; }
    }
    if (const int sc = scancode_for_vk(vk)) add(sc);
  }
  return out;
}


// ---- which games the engine can run ----
// Wolf4SDL picks the game from the data files it finds (VSWAP.<ext> and friends): .WL6 Wolfenstein 3D, .WL1 the shareware episode,
// .WL3 the three-episode release, .SOD Spear of Destiny, .SDM its demo, and .SD2/.SD3 the two Spear mission packs.
struct Game {
  const char* id;     // what the user types
  const char* ext;    // data file extension
  const char* game;   // value for the engine's --game option ("" = automatic)
  int mission;        // value for its --mission option (0 = none)
  const char* title;
};
inline const std::vector<Game>& games() {
  static const std::vector<Game> v = {
      {"wl6", "wl6", "wl6", 0, "Wolfenstein 3D"},
      {"sod", "sod", "sod", 0, "Spear of Destiny"},
      {"sd2", "sd2", "sod", 2, "Spear of Destiny - Mission 2: Return to Danger"},
      {"sd3", "sd3", "sod", 3, "Spear of Destiny - Mission 3: Ultimate Challenge"},
      {"sd1", "sd1", "sod", 1, "Spear of Destiny - Mission 1 (mission pack files)"},
      {"wl3", "wl3", "wl3", 0, "Wolfenstein 3D (three-episode release)"},
      {"wl1", "wl1", "wl1", 0, "Wolfenstein 3D (shareware episode)"},
      {"sdm", "sdm", "sdm", 0, "Spear of Destiny (demo)"},
  };
  return v;
}
inline std::string lower_str(std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
/// The game a typed name means: an id from the table, or a friendly alias ("wolf", "spear", "shareware", "demo", "mission2"...). nullptr if unknown.
inline const Game* find_game(const std::string& name) {
  std::string n = lower_str(name);
  if (n == "wolf" || n == "wolf3d" || n == "wolfenstein") n = "wl6";
  else if (n == "spear" || n == "sod") n = "sod";
  else if (n == "shareware" || n == "episode1") n = "wl1";
  else if (n == "demo" || n == "speardemo") n = "sdm";
  else if (n == "mission1") n = "sd1";
  else if (n == "mission2" || n == "danger" || n == "returntodanger") n = "sd2";
  else if (n == "mission3" || n == "ultimate" || n == "ultimatechallenge") n = "sd3";
  for (const auto& g : games()) if (n == g.id) return &g;
  return nullptr;
}
/// True when `dir` holds the data files of this game (VSWAP.<ext>, in any letter case).
inline bool has_game_files(const std::string& dir, const Game& g) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) return false;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    if (!e.is_regular_file(ec)) continue;
    if (lower_str(e.path().filename().string()) == std::string("vswap.") + g.ext) return true;
  }
  return false;
}
/// The games whose files are in `dir`, in the order the engine prefers them.
inline std::vector<const Game*> installed_games(const std::string& dir) {
  std::vector<const Game*> out;
  for (const auto& g : games()) if (has_game_files(dir, g)) out.push_back(&g);
  return out;
}

}  // namespace mapview::wolf
