#pragma once
// Libretro front end for the Furetro: the pure logic (no Windows headers) so it is tested natively - pixel conversion, the
// keyboard/gamepad -> joypad mapping, ROM/core file-type matching, box-art lookup and the ROM browser's grid layout.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace mapview::retro {

/// Entries of a folder, never throwing: folders that cannot be read (permissions, junctions, a drive that went away) simply list as empty / stop early.
inline std::vector<std::filesystem::directory_entry> safe_list(const std::filesystem::path& d, std::size_t cap = 5000) {
  std::vector<std::filesystem::directory_entry> v;
  std::error_code ec;
  std::filesystem::directory_iterator it(d, std::filesystem::directory_options::skip_permission_denied, ec), end;
  while (!ec && it != end && v.size() < cap) {
    v.push_back(*it);
    it.increment(ec);
  }
  return v;
}

// ---- libretro constants we use ----
enum PixelFormat : int { kFmt0RGB1555 = 0, kFmtXRGB8888 = 1, kFmtRGB565 = 2 };
enum JoypadId : unsigned { kB = 0, kY = 1, kSelect = 2, kStart = 3, kUp = 4, kDown = 5, kLeft = 6, kRight = 7, kA = 8, kX = 9, kL = 10, kR = 11, kL2 = 12, kR2 = 13, kL3 = 14, kR3 = 15 };

inline std::uint32_t fold_case_char(unsigned char c) { return (c >= 'A' && c <= 'Z') ? static_cast<std::uint32_t>(c + 32) : c; }
inline std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(fold_case_char(static_cast<unsigned char>(c)));
  return s;
}

/// Converts one scan line of `fmt` pixels to 0xAARRGGBB (alpha forced opaque).
inline void convert_row(const void* src, int fmt, int w, std::uint32_t* dst) {
  if (fmt == kFmtXRGB8888) {
    const auto* p = static_cast<const std::uint32_t*>(src);
    for (int x = 0; x < w; ++x) dst[x] = 0xFF000000u | (p[x] & 0x00FFFFFFu);
  } else if (fmt == kFmtRGB565) {
    const auto* p = static_cast<const std::uint16_t*>(src);
    for (int x = 0; x < w; ++x) {
      const std::uint32_t v = p[x];
      const std::uint32_t r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
      dst[x] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
    }
  } else {
    const auto* p = static_cast<const std::uint16_t*>(src);
    for (int x = 0; x < w; ++x) {
      const std::uint32_t v = p[x];
      const std::uint32_t r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31;
      dst[x] = 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
    }
  }
}

/// Converts a whole frame (pitch in bytes). Returns false for a nonsense size.
inline bool convert_frame(const void* src, int fmt, int w, int h, std::size_t pitch, std::vector<std::uint32_t>& out) {
  if (!src || w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
  out.resize(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  for (int y = 0; y < h; ++y) convert_row(static_cast<const unsigned char*>(src) + static_cast<std::size_t>(y) * pitch, fmt, w, out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w));
  return true;
}

/// Size the picture is drawn at inside a box, keeping `aspect` (<=0: the pixel shape).
inline void fit(int box_w, int box_h, int w, int h, double aspect, int& out_w, int& out_h) {
  if (aspect <= 0.01) aspect = h > 0 ? static_cast<double>(w) / h : 1.0;
  out_w = box_w;
  out_h = static_cast<int>(box_w / aspect);
  if (out_h > box_h) { out_h = box_h; out_w = static_cast<int>(box_h * aspect); }
  out_w = std::max(1, out_w);
  out_h = std::max(1, out_h);
}

// ---- keyboard / gamepad -> joypad ----
struct KeyBind { unsigned vk; JoypadId id; };
/// Default keyboard layout: arrows = d-pad, Z/X = B/A, A/S = Y/X, Q/W = L/R, Enter = Start, Backspace/Right Shift = Select.
inline const std::vector<KeyBind>& default_binds() {
  static const std::vector<KeyBind> b = {
      {0x26, kUp},  {0x28, kDown}, {0x25, kLeft}, {0x27, kRight}, {'Z', kB}, {'X', kA}, {'A', kY}, {'S', kX}, {'Q', kL}, {'W', kR},
      {'E', kL2},   {'R', kR2},    {0x0D, kStart}, {0x08, kSelect}, {0xA1, kSelect},
  };
  return b;
}
/// Keys the overlay keeps away from Furcadia while the game has the keyboard: the bound keys plus the save/load state keys.
inline bool is_locked_key(unsigned vk) {
  if (vk == 0x74 || vk == 0x77) return true;  // F5 save state, F8 load state
  for (const auto& k : default_binds()) if (k.vk == vk) return true;
  return false;
}
/// 16-bit mask (bit = JoypadId) for the keys that are down.
template <typename DownFn>
std::uint16_t pad_from_keys(DownFn down) {
  std::uint16_t m = 0;
  for (const auto& k : default_binds()) if (down(k.vk)) m = static_cast<std::uint16_t>(m | (1u << k.id));
  return m;
}
/// XInput button flags -> joypad mask (A/B and X/Y swapped to the console layout: Xbox A = the bottom face button = libretro B).
inline std::uint16_t pad_from_xinput(unsigned buttons, int lx, int ly) {
  std::uint16_t m = 0;
  auto set = [&](bool c, JoypadId id) { if (c) m = static_cast<std::uint16_t>(m | (1u << id)); };
  set(buttons & 0x0001, kUp);  set(buttons & 0x0002, kDown);  set(buttons & 0x0004, kLeft);  set(buttons & 0x0008, kRight);
  set(buttons & 0x0010, kStart); set(buttons & 0x0020, kSelect); set(buttons & 0x0040, kL3); set(buttons & 0x0080, kR3);
  set(buttons & 0x0100, kL);   set(buttons & 0x0200, kR);
  set(buttons & 0x1000, kB);   set(buttons & 0x2000, kA);   set(buttons & 0x4000, kY);   set(buttons & 0x8000, kX);
  if (ly > 16000) m = static_cast<std::uint16_t>(m | (1u << kUp));
  if (ly < -16000) m = static_cast<std::uint16_t>(m | (1u << kDown));
  if (lx < -16000) m = static_cast<std::uint16_t>(m | (1u << kLeft));
  if (lx > 16000) m = static_cast<std::uint16_t>(m | (1u << kRight));
  return m;
}

// ---- files ----
inline std::string file_name_of(const std::string& path) {
  const auto p = path.find_last_of("/\\");
  return p == std::string::npos ? path : path.substr(p + 1);
}
inline std::string dir_of(const std::string& path) {
  const auto p = path.find_last_of("/\\");
  return p == std::string::npos ? std::string() : path.substr(0, p);
}
inline std::string extension_of(const std::string& name) {
  const std::string n = file_name_of(name);
  const auto p = n.find_last_of('.');
  return p == std::string::npos ? std::string() : lower(n.substr(p + 1));
}
inline std::string stem_of(const std::string& name) {
  const std::string n = file_name_of(name);
  const auto p = n.find_last_of('.');
  return p == std::string::npos || p == 0 ? n : n.substr(0, p);
}
/// True when `ext` (no dot) is in a libretro "nes|fds|unf" list.
inline bool ext_in_list(const std::string& list, const std::string& ext) {
  if (ext.empty()) return false;
  const std::string l = lower(list), e = lower(ext);
  std::size_t at = 0;
  while (at <= l.size()) {
    std::size_t bar = l.find('|', at);
    if (bar == std::string::npos) bar = l.size();
    if (l.compare(at, bar - at, e) == 0 && bar - at == e.size()) return true;
    at = bar + 1;
  }
  return false;
}
/// File types that are plausibly games on some console: cartridge images, disc images, archives. Anything else (text, pictures, executables, saves,
/// DLLs, documents...) is never listed in the game picker, even when a core claims it can open it.
inline bool typical_rom_ext(const std::string& ext) {
  static const char* const k =
      "nes|fds|unf|unif|sfc|smc|fig|swc|bs|gb|gbc|gba|agb|sgb|md|gen|smd|sms|gg|sg|sc|sf7|pce|sgx|n64|z64|v64|ndd|a26|a52|a78|j64|jag|col|cv|int|lnx|lyx|ws|wsc|ngp|ngc|npc|vb|vboy|32x|"
      "nds|dsi|3ds|cia|cxi|3dsx|iso|cue|chd|ccd|mds|mdf|nrg|img|gdi|cdi|cso|ciso|pbp|gcm|gcz|rvz|wbfs|wad|nsp|xci|m3u|pls|bin|rom|mx1|mx2|"
      "tap|tzx|z80|sna|d64|d71|d81|t64|prg|crt|g64|nib|tap|cdt|dsk|trd|scl|adf|adz|dms|ipf|hdf|lha|st|stx|msa|fdi|hfe|atr|xex|cas|a8|"
      "mgw|min|pkm|prc|zip|7z";
  return ext_in_list(k, ext);
}

/// Names a human sees: "Super Mario Bros. (USA) [!]" -> "Super Mario Bros."; the region/dump tags are kept in `tags`.
inline std::string pretty_title(const std::string& stem, std::string* tags = nullptr) {
  std::string t = stem;
  std::size_t cut = t.find_first_of("([");
  if (cut != std::string::npos && cut > 0) {
    if (tags) *tags = t.substr(cut);
    t = t.substr(0, cut);
  }
  while (!t.empty() && (t.back() == ' ' || t.back() == '_' || t.back() == '-')) t.pop_back();
  for (auto& c : t) if (c == '_') c = ' ';
  return t.empty() ? stem : t;
}
/// Where box art for a ROM may live (first existing wins). RetroArch thumbnail folders and plain "game.png" beside the ROM both work, in the
/// ROM's folder, its parent, and the folder's usual art sub-folders. Characters RetroArch replaces in thumbnail names (&*/:`<>?\|) are tried too.
inline std::vector<std::string> art_candidates(const std::string& rom_path) {
  std::vector<std::string> out;
  const std::string dir = dir_of(rom_path);
  const std::string stem = stem_of(rom_path);
  std::string alt = stem;
  for (auto& c : alt) if (std::string("&*/:`<>?\\|").find(c) != std::string::npos) c = '_';
  const std::string parent = dir_of(dir);
  std::vector<std::string> bases;
  auto add_base = [&](const std::string& b) { if (!b.empty()) bases.push_back(b); };
  const char* subs[] = {"", "/boxart", "/Boxart", "/Named_Boxarts", "/images", "/Images", "/art", "/media/boxart", "/media/images", "/covers", "/Covers"};
  for (const char* s : subs) add_base(dir + s);
  for (const char* s : {"/Named_Boxarts", "/boxart", "/images", "/thumbnails/Named_Boxarts"}) add_base(parent.empty() ? std::string() : parent + s);
  for (const auto& b : bases)
    for (const std::string& n : {stem, alt})
      for (const char* e : {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tga"}) {
        std::string p = b + "/" + n + e;
        if (std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
      }
  return out;
}
/// "<save dir>\<rom stem>.srm" and ".state" names for a ROM.
inline std::string save_name(const std::string& save_dir, const std::string& rom, const char* ext) { return save_dir + "\\" + stem_of(rom) + ext; }

// ---- the ROM browser's grid ----
struct Grid {
  int cols = 1, rows = 0, tile_w = 140, tile_h = 170, gap = 10, pad = 10;
  int content_h = 0;
};
/// Lays `count` tiles into a client width.
inline Grid layout(int client_w, int count, int tile_w) {
  Grid g;
  g.tile_w = std::clamp(tile_w, 80, 320);
  g.tile_h = g.tile_w * 6 / 5 + 28 + 14;  // art area (5:6), the title lines and the serial number line
  g.cols = std::max(1, (client_w - 2 * g.pad + g.gap) / (g.tile_w + g.gap));
  g.rows = count <= 0 ? 0 : (count + g.cols - 1) / g.cols;
  g.content_h = g.rows == 0 ? 0 : g.pad * 2 + g.rows * g.tile_h + (g.rows - 1) * g.gap;
  return g;
}
inline int tile_x(const Grid& g, int index) { return g.pad + (index % g.cols) * (g.tile_w + g.gap); }
inline int tile_y(const Grid& g, int index, int scroll) { return g.pad + (index / g.cols) * (g.tile_h + g.gap) - scroll; }
/// Index under (x, y), or -1.
inline int hit(const Grid& g, int count, int x, int y, int scroll) {
  const int yy = y + scroll - g.pad, xx = x - g.pad;
  if (xx < 0 || yy < 0) return -1;
  const int c = xx / (g.tile_w + g.gap), r = yy / (g.tile_h + g.gap);
  if (xx % (g.tile_w + g.gap) >= g.tile_w || yy % (g.tile_h + g.gap) >= g.tile_h) return -1;
  if (c >= g.cols) return -1;
  const int i = r * g.cols + c;
  return i >= 0 && i < count ? i : -1;
}
inline int clamp_scroll(const Grid& g, int client_h, int scroll) { return std::clamp(scroll, 0, std::max(0, g.content_h - client_h)); }
/// Scroll position that keeps tile `index` visible.
inline int scroll_to(const Grid& g, int client_h, int index, int scroll) {
  const int top = g.pad + (index / g.cols) * (g.tile_h + g.gap);
  if (top < scroll) return top - g.pad;
  if (top + g.tile_h > scroll + client_h) return top + g.tile_h - client_h + g.pad;
  return scroll;
}
/// Keyboard navigation: returns the new index for an arrow/Home/End/Page key.
inline int navigate(const Grid& g, int count, int index, int vk, int rows_per_page) {
  if (count <= 0) return -1;
  if (index < 0) return 0;
  switch (vk) {
    case 0x25: return std::max(0, index - 1);
    case 0x27: return std::min(count - 1, index + 1);
    case 0x26: return index - g.cols >= 0 ? index - g.cols : index;
    case 0x28: return index + g.cols < count ? index + g.cols : (index / g.cols < (count - 1) / g.cols ? count - 1 : index);
    case 0x24: return 0;
    case 0x23: return count - 1;
    case 0x21: return std::max(0, index - g.cols * std::max(1, rows_per_page));
    case 0x22: return std::min(count - 1, index + g.cols * std::max(1, rows_per_page));
    default: return index;
  }
}

/// Case-insensitive "all words appear" filter for the browser's search box.
inline bool matches_filter(const std::string& name, const std::string& filter) {
  if (filter.empty()) return true;
  const std::string n = lower(name);
  std::size_t at = 0;
  const std::string f = lower(filter);
  while (at < f.size()) {
    while (at < f.size() && f[at] == ' ') ++at;
    std::size_t e = f.find(' ', at);
    if (e == std::string::npos) e = f.size();
    if (e > at && n.find(f.substr(at, e - at)) == std::string::npos) return false;
    at = e;
  }
  return true;
}

// ---- remappable controls ----
/// Keyboard keys (any number) and one XInput button per joypad button.
constexpr int kBindCount = 17;  // 0..15 are libretro joypad buttons, 16 is the emulator's own Turbo (fast-forward)
constexpr int kTurbo = 16;
struct Binds {
  std::vector<unsigned> keys[kBindCount];
  unsigned pad[kBindCount] = {};  // XInput button flag; 0 = none
};
inline Binds default_binding() {
  Binds b;
  for (const auto& k : default_binds()) b.keys[k.id].push_back(k.vk);
  b.keys[kTurbo].push_back(0x20);  // Space
  b.pad[kUp] = 0x0001; b.pad[kDown] = 0x0002; b.pad[kLeft] = 0x0004; b.pad[kRight] = 0x0008; b.pad[kStart] = 0x0010; b.pad[kSelect] = 0x0020;
  b.pad[kL3] = 0x0040; b.pad[kR3] = 0x0080; b.pad[kL] = 0x0100; b.pad[kR] = 0x0200; b.pad[kB] = 0x1000; b.pad[kA] = 0x2000; b.pad[kY] = 0x4000; b.pad[kX] = 0x8000;
  return b;
}
inline const char* button_name(int id) {
  static const char* const n[kBindCount] = {"B", "Y", "Select", "Start", "Up", "Down", "Left", "Right", "A", "X", "L", "R", "L2", "R2", "L3", "R3", "Turbo"};
  return id >= 0 && id < kBindCount ? n[id] : "?";
}
inline std::string pad_button_name(unsigned flag) {
  switch (flag) {
    case 0x0001: return "D-pad up";   case 0x0002: return "D-pad down"; case 0x0004: return "D-pad left"; case 0x0008: return "D-pad right";
    case 0x0010: return "Start";      case 0x0020: return "Back";       case 0x0040: return "Left stick click"; case 0x0080: return "Right stick click";
    case 0x0100: return "LB";         case 0x0200: return "RB";         case 0x1000: return "A"; case 0x2000: return "B"; case 0x4000: return "X"; case 0x8000: return "Y";
    default: return flag ? "?" : "";
  }
}
inline bool is_locked_key(unsigned vk, const Binds& b) {
  if (vk == 0x74 || vk == 0x77) return true;
  for (const auto& v : b.keys) for (unsigned k : v) if (k == vk) return true;
  return false;
}
template <typename DownFn>
std::uint16_t pad_from_keys(const Binds& b, DownFn down) {
  std::uint16_t m = 0;
  for (unsigned id = 0; id < 16; ++id)
    for (unsigned k : b.keys[id]) if (down(k)) { m = static_cast<std::uint16_t>(m | (1u << id)); break; }
  return m;
}
/// Gamepad -> joypad mask with the user's button map; the left stick always also drives the d-pad.
inline std::uint16_t pad_from_pad(const Binds& b, unsigned buttons, int lx, int ly) {
  std::uint16_t m = 0;
  for (unsigned id = 0; id < 16; ++id) if (b.pad[id] && (buttons & b.pad[id])) m = static_cast<std::uint16_t>(m | (1u << id));
  if (ly > 16000) m = static_cast<std::uint16_t>(m | (1u << kUp));
  if (ly < -16000) m = static_cast<std::uint16_t>(m | (1u << kDown));
  if (lx < -16000) m = static_cast<std::uint16_t>(m | (1u << kLeft));
  if (lx > 16000) m = static_cast<std::uint16_t>(m | (1u << kRight));
  return m;
}
/// Is the Turbo key (or gamepad button) held? `down` tests a virtual key.
template <typename DownFn>
bool turbo_held(const Binds& b, DownFn down, unsigned padbuttons) {
  for (unsigned k : b.keys[kTurbo]) if (down(k)) return true;
  return b.pad[kTurbo] && (padbuttons & b.pad[kTurbo]);
}
/// "vk,vk|padflag" for one button (settings file), and back. A missing part means "none"; false for junk.
inline std::string bind_to_string(const Binds& b, int id) {
  std::string o;
  for (unsigned k : b.keys[id]) { if (!o.empty()) o += ','; o += std::to_string(k); }
  return o + "|" + std::to_string(b.pad[id]);
}
inline bool bind_from_string(Binds& b, int id, const std::string& v) {
  if (id < 0 || id >= kBindCount) return false;
  const auto bar = v.find('|');
  if (bar == std::string::npos) return false;
  std::vector<unsigned> keys;
  std::size_t at = 0;
  const std::string ks = v.substr(0, bar);
  while (at < ks.size()) {
    std::size_t c = ks.find(',', at);
    if (c == std::string::npos) c = ks.size();
    const std::string t = ks.substr(at, c - at);
    if (t.empty() || t.find_first_not_of("0123456789") != std::string::npos || t.size() > 3) return false;
    const unsigned k = static_cast<unsigned>(std::stoul(t));
    if (k < 1 || k > 254) return false;
    keys.push_back(k);
    at = c + 1;
  }
  const std::string ps = v.substr(bar + 1);
  if (ps.empty() || ps.size() > 6 || ps.find_first_not_of("0123456789") != std::string::npos) return false;
  b.keys[id] = keys;
  b.pad[id] = static_cast<unsigned>(std::stoul(ps));
  return true;
}

// ---- core options ----
struct Option {
  std::string key, desc, info, category;
  std::vector<std::string> values, labels;
  std::string def, cur;
  bool visible = true;
  [[nodiscard]] std::string label_of(const std::string& value) const {
    for (std::size_t i = 0; i < values.size(); ++i) if (values[i] == value) return i < labels.size() && !labels[i].empty() ? labels[i] : value;
    return value;
  }
  [[nodiscard]] bool has_value(const std::string& v) const { return std::find(values.begin(), values.end(), v) != values.end(); }
};
/// Old-style option: "Description; first|second|third" (the first value is the default). False if it does not parse.
inline bool parse_variable(const std::string& key, const std::string& text, Option& o) {
  const auto semi = text.find("; ");
  if (key.empty() || semi == std::string::npos) return false;
  o = Option{};
  o.key = key;
  o.desc = text.substr(0, semi);
  std::size_t at = semi + 2;
  while (at <= text.size()) {
    std::size_t bar = text.find('|', at);
    if (bar == std::string::npos) bar = text.size();
    o.values.push_back(text.substr(at, bar - at));
    at = bar + 1;
  }
  o.labels = o.values;
  if (o.values.empty() || o.values[0].empty()) return false;
  o.def = o.cur = o.values[0];
  return true;
}
/// "key=value" lines: the options the user changed (defaults are not stored).
inline std::string options_serialize(const std::vector<std::pair<std::string, std::string>>& v) {
  std::string o;
  for (const auto& kv : v) o += kv.first + "=" + kv.second + "\n";
  return o;
}
inline std::vector<std::pair<std::string, std::string>> options_parse(const std::string& text) {
  std::vector<std::pair<std::string, std::string>> out;
  std::size_t at = 0;
  while (at < text.size()) {
    std::size_t e = text.find('\n', at);
    if (e == std::string::npos) e = text.size();
    std::string line = text.substr(at, e - at);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto eq = line.find('=');
    if (eq != std::string::npos && eq > 0) out.emplace_back(line.substr(0, eq), line.substr(eq + 1));
    at = e + 1;
  }
  return out;
}

// ---- firmware (BIOS) and save files ----
/// Firmware file names cores commonly ask for in the "system" folder (lower case).
inline bool is_firmware_name(const std::string& file_name) {
  static const char* const names[] = {
      // PlayStation
      "scph1000.bin", "scph1001.bin", "scph1002.bin", "scph3000.bin", "scph3500.bin", "scph5000.bin", "scph5500.bin", "scph5501.bin", "scph5502.bin", "scph5503.bin",
      "scph5552.bin", "scph7000.bin", "scph7001.bin", "scph7002.bin", "scph7003.bin", "scph7500.bin", "scph7501.bin", "scph7502.bin", "scph9000.bin", "scph9001.bin",
      "scph9002.bin", "scph100.bin", "scph101.bin", "scph102.bin", "psxonpsp660.bin", "ps1_rom.bin",
      // Game Boy / GBA / DS
      "gba_bios.bin", "gb_bios.bin", "gbc_bios.bin", "sgb_bios.bin", "sgb2_bios.bin", "cgb_bios.bin", "dmg_boot.bin", "cgb_boot.bin", "agb_boot.bin", "bios7.bin", "bios9.bin",
      "firmware.bin", "biosnds7.rom", "biosnds9.rom", "dsi_bios7.bin", "dsi_bios9.bin", "dsi_firmware.bin", "dsi_nand.bin",
      // Sega
      "sega_101.bin", "mpr-17933.bin", "saturn_bios.bin", "bios_cd_u.bin", "bios_cd_e.bin", "bios_cd_j.bin", "dc_boot.bin", "dc_flash.bin",
      // PC Engine CD, Famicom Disk System, Lynx, Atari, 3DO, MSX, Neo Geo
      "syscard3.pce", "syscard2.pce", "syscard1.pce", "gexpress.pce", "disksys.rom", "lynxboot.img", "5200.rom", "7800 bios (u).rom", "7800 bios (e).rom",
      "panafz1.bin", "panafz10.bin", "goldstar.bin", "msx.rom", "msx2.rom", "msx2ext.rom", "msx2p.rom", "msx2pext.rom", "neogeo.zip"};
  const std::string l = lower(file_name);
  for (const char* n : names) if (l == n) return true;
  return false;
}
inline bool is_firmware_folder(const std::string& name) {
  const std::string l = lower(name);
  return l == "bios" || l == "system" || l == "firmware" || l == "bioses";
}
/// Makes firmware findable: cores look only in the system folder, so known firmware files (and whole bios/system/firmware sub-folders) found in the
/// folders you keep your cores and games in are copied there. Existing files of the same size are left alone. Returns how many files were copied.
/// The folder to hand cores as their system folder: PCSX2-based cores add "/pcsx2/bios" (and "/pcsx2/cheats") to it themselves, so a folder that was picked as
/// "...\\system\\pcsx2\\bios" (or "...\\system\\pcsx2") means "...\\system".
inline std::string system_root(std::string d) {
  for (auto& c : d) if (c == '/') c = '\\';
  while (d.size() > 3 && d.back() == '\\') d.pop_back();
  for (const char* suf : {"\\pcsx2\\bios", "\\pcsx2"}) {
    const std::string sf = suf;
    if (d.size() > sf.size() && lower(d.substr(d.size() - sf.size())) == sf) { d.resize(d.size() - sf.size()); break; }
  }
  return d;
}
inline int stage_firmware(const std::vector<std::string>& search_dirs, const std::string& system_dir) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::create_directories(system_dir, ec);
  int copied = 0;
  auto copy_one = [&](const fs::path& from) {
    std::error_code e;
    const fs::path to = fs::path(system_dir) / from.filename();
    if (fs::exists(to, e) && fs::file_size(to, e) == fs::file_size(from, e)) return;
    if (fs::copy_file(from, to, fs::copy_options::overwrite_existing, e) && !e) ++copied;
  };
  std::vector<std::string> done;
  for (const std::string& d : search_dirs) {
    if (d.empty() || std::find(done.begin(), done.end(), lower(d)) != done.end()) continue;
    done.push_back(lower(d));
    std::error_code e;
    if (!fs::is_directory(d, e)) continue;
    if (lower(fs::weakly_canonical(d, e).string()) == lower(fs::weakly_canonical(system_dir, e).string())) continue;
    for (const auto& it : safe_list(d)) {
      std::error_code e2;
      const std::string n = it.path().filename().string();
      if (it.is_regular_file(e2)) { if (is_firmware_name(n)) copy_one(it.path()); }
      else if (it.is_directory(e2) && is_firmware_folder(n)) {
        int budget = 300;
        for (const auto& f : safe_list(it.path())) if (f.is_regular_file(e2) && budget-- > 0 && fs::file_size(f.path(), e2) < (64u << 20)) copy_one(f.path());
      }
    }
  }
  return copied;
}
inline std::uint64_t hash_bytes(const void* p, std::size_t n) {
  std::uint64_t h = 1469598103934665603ull;
  const auto* b = static_cast<const unsigned char*>(p);
  for (std::size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
  return h;
}
/// Save-state file: "FRST", version, core-name hash, payload size, payload checksum, then the payload. A damaged file or one from another core is refused.
inline std::string state_wrap(const std::vector<char>& payload, const std::string& core) {
  std::string out("FRST", 4);
  auto put = [&](std::uint64_t v) { for (int i = 0; i < 8; ++i) out.push_back(static_cast<char>((v >> (8 * i)) & 0xFF)); };
  put(1); put(hash_bytes(core.data(), core.size())); put(payload.size()); put(hash_bytes(payload.data(), payload.size()));
  out.append(payload.data(), payload.size());
  return out;
}
inline bool state_unwrap(const std::string& file, const std::string& core, std::string& payload, std::string& why) {
  if (file.size() < 4 + 32 || file.compare(0, 4, "FRST") != 0) { why = "it was not written by this front end (an older or damaged file)"; return false; }
  auto get = [&](std::size_t o) { std::uint64_t v = 0; for (int i = 7; i >= 0; --i) v = (v << 8) | static_cast<unsigned char>(file[4 + o + static_cast<std::size_t>(i)]); return v; };
  if (get(0) != 1) { why = "unknown state file version"; return false; }
  if (get(8) != hash_bytes(core.data(), core.size())) { why = "it was saved by a different core"; return false; }
  const std::uint64_t n = get(16);
  if (n != file.size() - 36) { why = "the file is truncated (" + std::to_string(file.size() - 36) + " of " + std::to_string(n) + " bytes)"; return false; }
  payload.assign(file, 36, std::string::npos);
  if (hash_bytes(payload.data(), payload.size()) != get(24)) { why = "the file is damaged (checksum mismatch)"; return false; }
  return true;
}
// ---- which system is a game for? ----
// File extensions alone are ambiguous (.bin is an Atari 5200 cartridge and a PlayStation disc), so the game's own data is read where possible
// (the disc's system area), then the folder/file name, and a core must belong to that system to be offered.
struct SystemDef { const char* id; const char* label; const char* tokens; const char* cores; };  // '|'-separated lists, lower case
inline const std::vector<SystemDef>& system_defs() {
  static const std::vector<SystemDef> d = {
      {"ps2", "PlayStation 2", "ps2|playstation 2|playstation2", "pcsx2|lrps2|play!|ps2"},
      {"gc", "GameCube / Wii", "gamecube|game cube|wii|ngc", "dolphin"},
      {"psp", "PSP", "psp|playstation portable", "ppsspp"},
      {"psx", "PlayStation", "psx|ps1|psone|playstation|scph|slus|sles|sces|slps|sips", "psx|pcsx|swanstation|duckstation|playstation"},
      {"pcfx", "PC-FX", "pc-fx|pcfx|pc fx", "pc-fx|pcfx"},
      {"saturn", "Sega Saturn", "saturn|sega saturn", "saturn|yabause|kronos|yabasanshiro"},
      {"segacd", "Sega CD", "sega cd|segacd|mega cd|megacd|mega-cd", "genesis plus|picodrive|segacd"},
      {"pcecd", "PC Engine CD", "pc engine cd|pce cd|pce-cd|pcecd|turbografx-cd|turbografx cd|tg-cd|tgcd", "pce|pc engine|supergrafx|turbografx"},
      {"pce", "PC Engine", "pc engine|pce|turbografx|tg16|supergrafx", "pce|pc engine|supergrafx|turbografx"},
      {"3do", "3DO", "3do", "opera|3do"},
      {"dc", "Dreamcast", "dreamcast|dc", "flycast|redream"},
      {"a5200", "Atari 5200", "atari 5200|a5200|5200", "a5200|atari800"},
      {"a2600", "Atari 2600", "atari 2600|a2600|2600", "stella"},
      {"a7800", "Atari 7800", "atari 7800|a7800|7800", "prosystem"},
      {"nes", "NES", "nes|famicom|nintendo entertainment system", "nestopia|fceumm|mesen|quicknes|nes"},
      {"snes", "SNES", "snes|super nintendo|super famicom|sfc", "snes|bsnes|mesen-s|higan"},
      {"gba", "Game Boy Advance", "gba|game boy advance|gameboy advance", "mgba|vba|gpsp|vbam"},
      {"gbc", "Game Boy Color", "gbc|game boy color|gameboy color", "gambatte|sameboy|gearboy|tgbdual|mgba|gb"},
      {"gb", "Game Boy", "gb|game boy|gameboy|dmg", "gambatte|sameboy|gearboy|tgbdual|mgba|gb"},
      {"gen", "Mega Drive / Genesis", "genesis|mega drive|megadrive|md", "genesis plus|picodrive|blastem"},
      {"sms", "Master System", "master system|sms|mark iii", "genesis plus|picodrive|smsplus|gearsystem"},
      {"gg", "Game Gear", "game gear|gamegear|gg", "genesis plus|picodrive|smsplus|gearsystem"},
      {"32x", "Sega 32X", "32x", "picodrive"},
      {"vb", "Virtual Boy", "virtual boy|virtualboy|vb", "vb|virtual"},
      {"lynx", "Atari Lynx", "lynx", "handy|lynx"},
      {"ws", "WonderSwan", "wonderswan|wonder swan|ws|wsc", "cygne|swan"},
      {"ngp", "Neo Geo Pocket", "neo geo pocket|ngp|ngpc", "ngp|race|neopop"},
      {"col", "ColecoVision", "colecovision|coleco", "bluemsx|gearcoleco|coleco"},
      {"n64", "Nintendo 64", "n64|nintendo 64", "mupen|parallel|n64"},
      {"neogeo", "Neo Geo", "neo geo|neogeo|neo-geo", "fbneo|fbalpha|geolith|mame"},
  };
  return d;
}
inline const SystemDef* system_def(const std::string& id) {
  for (const auto& d : system_defs()) if (id == d.id) return &d;
  return nullptr;
}
inline std::string system_label(const std::string& id) { const SystemDef* d = system_def(id); return d ? d->label : id; }
inline bool list_has_word(const std::string& text, const std::string& word) {
  std::size_t p = 0;
  auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
  while ((p = text.find(word, p)) != std::string::npos) {
    const bool l = p == 0 || !alnum(text[p - 1]);
    const bool r = p + word.size() >= text.size() || !alnum(text[p + word.size()]);
    if (l && r) return true;
    p += 1;
  }
  return false;
}
/// The system named by a folder or file name ("Roms/PSX/...", "SCPH-5501"), or "" when there is no clue.
inline std::string system_from_text(const std::string& text_in) {
  const std::string t = lower(text_in);
  for (const auto& d : system_defs()) {
    std::string toks = d.tokens;
    std::size_t a = 0;
    while (a <= toks.size()) {
      std::size_t b = toks.find('|', a);
      if (b == std::string::npos) b = toks.size();
      if (b > a && list_has_word(t, toks.substr(a, b - a))) return d.id;
      a = b + 1;
    }
  }
  return {};
}
/// The folder names (two levels) and file name of a game, as one string for system_from_text.
inline std::string hint_text(const std::string& path) {
  const std::string d1 = dir_of(path);
  return file_name_of(dir_of(d1)) + "/" + file_name_of(d1) + "/" + stem_of(file_name_of(path));
}
/// The system a disc image belongs to, from the start of its data (needs about 48 KB), or "".
inline std::string system_from_disc(const char* buf, std::size_t n) {
  const std::string_view v(buf, n);
  auto has = [&](std::string_view m) { return v.find(m) != std::string_view::npos; };
  if (has("PC-FX:Hu_CD-ROM")) return "pcfx";
  if (has("PC Engine CD-ROM SYSTEM")) return "pcecd";
  if (has("SEGA SEGAKATANA")) return "dc";
  if (has("SEGA SEGASATURN")) return "saturn";
  if (has("SEGADISCSYSTEM") || has("SEGA MEGA DRIVE") || has("SEGA GENESIS")) return n > 60000 ? "segacd" : std::string();
  if (n > 0x20 && static_cast<unsigned char>(buf[0x1C]) == 0xC2 && static_cast<unsigned char>(buf[0x1D]) == 0x33 && static_cast<unsigned char>(buf[0x1E]) == 0x9F && static_cast<unsigned char>(buf[0x1F]) == 0x3D) return "gc";
  if (n > 0x20 && static_cast<unsigned char>(buf[0x18]) == 0x5D && static_cast<unsigned char>(buf[0x19]) == 0x1C && static_cast<unsigned char>(buf[0x1A]) == 0x9E && static_cast<unsigned char>(buf[0x1B]) == 0xA3) return "gc";
  if (has("BOOT2")) return "ps2";
  if (has("PSP_GAME")) return "psp";
  if (has("PLAYSTATION")) return "psx";
  return {};
}
/// What kind of disc a CHD file holds: "dvd" (a DVD image - PlayStation 2 and the like), "cd", or "" if unknown. Reads the version-5 header and the first metadata tag.
inline std::string chd_kind(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  unsigned char h[0x38];
  if (!f || !f.read(reinterpret_cast<char*>(h), sizeof h) || std::string(reinterpret_cast<char*>(h), 8) != "MComprHD") return {};
  const std::uint32_t ver = (static_cast<std::uint32_t>(h[12]) << 24) | (static_cast<std::uint32_t>(h[13]) << 16) | (static_cast<std::uint32_t>(h[14]) << 8) | h[15];
  if (ver != 5) return {};
  std::uint64_t meta = 0;
  for (int i = 0; i < 8; ++i) meta = (meta << 8) | h[0x30 + i];
  if (!meta || meta > (1ull << 40)) return {};
  // walk the metadata entries: [tag 4][flags+length 4][next offset 8][data]
  for (int n = 0; n < 16 && meta; ++n) {
    unsigned char e[16];
    f.clear();
    f.seekg(static_cast<std::streamoff>(meta));
    if (!f.read(reinterpret_cast<char*>(e), 16)) return {};
    const std::string tag(reinterpret_cast<char*>(e), 4);
    if (tag == "DVD ") return "dvd";
    if (tag == "CHT2" || tag == "CHTR" || tag == "CHGD" || tag == "CHGT") return "cd";
    std::uint64_t next = 0;
    for (int i = 0; i < 8; ++i) next = (next << 8) | e[8 + i];
    meta = next;
  }
  return {};
}
/// Disc-image files that belong to one game share a name (Game.cue + Game.bin, Game.ccd + Game.img + Game.sub). Which one to list: the lower rank wins; -1 = not a disc file.
inline int disc_rank(const std::string& ext_in) {
  const std::string e = lower(ext_in);
  if (e == "m3u") return 0;
  if (e == "cue" || e == "gdi") return 1;
  if (e == "chd") return 2;
  if (e == "pbp") return 3;
  if (e == "iso") return 4;
  if (e == "ccd") return 5;
  if (e == "mds" || e == "mdf") return 6;
  if (e == "img" || e == "bin") return 7;
  if (e == "sub") return 8;
  return -1;
}
inline bool core_matches_system(const std::string& core_name, const std::string& sys) {
  const SystemDef* d = system_def(sys);
  if (!d) return true;
  const std::string n = lower(core_name);
  std::string ks = d->cores;
  std::size_t a = 0;
  while (a <= ks.size()) {
    std::size_t b = ks.find('|', a);
    if (b == std::string::npos) b = ks.size();
    if (b > a && n.find(ks.substr(a, b - a)) != std::string::npos) return true;
    a = b + 1;
  }
  return false;
}
inline bool is_disc_core(const std::string& core_name) {
  for (const char* s : {"psx", "saturn", "segacd", "pcecd", "pcfx", "3do", "dc", "ps2"}) if (core_matches_system(core_name, s) && std::string(s) != "pce") return true;
  return false;
}
inline bool is_ambiguous_ext(const std::string& ext) { const std::string e = lower(ext); return e == "bin" || e == "img" || e == "iso" || e == "cue" || e == "chd" || e == "mdf" || e == "zip" || e == "7z"; }
/// How well a core suits a game: -1 = must not be offered, otherwise higher is better. `disc_sized`: the file is too big to be a cartridge.
inline int rank_core(const std::string& core_name, const std::string& core_exts, const std::string& ext, const std::string& sys, bool disc_sized) {
  if (!ext_in_list(core_exts, ext)) return -1;
  int s = 10;
  if (!sys.empty()) {
    if (!core_matches_system(core_name, sys)) return -1;
    return s + 100;
  }
  const std::string e = lower(ext);
  const bool disc_ext = e == "cue" || e == "chd" || e == "iso" || e == "m3u" || e == "pbp" || e == "mdf";
  if (disc_sized && (disc_ext || e == "bin" || e == "img")) return is_disc_core(core_name) ? s + 50 : -1;
  if (disc_ext && is_disc_core(core_name)) s += 20;
  return s;
}
/// File names a .cue or .m3u sheet refers to (lower case, no folders).
inline std::vector<std::string> sheet_refs(const std::string& text) {
  std::vector<std::string> out;
  std::size_t p = 0;
  while (p < text.size()) {
    std::size_t e = text.find('\n', p);
    if (e == std::string::npos) e = text.size();
    std::string line = text.substr(p, e - p);
    p = e + 1;
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    line.erase(0, line.find_first_not_of(" \t"));
    const std::string l = lower(line);
    if (l.compare(0, 4, "file") == 0) {
      const std::size_t a = line.find('"'), b = line.rfind('"');
      if (a != std::string::npos && b > a) out.push_back(lower(file_name_of(line.substr(a + 1, b - a - 1))));
    } else if (!line.empty() && line[0] != '#') {
      const std::string w = l.substr(0, l.find(' '));
      static const char* const kw[] = {"track", "index", "pregap", "postgap", "rem", "performer", "title", "songwriter", "flags", "catalog", "isrc", "cdtextfile"};
      bool k = false;
      for (const char* x : kw) if (w == x) k = true;
      if (!k) out.push_back(lower(file_name_of(line)));
    }
  }
  return out;
}

// ---- finding the cores, games and BIOS folders ----
/// True if the file is a 32-bit (x86) Windows DLL/EXE (Furcadia is 32-bit, so only these cores can be loaded).
/// PE machine type of a DLL/EXE: 0x14C (32-bit x86), 0x8664 (x64), 0 if it is not a PE file.
inline unsigned pe_machine(const std::filesystem::path& f) {
  std::ifstream in(f, std::ios::binary);
  char h[64];
  if (!in || !in.read(h, 64) || h[0] != 'M' || h[1] != 'Z') return 0;
  const std::uint32_t off = static_cast<std::uint32_t>(static_cast<unsigned char>(h[60])) | (static_cast<std::uint32_t>(static_cast<unsigned char>(h[61])) << 8) |
                            (static_cast<std::uint32_t>(static_cast<unsigned char>(h[62])) << 16) | (static_cast<std::uint32_t>(static_cast<unsigned char>(h[63])) << 24);
  char pe[6];
  if (off > (1u << 20)) return 0;
  in.seekg(off);
  if (!in.read(pe, 6) || pe[0] != 'P' || pe[1] != 'E') return 0;
  return static_cast<unsigned>(static_cast<unsigned char>(pe[4])) | (static_cast<unsigned>(static_cast<unsigned char>(pe[5])) << 8);
}
inline bool is_x64_pe(const std::filesystem::path& f) { return pe_machine(f) == 0x8664; }
/// Whether 64-bit cores can be used (the 64-bit helper program is installed). Set by the module at start-up.
inline bool& x64_cores_enabled() { static bool on = false; return on; }
/// Path of furetro-helper64.exe (empty = no helper), and whether this process IS the helper (it must run 64-bit cores itself, never start another helper).
inline std::string& helper_path() { static std::string p; return p; }
inline bool& in_helper() { static bool b = false; return b; }
inline bool is_x86_pe(const std::filesystem::path& f) {
  std::ifstream in(f, std::ios::binary);
  char h[64];
  if (!in || !in.read(h, 64) || h[0] != 'M' || h[1] != 'Z') return false;
  const std::uint32_t off = static_cast<std::uint32_t>(static_cast<unsigned char>(h[60])) | (static_cast<std::uint32_t>(static_cast<unsigned char>(h[61])) << 8) |
                            (static_cast<std::uint32_t>(static_cast<unsigned char>(h[62])) << 16) | (static_cast<std::uint32_t>(static_cast<unsigned char>(h[63])) << 24);
  char pe[6];
  if (off > (1u << 20)) return false;
  in.seekg(off);
  if (!in.read(pe, 6) || pe[0] != 'P' || pe[1] != 'E') return false;
  return static_cast<unsigned char>(pe[4]) == 0x4C && static_cast<unsigned char>(pe[5]) == 0x01;  // IMAGE_FILE_MACHINE_I386
}
inline bool dir_has_cores(const std::filesystem::path& d) {
  for (const auto& f : safe_list(d)) {
    std::error_code e2;
    const std::string n = lower(f.path().filename().string());
    if (n.size() > 13 && n.compare(n.size() - 13, 13, "_libretro.dll") == 0 && f.is_regular_file(e2) && (is_x86_pe(f.path()) || (x64_cores_enabled() && is_x64_pe(f.path())))) return true;
  }
  return false;
}
inline int count_matching(const std::filesystem::path& d, bool (*pred)(const std::string&), int cap = 200) {
  int n = 0;
  for (const auto& f : safe_list(d)) {
    std::error_code e2;
    if (f.is_regular_file(e2) && pred(f.path().filename().string()) && ++n >= cap) break;
  }
  return n;
}
inline bool looks_like_rom(const std::string& name) {
  return ext_in_list("nes|fds|sfc|smc|gb|gbc|gba|md|gen|smd|sms|gg|pce|sgx|n64|z64|v64|a26|a52|a78|col|lnx|ws|wsc|ngp|vb|32x|cue|chd|iso|pbp|m3u|zip|7z|bin", extension_of(name));
}
inline bool looks_like_firmware(const std::string& name) { return is_firmware_name(lower(name)); }
struct Detected { std::string cores, roms, system; };
/// Looks around the module's folder, its parents and the user's Documents/Downloads/Desktop for folders called cores / roms / bios that hold the right kind of
/// files. Only returns what it found; `want_*` limit what is searched for. Bounded: it never walks more than a few thousand folders.
inline Detected detect_folders(const std::vector<std::string>& roots, bool want_cores, bool want_roms, bool want_system) {
  namespace fs = std::filesystem;
  Detected out;
  int budget = 4000;
  int best_cores = 0, best_roms = 0, best_sys = 0;
  auto consider = [&](const fs::path& d, int depth) {
    std::error_code ec;
    if (!fs::is_directory(d, ec)) return;
    const std::string n = lower(d.filename().string());
    if (want_cores && (n.find("core") != std::string::npos || depth == 0) && dir_has_cores(d)) {
      int c = 0;
      c = static_cast<int>(safe_list(d, 201).size());
      const int score = 1 + (n == "cores" ? 1000 : 0) + c;
      if (score > best_cores) { best_cores = score; out.cores = d.string(); }
    }
    if (want_system && (n == "bios" || n == "system" || n == "firmware" || n == "bioses" || n == "bios files")) {
      const int c = count_matching(d, &looks_like_firmware);
      std::error_code e3;
      const int any = c > 0 ? 0 : (fs::exists(d, e3) ? 1 : 0);
      const int score = c * 10 + any;
      if (score > best_sys) { best_sys = score; out.system = d.string(); }
    }
    if (want_roms && (n == "roms" || n == "rom" || n == "games" || n == "game roms" || n == "retro games" || n == "retro")) {
      int c = count_matching(d, &looks_like_rom);
      if (c == 0) for (const auto& sub : safe_list(d)) { std::error_code e2; if (sub.is_directory(e2)) c += count_matching(sub.path(), &looks_like_rom, 50); if (c > 100) break; }
      if (c > 0 && c * 2 + (n == "roms" ? 100 : 0) > best_roms) { best_roms = c * 2 + (n == "roms" ? 100 : 0); out.roms = d.string(); }
    }
  };
  for (const auto& r : roots) {
    std::error_code ec;
    if (r.empty() || !fs::is_directory(r, ec)) continue;
    consider(fs::path(r), 0);
    for (const auto& a : safe_list(r)) {
      std::error_code e2;
      if (budget-- <= 0) return out;
      if (!a.is_directory(e2)) continue;
      consider(a.path(), 1);
      for (const auto& b : safe_list(a.path())) {
        std::error_code e3;
        if (budget-- <= 0) return out;
        if (b.is_directory(e3)) consider(b.path(), 2);
      }
    }
  }
  return out;
}

/// Reads a save file into a core's memory (at most `n` bytes). Returns the bytes read, 0 if there is no file.
inline std::size_t load_region(const std::string& path, void* p, std::size_t n) {
  std::ifstream f(path, std::ios::binary);
  if (!f || !p) return 0;
  f.read(static_cast<char*>(p), static_cast<std::streamsize>(n));
  return static_cast<std::size_t>(f.gcount());
}
/// Writes a save file if the memory changed since `last_hash`. 1 = written, 0 = unchanged, -1 = could not write (`err` says why).
/// The write goes to a temporary file first so a crash can't leave a half-written save.
inline int save_region(const std::string& path, const void* p, std::size_t n, std::uint64_t& last_hash, std::string& err, bool force = false) {
  if (!p || n == 0) return 0;
  const std::uint64_t h = hash_bytes(p, n);
  if (!force && h == last_hash) return 0;
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  const std::string tmp = path + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { err = "cannot create " + tmp; return -1; }
    f.write(static_cast<const char*>(p), static_cast<std::streamsize>(n));
    f.flush();
    if (!f) { err = "cannot write " + tmp; return -1; }
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    // some file systems refuse to replace: write the real file directly
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) { err = "cannot create " + path; fs::remove(tmp, ec); return -1; }
    f.write(static_cast<const char*>(p), static_cast<std::streamsize>(n));
    f.flush();
    if (!f) { err = "cannot write " + path; return -1; }
    fs::remove(tmp, ec);
  }
  last_hash = h;
  return 1;
}

}  // namespace mapview::retro
