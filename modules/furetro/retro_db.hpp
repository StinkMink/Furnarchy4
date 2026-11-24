#pragma once
// Libretro database support for the Furetro (pure logic, tested natively): console sections, clean game names from the
// libretro-database DAT files (No-Intro / Redump), thumbnail and cheat file naming, and .cht cheat files.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "retro_logic.hpp"

namespace mapview::retro {

// ---- systems: the console sections and the libretro-database names ----
struct SystemDb {
  const char* id;    // matches system_defs() ids
  const char* exts;  // file types that identify the console on their own
  const char* db;    // libretro-database / thumbnail server name
  const char* dat;   // "no-intro" or "redump": which DAT file names its games
};
inline const std::vector<SystemDb>& system_dbs() {
  static const std::vector<SystemDb> d = {
      {"nes", "nes|fds|unf|unif", "Nintendo - Nintendo Entertainment System", "no-intro"},
      {"snes", "sfc|smc|swc|fig", "Nintendo - Super Nintendo Entertainment System", "no-intro"},
      {"gb", "gb|dmg", "Nintendo - Game Boy", "no-intro"},
      {"gbc", "gbc|cgb", "Nintendo - Game Boy Color", "no-intro"},
      {"gba", "gba", "Nintendo - Game Boy Advance", "no-intro"},
      {"n64", "n64|z64|v64", "Nintendo - Nintendo 64", "no-intro"},
      {"vb", "vb|vboy", "Nintendo - Virtual Boy", "no-intro"},
      {"gen", "md|gen|smd", "Sega - Mega Drive - Genesis", "no-intro"},
      {"sms", "sms", "Sega - Master System - Mark III", "no-intro"},
      {"gg", "gg", "Sega - Game Gear", "no-intro"},
      {"32x", "32x", "Sega - 32X", "no-intro"},
      {"pce", "pce|sgx", "NEC - PC Engine - TurboGrafx 16", "no-intro"},
      {"a2600", "a26", "Atari - 2600", "no-intro"},
      {"a5200", "a52", "Atari - 5200", "no-intro"},
      {"a7800", "a78", "Atari - 7800", "no-intro"},
      {"lynx", "lnx", "Atari - Lynx", "no-intro"},
      {"ws", "ws|wsc", "Bandai - WonderSwan", "no-intro"},
      {"ngp", "ngp|ngc", "SNK - Neo Geo Pocket", "no-intro"},
      {"col", "col", "Coleco - ColecoVision", "no-intro"},
      {"psx", "", "Sony - PlayStation", "redump"},
      {"ps2", "", "Sony - PlayStation 2", "redump"},
      {"psp", "", "Sony - PlayStation Portable", "redump"},
      {"gc", "", "Nintendo - GameCube", "redump"},
      {"saturn", "", "Sega - Saturn", "redump"},
      {"segacd", "", "Sega - Mega-CD - Sega CD", "redump"},
      {"pcecd", "", "NEC - PC Engine CD - TurboGrafx-CD", "redump"},
      {"pcfx", "", "NEC - PC-FX", "redump"},
      {"3do", "", "The 3DO Company - 3DO", "redump"},
      {"dc", "", "Sega - Dreamcast", "redump"},
      {"neogeo", "", "SNK - Neo Geo", ""},
  };
  return d;
}
inline const SystemDb* system_db(const std::string& id) {
  for (const auto& d : system_dbs()) if (id == d.id) return &d;
  return nullptr;
}
/// The console a file type belongs to on its own (".sfc" is a Super Nintendo game), or "".
inline std::string system_from_ext(const std::string& ext) {
  for (const auto& d : system_dbs()) if (*d.exts && ext_in_list(d.exts, ext)) return d.id;
  return {};
}
/// Display name of a console section; "" is the catch-all.
inline std::string section_label(const std::string& id) {
  if (id.empty()) return "Uncategorized";
  return system_label(id);
}
/// Every console a game can be assigned to by hand (id, label), sorted by label.
inline std::vector<std::pair<std::string, std::string>> assignable_systems() {
  std::vector<std::pair<std::string, std::string>> v;
  for (const auto& d : system_dbs()) v.emplace_back(d.id, section_label(d.id));
  std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return lower(a.second) < lower(b.second); });
  return v;
}

// ---- per-user section settings: manual assignments, thumbnails, which sections are open ----
struct Sections {
  std::map<std::string, std::string> assign;  // game path -> console id
  std::map<std::string, std::string> thumb;   // console id -> image file
  std::set<std::string> open;                 // console ids that are expanded
  bool view_all = false;                      // false = grouped by console, true = every game in one list
  bool online = true;                         // fetch names, thumbnails and cheats from libretro
  bool seen = false;                          // the file existed
};
inline Sections sections_parse(const std::string& text) {
  Sections s;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    const std::size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    s.seen = true;
    if (k == "view") s.view_all = v == "all";
    else if (k == "online") s.online = v != "0";
    else if (k == "open") s.open.insert(v);
    else if (k == "assign" || k == "thumb") {
      const std::size_t bar = v.find('|');
      if (bar == std::string::npos) continue;
      if (k == "assign") s.assign[v.substr(bar + 1)] = v.substr(0, bar);
      else s.thumb[v.substr(0, bar)] = v.substr(bar + 1);
    }
  }
  return s;
}
inline std::string sections_serialize(const Sections& s) {
  std::string o = std::string("view=") + (s.view_all ? "all" : "sections") + "\nonline=" + (s.online ? "1" : "0") + "\n";
  for (const auto& id : s.open) o += "open=" + id + "\n";
  for (const auto& kv : s.assign) o += "assign=" + kv.second + "|" + kv.first + "\n";
  for (const auto& kv : s.thumb) o += "thumb=" + kv.first + "|" + kv.second + "\n";
  return o;
}
/// Which section a game belongs to: the user's choice, else what was detected, else its file type, else "" (uncategorized).
inline std::string section_of(const Sections& s, const std::string& path, const std::string& detected_sys) {
  auto it = s.assign.find(path);
  if (it != s.assign.end()) return it->second;
  if (!detected_sys.empty()) return detected_sys;
  return system_from_ext(extension_of(path));
}

// ---- clean names from the DAT files ----
inline std::uint32_t crc32_update(std::uint32_t crc, const void* data, std::size_t n) {
  static const std::array<std::uint32_t, 256> table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  const auto* p = static_cast<const unsigned char*>(data);
  crc = ~crc;
  for (std::size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}
inline std::uint32_t le32(const std::string& s, std::size_t o) {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(s[o])) | (static_cast<std::uint32_t>(static_cast<unsigned char>(s[o + 1])) << 8) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(s[o + 2])) << 16) | (static_cast<std::uint32_t>(static_cast<unsigned char>(s[o + 3])) << 24);
}
/// CRC32 of a file (ok=false if it cannot be read or is too big). A zip with one file gives that file's CRC straight from its directory.
inline std::uint32_t file_crc(const std::string& path, bool& ok, std::size_t max_bytes = 96u << 20) {
  ok = false;
  std::ifstream f(path, std::ios::binary | std::ios::ate);
  if (!f) return 0;
  const std::streamoff size = f.tellg();
  if (size <= 0 || static_cast<std::size_t>(size) > max_bytes) return 0;
  if (lower(extension_of(path)) == "zip") {
    const std::streamoff tail = std::min<std::streamoff>(size, 65557);
    std::string b(static_cast<std::size_t>(tail), '\0');
    f.seekg(size - tail);
    f.read(b.data(), tail);
    const std::size_t e = b.rfind("PK\x05\x06");
    if (e == std::string::npos || e + 22 > b.size()) return 0;
    const unsigned entries = static_cast<unsigned>(static_cast<unsigned char>(b[e + 10]) | (static_cast<unsigned char>(b[e + 11]) << 8));
    if (entries != 1) return 0;  // several files in the zip: no single CRC
    f.seekg(le32(b, e + 16));
    std::string h(46, '\0');
    f.read(h.data(), 46);
    if (f.gcount() != 46 || h.compare(0, 4, "PK\x01\x02") != 0) return 0;
    ok = true;
    return le32(h, 16);
  }
  f.seekg(0);
  std::uint32_t crc = 0;
  std::string buf(1u << 20, '\0');
  while (f) {
    f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const auto got = static_cast<std::size_t>(f.gcount());
    if (!got) break;
    crc = crc32_update(crc, buf.data(), got);
  }
  ok = true;
  return crc;
}
struct DatEntry { std::string name; std::uint32_t crc = 0; std::string serial; };
inline std::string trim_ws(const std::string& s) {
  const std::size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return {};
  return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
inline std::string quoted_after(const std::string& line, const std::string& key) {
  const std::size_t k = line.find(key + " \"");
  if (k == std::string::npos) return {};
  const std::size_t a = k + key.size() + 2, b = line.find('"', a);
  return b == std::string::npos ? std::string() : line.substr(a, b - a);
}
/// Reads a clrmamepro DAT (libretro-database metadat/no-intro and metadat/redump): one entry per rom line, named after its game.
inline std::vector<DatEntry> parse_dat(const std::string& text) {
  std::vector<DatEntry> out;
  std::istringstream in(text);
  std::string raw, game;
  bool in_game = false;
  while (std::getline(in, raw)) {
    const std::string l = trim_ws(raw);
    if (l.compare(0, 6, "game (") == 0 || l.compare(0, 9, "machine (") == 0 || l.compare(0, 10, "resource (") == 0) { in_game = true; game.clear(); continue; }
    if (!in_game) continue;
    if (l == ")") { in_game = false; continue; }
    if (game.empty() && l.compare(0, 6, "name \"") == 0) { game = quoted_after(l, "name"); continue; }
    if (l.compare(0, 6, "rom ( ") == 0 && !game.empty()) {
      DatEntry e;
      e.name = game;
      const std::size_t c = l.find(" crc ");
      if (c != std::string::npos) e.crc = static_cast<std::uint32_t>(std::strtoul(l.c_str() + c + 5, nullptr, 16));
      e.serial = quoted_after(l, "serial");
      out.push_back(std::move(e));
    }
  }
  return out;
}
// ---- game serial numbers ----
/// "cdrom0:\\SLUS_203.12;1" -> "SLUS-20312" (PlayStation 1 / 2 boot files); empty if it does not look like a serial.
inline std::string serial_from_boot(std::string v) {
  const std::size_t sc = v.find(';');
  if (sc != std::string::npos) v.resize(sc);
  const std::size_t sl = v.find_last_of("\\/:");
  if (sl != std::string::npos) v = v.substr(sl + 1);
  v = trim_ws(v);
  const std::size_t us = v.find('_');
  if (us == std::string::npos || us < 3 || us > 5) return {};
  std::string out = v.substr(0, us), digits;
  for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  for (std::size_t i = us + 1; i < v.size(); ++i) if (v[i] >= '0' && v[i] <= '9') digits.push_back(v[i]);
  if (digits.size() < 4) return {};
  return out + "-" + digits;
}
/// The boot line of a SYSTEM.CNF ("BOOT2 = cdrom0:\\SLUS_203.12;1" or "BOOT = cdrom:\\SCUS_941.63;1").
inline std::string serial_from_system_cnf(const std::string& text) {
  std::istringstream in(text);
  std::string l;
  while (std::getline(in, l)) {
    const std::size_t eq = l.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = lower(trim_ws(l.substr(0, eq)));
    if (k == "boot" || k == "boot2") { const std::string s = serial_from_boot(l.substr(eq + 1)); if (!s.empty()) return s; }
  }
  return {};
}
/// What a PlayStation disc image says about its game: the serial (from SYSTEM.CNF) and, for PlayStation 2, PCSX2's "CRC" of the game - the XOR of every
/// 32-bit word of the boot ELF (the file SYSTEM.CNF names), which is what names a game's .pnach file.
struct DiscBoot { std::string serial, boot_file; std::uint32_t elf_crc = 0; bool crc_ok = false; };
inline DiscBoot disc_boot(const std::string& path, bool want_crc) {
  DiscBoot out;
  std::ifstream f(path, std::ios::binary);
  if (!f) return out;
  struct Layout { std::uint64_t sector, offset; };
  static const Layout layouts[] = {{2048, 0}, {2352, 16}, {2352, 24}, {2336, 8}};
  auto read_at = [&](std::uint64_t pos, void* dst, std::size_t n) {
    f.clear();
    f.seekg(static_cast<std::streamoff>(pos));
    f.read(static_cast<char*>(dst), static_cast<std::streamsize>(n));
    return static_cast<std::size_t>(f.gcount()) == n;
  };
  auto u32 = [](const unsigned char* p) { return static_cast<std::uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<std::uint32_t>(p[3]) << 24)); };
  for (const Layout& L : layouts) {
    unsigned char pvd[2048];
    if (!read_at(16 * L.sector + L.offset, pvd, sizeof pvd) || pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) continue;
    const std::uint32_t root = u32(pvd + 156 + 2), rsize = u32(pvd + 156 + 10);
    if (!rsize || rsize > (1u << 20)) return out;
    std::vector<unsigned char> dir;
    for (std::uint32_t off = 0; off < rsize; off += 2048) {
      unsigned char sec[2048];
      if (!read_at((root + off / 2048) * L.sector + L.offset, sec, sizeof sec)) break;
      dir.insert(dir.end(), sec, sec + 2048);
    }
    // a file of the root directory, by name (the ";1" version suffix is ignored): its first sector and its size
    auto find_file = [&](const std::string& want, std::uint32_t& ext, std::uint32_t& size) {
      for (std::size_t p = 0; p < dir.size();) {
        const unsigned len = dir[p];
        if (!len) { p = (p / 2048 + 1) * 2048; continue; }  // records never cross a sector: skip to the next one
        if (p + len > dir.size() || len < 34) break;
        const unsigned nl = dir[p + 32];
        if (p + 33 + nl <= dir.size()) {
          std::string name(reinterpret_cast<const char*>(&dir[p + 33]), nl);
          const std::size_t sc = name.find(';');
          if (sc != std::string::npos) name.resize(sc);
          if (lower(name) == lower(want) || (want == "system.cnf" && lower(name).compare(0, 10, "system.cnf") == 0)) { ext = u32(&dir[p + 2]); size = u32(&dir[p + 10]); return true; }
        }
        p += len;
      }
      return false;
    };
    std::uint32_t ext = 0, size = 0;
    if (!find_file("system.cnf", ext, size)) return out;
    size = std::min<std::uint32_t>(size, 2048);
    std::string txt(size, '\0');
    if (!read_at(ext * L.sector + L.offset, txt.data(), size)) return out;
    out.serial = serial_from_system_cnf(txt);
    if (!want_crc) return out;
    std::istringstream in(txt);
    std::string l;
    while (std::getline(in, l)) {  // BOOT2 = cdrom0:\SLUS_203.12;1
      const std::size_t eq = l.find('=');
      if (eq == std::string::npos) continue;
      const std::string k = lower(trim_ws(l.substr(0, eq)));
      if (k != "boot2" && k != "boot") continue;
      std::string v = trim_ws(l.substr(eq + 1));
      const std::size_t sc = v.find(';');
      if (sc != std::string::npos) v.resize(sc);
      const std::size_t sl = v.find_last_of("\\/:");
      if (sl != std::string::npos) v = v.substr(sl + 1);
      out.boot_file = trim_ws(v);
    }
    if (out.boot_file.empty() || !find_file(out.boot_file, ext, size) || size < 4 || size > (96u << 20)) return out;
    std::uint32_t crc = 0, left = size & ~3u;  // PCSX2 ignores a trailing partial word
    std::vector<unsigned char> buf(2048);
    for (std::uint32_t pos = 0; pos < left;) {  // sector by sector: a file's sectors are contiguous in the user-data area of each raw sector
      const std::uint32_t n = std::min<std::uint32_t>(2048, size - pos), sec = pos / 2048;
      if (!read_at((ext + sec) * L.sector + L.offset, buf.data(), n)) return out;
      for (std::uint32_t k = 0; k + 4 <= n && pos + k < left; k += 4) crc ^= u32(&buf[k]);
      pos += n;
    }
    out.elf_crc = crc;
    out.crc_ok = true;
    return out;
  }
  return out;
}
/// The serial of a PlayStation disc image (.iso, or a .bin/.img/.mdf, raw or cooked): reads SYSTEM.CNF from the ISO 9660 file system. Empty if there is none.
inline std::string disc_serial(const std::string& path) { return disc_boot(path, false).serial; }
/// A disc image to read for a game file: the .cue's first track, or the file itself. Empty for formats that cannot be read directly (.chd, .cso...).
inline std::string disc_data_file(const std::string& path) {
  const std::string ext = lower(extension_of(path));
  if (ext == "cue") {
    std::ifstream in(path, std::ios::binary);
    std::string head(16384, '\0');
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(in.gcount()));
    for (const auto& r : sheet_refs(head)) { const std::string f = dir_of(path) + "\\" + r; if (std::filesystem::exists(f)) return f; }
    return {};
  }
  return ext_in_list("iso|bin|img|mdf", ext) ? path : std::string();
}

/// "Legend of Zelda, The - A Link to the Past (USA)" -> "The Legend of Zelda - A Link to the Past (USA)". Underscores become spaces.
inline std::string clean_title(const std::string& name) {
  std::string t = name;
  for (auto& c : t) if (c == '_') c = ' ';
  for (const char* art : {"The", "An", "A", "Les", "Le", "La", "Der", "Die", "Das", "El"}) {
    const std::string pat = std::string(", ") + art;
    std::size_t p = 0;
    while ((p = t.find(pat, p)) != std::string::npos) {
      const std::size_t after = p + pat.size();
      if (after == t.size() || t[after] == ' ' || t[after] == '(' || t[after] == '-') return std::string(art) + " " + t.substr(0, p) + t.substr(after);
      p = after;
    }
  }
  return t;
}
/// The disc number in a name: "(Disc 2)", "CD2", "[Disc 1 of 3]", "Disk 3" -> 2, 2, 1, 3; 0 if none. Words only: "CD" glued to other letters does not count.
inline int disc_number(const std::string& name) {
  const std::string t = lower(name);
  auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
  for (const char* w : {"disc", "disk", "cd"}) {
    const std::size_t wl = std::strlen(w);
    for (std::size_t p = t.find(w); p != std::string::npos; p = t.find(w, p + 1)) {
      if (p > 0 && alnum(t[p - 1])) continue;
      std::size_t q = p + wl;
      while (q < t.size() && (t[q] == ' ' || t[q] == '-' || t[q] == '_')) ++q;
      std::size_t d = q;
      while (d < t.size() && t[d] >= '0' && t[d] <= '9') ++d;
      if (d == q || d - q > 2 || (d < t.size() && alnum(t[d]))) continue;
      return std::atoi(t.substr(q, d - q).c_str());
    }
  }
  return 0;
}
/// The name without its disc marker ("Final Fantasy VIII CD1" -> "Final Fantasy VIII"); parenthesised markers are left to the usual "text before the first (" rule.
inline std::string strip_disc_words(const std::string& name) {
  std::string t = name;
  const std::string l = lower(name);
  auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
  for (const char* w : {"disc", "disk", "cd"}) {
    const std::size_t wl = std::strlen(w);
    for (std::size_t p = l.find(w); p != std::string::npos; p = l.find(w, p + 1)) {
      if (p > 0 && alnum(l[p - 1])) continue;
      std::size_t q = p + wl;
      while (q < l.size() && (l[q] == ' ' || l[q] == '-' || l[q] == '_')) ++q;
      std::size_t d = q;
      while (d < l.size() && l[d] >= '0' && l[d] <= '9') ++d;
      if (d == q || d - q > 2 || (d < l.size() && alnum(l[d]))) continue;
      std::size_t b = p;
      while (b > 0 && (l[b - 1] == ' ' || l[b - 1] == '-' || l[b - 1] == '_')) --b;
      return strip_disc_words(t.substr(0, b) + t.substr(d));
    }
  }
  return t;
}
/// Lower-case letters and digits only (articles moved to the front), for comparing names that differ in punctuation.
inline std::string norm_title(const std::string& name, bool loose) {
  std::string t = clean_title(name);
  if (loose) t = strip_disc_words(t);
  if (loose) { const std::size_t c = t.find_first_of("(["); if (c != std::string::npos && c > 0) t = t.substr(0, c); }
  std::string o;
  for (char ch : t) { const char c = static_cast<char>(fold_case_char(static_cast<unsigned char>(ch))); if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) o.push_back(c); }
  return o;
}
inline int region_rank(const std::string& name) {
  if (name.find("(USA") != std::string::npos) return 0;
  if (name.find("(World") != std::string::npos) return 1;
  if (name.find("(Europe") != std::string::npos) return 2;
  return 3;
}
class DatIndex {
 public:
  void build(const std::vector<DatEntry>& e) {
    for (const auto& x : e) {
      if (x.crc) by_crc_.emplace(x.crc, x.name);
      if (!x.serial.empty()) { by_serial_.emplace(norm_title(x.serial, false), x.name); serial_by_name_.emplace(x.name, x.serial); }
      by_name_.emplace(norm_title(x.name, false), x.name);
      const auto key = norm_title(x.name, true);
      auto it = loose_.find(key);
      if (it == loose_.end() || region_rank(x.name) < region_rank(it->second)) loose_[key] = x.name;
      if (const int dn = disc_number(x.name)) {  // multi-disc: remember each disc by itself too
        const std::string dk = key + "#" + std::to_string(dn);
        auto dt = disc_.find(dk);
        if (dt == disc_.end() || region_rank(x.name) < region_rank(dt->second)) disc_[dk] = x.name;
      }
    }
  }
  [[nodiscard]] bool empty() const { return by_name_.empty(); }
  [[nodiscard]] std::string serial_of(const std::string& name) const { auto it = serial_by_name_.find(name); return it == serial_by_name_.end() ? std::string() : it->second; }
  /// The database name for a game: by CRC first (exact), then by serial, then by the file's own name (exact, then ignoring region tags).
  [[nodiscard]] std::string lookup(std::uint32_t crc, bool have_crc, const std::string& serial, const std::string& stem) const {
    if (have_crc) { auto it = by_crc_.find(crc); if (it != by_crc_.end()) return it->second; }
    if (!serial.empty()) { auto it = by_serial_.find(norm_title(serial, false)); if (it != by_serial_.end()) return it->second; }
    { auto it = by_name_.find(norm_title(stem, false)); if (it != by_name_.end()) return it->second; }
    if (const int dn = disc_number(stem)) { auto it = disc_.find(norm_title(stem, true) + "#" + std::to_string(dn)); if (it != disc_.end()) return it->second; }
    { auto it = loose_.find(norm_title(stem, true)); if (it != loose_.end()) return it->second; }
    return {};
  }

 private:
  std::map<std::uint32_t, std::string> by_crc_;
  std::map<std::string, std::string> by_serial_, by_name_, loose_, disc_, serial_by_name_;
};

// ---- names cache: path|size|time -> clean name, so later starts need neither the DATs nor the CRCs ----
inline std::string names_key(const std::string& path) {
  namespace fs = std::filesystem;
  std::error_code ec, e2;
  const auto sz = fs::file_size(path, ec);
  const auto tm = fs::last_write_time(path, e2).time_since_epoch().count();
  return path + "|" + std::to_string(ec ? 0ull : static_cast<unsigned long long>(sz)) + "|" + std::to_string(e2 ? 0ll : static_cast<long long>(tm));
}
inline std::map<std::string, std::string> names_load(const std::string& file) {
  std::map<std::string, std::string> m;
  std::ifstream f(file);
  std::string l;
  while (std::getline(f, l)) { const std::size_t t = l.find('\t'); if (t != std::string::npos) m[l.substr(0, t)] = l.substr(t + 1); }
  return m;
}
inline void names_save(const std::string& file, const std::map<std::string, std::string>& m) {
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(file).parent_path(), ec);
  std::ofstream f(file, std::ios::trunc);
  for (const auto& kv : m) f << kv.first << '\t' << kv.second << '\n';
}

// ---- thumbnails and cheats on the libretro servers ----
/// The thumbnail server replaces these characters in names with underscores.
inline std::string thumb_name(const std::string& name) {
  std::string n = name;
  for (auto& c : n) if (std::string("&*/:`<>?\\|\"").find(c) != std::string::npos) c = '_';
  return n;
}
inline std::string url_encode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') o.push_back(static_cast<char>(c));
    else { o.push_back('%'); o.push_back(hex[c >> 4]); o.push_back(hex[c & 15]); }
  }
  return o;
}
inline std::string thumb_url(const std::string& db, const std::string& name, const char* kind = "Named_Boxarts") {
  return "https://thumbnails.libretro.com/" + url_encode(db) + "/" + kind + "/" + url_encode(thumb_name(name)) + ".png";
}
/// The same thumbnail from the libretro-thumbnails GitHub repository (one repository per console, spaces become underscores): a second source
/// for when thumbnails.libretro.com does not have it.
inline std::string thumb_url_github(const std::string& db, const std::string& name, const char* kind = "Named_Boxarts") {
  std::string repo = db;
  for (auto& c : repo) if (c == ' ') c = '_';
  return "https://raw.githubusercontent.com/libretro-thumbnails/" + url_encode(repo) + "/master/" + kind + "/" + url_encode(thumb_name(name)) + ".png";
}
inline std::string dat_url(const SystemDb& d) { return std::string("https://raw.githubusercontent.com/libretro/libretro-database/master/metadat/") + d.dat + "/" + url_encode(d.db) + ".dat"; }
inline std::string cheat_url(const std::string& db, const std::string& name) { return "https://raw.githubusercontent.com/libretro/libretro-database/master/cht/" + url_encode(db) + "/" + url_encode(name) + ".cht"; }
inline std::string icon_url(const std::string& db) { return "https://raw.githubusercontent.com/libretro/retroarch-assets/master/xmb/flatui/png/" + url_encode(db) + ".png"; }
/// Where downloaded thumbnails live: <thumbs>\<db>\Named_Boxarts\<name>.png
inline std::string thumb_path(const std::string& thumbs_dir, const std::string& db, const std::string& name) { return thumbs_dir + "\\" + db + "\\Named_Boxarts\\" + thumb_name(name) + ".png"; }

// ---- cheats (.cht) ----
struct Cheat { std::string desc, code; bool enabled = false; };
/// Reads a RetroArch cheat file: cheatN_desc / cheatN_code / cheatN_enable.
inline std::vector<Cheat> parse_cht(const std::string& text) {
  std::map<int, Cheat> m;
  std::istringstream in(text);
  std::string l;
  while (std::getline(in, l)) {
    l = trim_ws(l);
    if (l.compare(0, 5, "cheat") != 0) continue;
    const std::size_t us = l.find('_'), eq = l.find('=');
    if (us == std::string::npos || eq == std::string::npos || us > eq) continue;
    const std::string num = l.substr(5, us - 5), field = trim_ws(l.substr(us + 1, eq - us - 1));
    if (num.empty() || num.find_first_not_of("0123456789") != std::string::npos) continue;
    std::string v = trim_ws(l.substr(eq + 1));
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    Cheat& c = m[std::atoi(num.c_str())];
    if (field == "desc") c.desc = v;
    else if (field == "code") c.code = v;
    else if (field == "enable") c.enabled = v == "true" || v == "1";
  }
  std::vector<Cheat> out;
  for (auto& kv : m) if (!kv.second.code.empty()) out.push_back(std::move(kv.second));
  return out;
}
inline std::string enabled_serialize(const std::vector<Cheat>& v) {
  std::string o;
  for (std::size_t i = 0; i < v.size(); ++i) if (v[i].enabled) o += std::to_string(i) + "\n";
  return o;
}
inline void enabled_apply(const std::string& text, std::vector<Cheat>& v) {
  for (auto& c : v) c.enabled = false;
  std::istringstream in(text);
  int i;
  while (in >> i) if (i >= 0 && static_cast<std::size_t>(i) < v.size()) v[static_cast<std::size_t>(i)].enabled = true;
}

/// Where a game's cheats live and which database names to look for.
struct CheatGame {
  std::string rom, title, db, clean, cheats_dir;  // db: libretro-database system folder ("" = unknown console)
  std::string serial;                              // PlayStation 2: the disc serial ("SLUS-20312"), "" if unknown
  bool ids_from_log = false;                       // serial/crc came from PCSX2's log of an earlier run (compressed discs cannot be read here)
  std::string crc;                                 // PlayStation 2: PCSX2's CRC of the game (8 hex digits), "" if unknown
  std::string system_dir;                          // the cores' system folder (PCSX2 reads its .pnach cheats from <system>\pcsx2\cheats)
};
inline bool is_ps2(const CheatGame& g) { return g.db == "Sony - PlayStation 2"; }
inline std::string pnach_dir(const CheatGame& g) { return g.system_dir + "\\pcsx2\\cheats"; }
inline std::string cheat_dir_for(const CheatGame& g) { return g.cheats_dir + "\\" + (g.db.empty() ? std::string("Other") : thumb_name(g.db)); }
/// "Final Fantasy VII (USA) (Disc 1)" -> "Final Fantasy VII (USA)": cheats (and box art) are shared by all discs of a game.
inline std::string strip_disc(const std::string& name) {
  std::string t = name;
  for (;;) {
    const std::string l = lower(t);
    std::size_t p = l.find("(disc ");
    if (p == std::string::npos) p = l.find("(cd ");
    if (p == std::string::npos) p = l.find("(disk ");
    if (p == std::string::npos) return t;
    const std::size_t e = t.find(')', p);
    if (e == std::string::npos) return t;
    std::size_t b = p;
    while (b > 0 && t[b - 1] == ' ') --b;
    t = t.substr(0, b) + t.substr(e + 1);
  }
}
inline std::vector<std::string> cheat_names(const CheatGame& g) {
  std::vector<std::string> n;
  auto add = [&](const std::string& s) { if (!s.empty() && std::find(n.begin(), n.end(), s) == n.end()) n.push_back(s); };
  const std::string stem = stem_of(g.rom);
  add(strip_disc(g.clean));  // all discs share one cheat file
  add(g.clean);
  add(strip_disc(stem));
  add(stem);
  return n;
}
/// Cheat file names in libretro-database end in the device the codes are for: "Final Fantasy VII (USA) (GameShark).cht".
inline bool is_cheat_device(const std::string& group_lower) {
  for (const char* d : {"gameshark", "game shark", "game buster", "gamebuster", "action replay", "pro action replay", "codebreaker", "code breaker", "xploder", "x-ploder",
                        "enhancer", "game genie", "pro action replay (nes)", "datel", "mega action replay"})
    if (group_lower == d) return true;
  return false;
}
/// Removes trailing device tags: "Game (USA) (GameShark)" -> "Game (USA)". Returns the removed tag (e.g. "GameShark") in `device`.
inline std::string strip_device(const std::string& name, std::string* device = nullptr) {
  std::string t = name;
  while (t.size() > 2 && t.back() == ')') {
    const std::size_t p = t.rfind('(');
    if (p == std::string::npos) break;
    if (!is_cheat_device(lower(t.substr(p + 1, t.size() - p - 2)))) break;
    if (device && device->empty()) *device = t.substr(p + 1, t.size() - p - 2);
    t = trim_ws(t.substr(0, p));
  }
  return t;
}
/// Name a game and its cheat files are compared by: no disc number, no device, only letters and digits.
inline std::string cheat_key(const std::string& name, bool loose) { return norm_title(strip_disc(strip_device(name)), loose); }
/// Which of `files` (names with or without ".cht") are cheat files for the game called any of `names`: same title and region first; otherwise the same title in
/// the best available region (USA, World, Europe, other).
inline std::vector<std::string> match_cheat_files(const std::vector<std::string>& files, const std::vector<std::string>& names) {
  std::vector<std::string> exact, loose_all;
  auto stem = [](const std::string& f) { return lower(extension_of(f)) == "cht" ? stem_of(f) : f; };
  for (const auto& f : files) {
    const std::string st = stem(f);
    for (const auto& n : names) {
      if (cheat_key(st, false) == cheat_key(n, false)) { exact.push_back(f); break; }
    }
  }
  if (!exact.empty()) return exact;
  for (const auto& f : files) {
    const std::string st = stem(f);
    for (const auto& n : names) if (cheat_key(st, true) == cheat_key(n, true)) { loose_all.push_back(f); break; }
  }
  int best = 99;
  for (const auto& f : loose_all) best = std::min(best, region_rank(stem(f)));
  auto groups = [&](const std::string& f) { const std::string t = strip_disc(strip_device(stem(f))); return std::count(t.begin(), t.end(), '('); };
  long fewest = 99;
  for (const auto& f : loose_all) if (region_rank(stem(f)) == best) fewest = std::min<long>(fewest, groups(f));  // plain game over "(Interactive Sampler CD)" and the like
  std::vector<std::string> out;
  for (const auto& f : loose_all) if (region_rank(stem(f)) == best && groups(f) == fewest) out.push_back(f);
  return out;
}
/// File name safe for a Windows path in the ANSI code page: anything outside ASCII or not allowed in file names becomes "_".
inline std::string ascii_file_name(const std::string& name) {
  std::string o = thumb_name(name);
  for (auto& c : o) if (static_cast<unsigned char>(c) >= 0x7F || static_cast<unsigned char>(c) < 0x20) c = '_';
  return o;
}
// ---- the GitHub folder listing (api.github.com) used to learn which cheat files exist ----
/// The JSON string that follows `"key":` at or after `pos` (advances `pos` past it); false if there is none.
inline bool json_next_string(const std::string& j, const std::string& key, std::size_t& pos, std::string& out) {
  const std::string pat = "\"" + key + "\"";
  for (;;) {
    const std::size_t k = j.find(pat, pos);
    if (k == std::string::npos) return false;
    std::size_t p = k + pat.size();
    while (p < j.size() && (j[p] == ' ' || j[p] == '\n' || j[p] == '\r' || j[p] == '\t')) ++p;
    if (p >= j.size() || j[p] != ':') { pos = k + 1; continue; }
    ++p;
    while (p < j.size() && (j[p] == ' ' || j[p] == '\n' || j[p] == '\r' || j[p] == '\t')) ++p;
    if (p >= j.size() || j[p] != '"') { pos = p; continue; }
    ++p;
    out.clear();
    while (p < j.size() && j[p] != '"') {
      if (j[p] == '\\' && p + 1 < j.size()) {
        const char e = j[p + 1];
        if (e == 'u' && p + 5 < j.size()) {
          unsigned cp = static_cast<unsigned>(std::strtoul(j.substr(p + 2, 4).c_str(), nullptr, 16));
          p += 6;
          if (cp >= 0xD800 && cp < 0xDC00 && p + 5 < j.size() && j[p] == '\\' && j[p + 1] == 'u') {
            const unsigned lo = static_cast<unsigned>(std::strtoul(j.substr(p + 2, 4).c_str(), nullptr, 16));
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            p += 6;
          }
          if (cp < 0x80) out.push_back(static_cast<char>(cp));
          else if (cp < 0x800) { out.push_back(static_cast<char>(0xC0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
          else if (cp < 0x10000) { out.push_back(static_cast<char>(0xE0 | (cp >> 12))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
          else { out.push_back(static_cast<char>(0xF0 | (cp >> 18))); out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F))); out.push_back(static_cast<char>(0x80 | (cp & 0x3F))); }
          continue;
        }
        out.push_back(e == 'n' ? '\n' : e == 't' ? '\t' : e);
        p += 2;
        continue;
      }
      out.push_back(j[p++]);
    }
    pos = p;
    return true;
  }
}
/// In the listing of a folder (GitHub "contents" API): the "sha" of the entry called `name` ("" if absent).
inline std::string json_sha_of(const std::string& listing, const std::string& name) {
  std::size_t pos = 0;
  std::string v;
  while (json_next_string(listing, "name", pos, v)) {
    if (v == name) { std::size_t q = pos; std::string sha; return json_next_string(listing, "sha", q, sha) ? sha : std::string(); }
  }
  return {};
}
/// Every "path" ending in .cht in a GitHub "git tree" answer.
inline std::vector<std::string> json_cht_paths(const std::string& tree) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  std::string v;
  while (json_next_string(tree, "path", pos, v)) if (lower(extension_of(v)) == "cht") out.push_back(v);
  return out;
}
/// The cheat files stored on this computer that belong to the game (downloaded, imported, or `<game>.cht` beside the game).
inline std::vector<std::string> local_cheat_files(const CheatGame& g) {
  namespace fs = std::filesystem;
  std::vector<std::string> names, found;
  for (const auto& n : cheat_names(g)) names.push_back(n);
  std::vector<std::string> all;
  for (const auto& e : safe_list(cheat_dir_for(g))) { std::error_code ec; if (e.is_regular_file(ec) && lower(extension_of(e.path().string())) == "cht") all.push_back(e.path().filename().string()); }
  std::sort(all.begin(), all.end());
  for (const auto& f : match_cheat_files(all, names)) found.push_back(cheat_dir_for(g) + "\\" + f);
  const std::string beside = dir_of(g.rom) + "\\" + stem_of(g.rom) + ".cht";
  std::error_code ec;
  if (!g.rom.empty() && fs::exists(beside, ec)) found.push_back(beside);
  return found;
}
/// Looks through `dir` (and the folders under it, a few levels deep) for .cht files that belong to the game and copies them into the game's own cheat folder.
/// Returns the number of files copied; `note` says what happened.
inline int search_cheat_folder(const CheatGame& g, const std::string& dir, std::string& note, int max_depth = 4, std::size_t max_files = 60000) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (dir.empty() || !fs::is_directory(dir, ec)) { note = "That folder does not exist."; return 0; }
  std::vector<std::string> names;
  std::vector<std::string> paths;  // parallel to names: full path of each .cht found
  std::size_t seen = 0;
  std::vector<std::pair<fs::path, int>> todo{{fs::path(dir), 0}};
  while (!todo.empty() && seen < max_files) {
    const auto [d, depth] = todo.back();
    todo.pop_back();
    for (const auto& e : safe_list(d, 20000)) {
      if (++seen > max_files) break;
      std::error_code e2;
      if (e.is_directory(e2)) { if (depth < max_depth) todo.emplace_back(e.path(), depth + 1); }
      else if (e.is_regular_file(e2) && lower(extension_of(e.path().string())) == "cht") { names.push_back(e.path().filename().string()); paths.push_back(e.path().string()); }
    }
  }
  if (names.empty()) { note = "No .cht files found in that folder."; return 0; }
  int copied = 0;
  const auto wanted = match_cheat_files(names, cheat_names(g));
  fs::create_directories(cheat_dir_for(g), ec);
  std::vector<std::string> done;
  for (const auto& w : wanted) {
    if (std::find(done.begin(), done.end(), w) != done.end()) continue;
    done.push_back(w);
    for (std::size_t i = 0; i < names.size(); ++i) {
      if (names[i] != w) continue;
      std::error_code e3;
      fs::copy_file(paths[i], cheat_dir_for(g) + "\\" + ascii_file_name(stem_of(w)) + ".cht", fs::copy_options::overwrite_existing, e3);
      if (!e3) ++copied;
      break;
    }
  }
  note = copied ? "Found " + std::to_string(copied) + " cheat file(s) in that folder." : "Looked through " + std::to_string(names.size()) + " .cht file(s); none match this game.";
  return copied;
}
inline std::string cheat_on_file(const CheatGame& g) { return cheat_dir_for(g) + "\\" + ascii_file_name(stem_of(g.rom)) + ".on"; }
/// The cheats for a game with the user's on/off choices applied (empty if there is no cheat file yet). Several files (one per cheat device) are merged;
/// each cheat is then labelled with its device.
// ---- PlayStation 2: PCSX2 cheats are .pnach files; the core loads the ones named for the game's CRC from <system>\pcsx2\cheats ----
struct PnachInfo { std::string title, serial, crc; int patches = 0; };
inline PnachInfo parse_pnach(const std::string& text) {
  PnachInfo p;
  std::istringstream in(text);
  std::string l;
  while (std::getline(in, l)) {
    l = trim_ws(l);
    const std::string ll = lower(l);
    if (ll.compare(0, 10, "gametitle=") == 0 && p.title.empty()) {
      p.title = trim_ws(l.substr(10));
      for (std::size_t a = p.title.find('['); a != std::string::npos; a = p.title.find('[', a + 1)) {  // [SLUS-20312]
        const std::size_t b = p.title.find(']', a);
        if (b == std::string::npos) break;
        const std::string s = p.title.substr(a + 1, b - a - 1);
        if (s.size() >= 8 && s.find('-') != std::string::npos && s.find(' ') == std::string::npos) { p.serial = s; break; }
      }
      for (std::size_t a = p.title.find('['); a != std::string::npos; a = p.title.find('[', a + 1)) {  // [941BB7D9]
        const std::size_t b = p.title.find(']', a);
        if (b == std::string::npos) break;
        const std::string s = p.title.substr(a + 1, b - a - 1);
        bool hex = s.size() == 8;
        for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) hex = false;
        if (hex) { p.crc = s; for (auto& c : p.crc) if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 32); }
      }
      for (std::size_t a = p.title.find('('); a != std::string::npos; a = p.title.find('(', a + 1)) {  // (5A5AD3D4)
        const std::size_t b = p.title.find(')', a);
        if (b == std::string::npos) break;
        const std::string s = p.title.substr(a + 1, b - a - 1);
        bool hex = s.size() == 8;
        for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) hex = false;
        if (hex) { p.crc = s; for (auto& c : p.crc) if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 32); }
      }
    } else if (ll.compare(0, 6, "patch=") == 0) ++p.patches;
  }
  return p;
}
/// The line PCSX2 reads a .pnach file's game from: "gametitle=Final Fantasy X [SCES-50492] [941BB7D9]" (serial and CRC are left out when empty).
/// What PCSX2 printed in retro.log the last time it ran this game: "ELF (cdrom0:\\SLUS_203.12;1) Game CRC = 0xBB3D833A" and [GameDB] Serial: "SLUS-20312".
/// Works for any disc format (.chd included), as long as the game has been started once. The log is a series of runs, each beginning with a "start: ... game <path>," line.
inline bool ps2_ids_from_log(const std::string& log_text, const std::string& rom, std::string& serial, std::string& crc) {
  std::istringstream in(log_text);
  std::string l, cs, cc;
  bool mine = false, found = false;
  const std::string want = ", game " + lower(rom) + ", system folder";
  while (std::getline(in, l)) {
    if (l.find(" start: core ") != std::string::npos) {
      mine = lower(l).find(want) != std::string::npos;
      if (mine) { cs.clear(); cc.clear(); }
      continue;
    }
    if (!mine) continue;
    const std::size_t g = l.find("Game CRC = 0x");
    if (g != std::string::npos) {
      std::string h = l.substr(g + 13, 8);
      bool ok = h.size() == 8;
      for (char c : h) if (!std::isxdigit(static_cast<unsigned char>(c))) ok = false;
      if (ok) { for (auto& c : h) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c))); cc = h; found = true; }
      continue;
    }
    const std::size_t sp = l.find("Serial: \"");
    if (sp != std::string::npos) {  // the first "Serial" line is the BIOS's build stamp; a game serial looks like SLUS-20312
      const std::size_t e = l.find('"', sp + 9);
      const std::string v = e == std::string::npos ? std::string() : l.substr(sp + 9, e - sp - 9);
      const std::size_t d = v.find('-');
      bool ok = d != std::string::npos && d >= 3 && d <= 5 && v.size() >= 8;
      for (std::size_t i = 0; ok && i < v.size(); ++i) if (i != d && !std::isalnum(static_cast<unsigned char>(v[i]))) ok = false;
      for (std::size_t i = 0; ok && i < d; ++i) if (!std::isalpha(static_cast<unsigned char>(v[i]))) ok = false;
      if (ok) cs = v;
    }
  }
  if (!found) return false;
  crc = cc;
  if (!cs.empty()) serial = cs;
  return true;
}
inline std::string pnach_header_line(const std::string& title, const std::string& serial, const std::string& crc) {
  std::string t = "gametitle=" + title;
  if (!serial.empty()) t += " [" + serial + "]";
  if (!crc.empty()) t += " [" + crc + "]";
  return t;
}
/// `text` with its gametitle= line(s) replaced by `header` at the top (other lines untouched; the file's line ends are kept).
inline std::string pnach_set_header(const std::string& text, const std::string& header) {
  const bool crlf = text.find("\r\n") != std::string::npos || text.empty();
  const std::string eol = crlf ? "\r\n" : "\n";
  std::string rest;
  std::size_t p = 0;
  while (p < text.size()) {
    std::size_t e = text.find('\n', p);
    const std::size_t next = e == std::string::npos ? text.size() : e + 1;
    std::string line = text.substr(p, (e == std::string::npos ? text.size() : e) - p);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const std::string l = lower(line.substr(line.find_first_not_of(" \t") == std::string::npos ? 0 : line.find_first_not_of(" \t")));
    if (l.compare(0, 10, "gametitle=") != 0) rest += line + eol;
    p = next;
  }
  return header + eol + rest;
}
/// A RetroArch .cht file with one more cheat added (the "cheats = N" count is kept right). Cheat numbers are not assumed to be contiguous.
inline std::string cht_add_cheat(const std::string& text, const std::string& desc, const std::string& code) {
  const bool crlf = text.find("\r\n") != std::string::npos || text.empty();
  const std::string eol = crlf ? "\r\n" : "\n";
  int next = 0;
  std::string out;
  bool had_count = false;
  std::istringstream in(text);
  std::string l;
  while (std::getline(in, l)) {
    if (!l.empty() && l.back() == '\r') l.pop_back();
    const std::string t = lower(trim_ws(l));
    if (t.compare(0, 5, "cheat") == 0 && t.size() > 5 && t[5] >= '0' && t[5] <= '9') next = std::max(next, std::atoi(t.c_str() + 5) + 1);
    out += l + eol;
  }
  std::string res;
  std::istringstream in2(out);
  while (std::getline(in2, l)) {
    if (!l.empty() && l.back() == '\r') l.pop_back();
    const std::string t = lower(trim_ws(l));
    if (t.compare(0, 6, "cheats") == 0 && t.find('=') != std::string::npos && (t.size() == 6 || t[6] == ' ' || t[6] == '=')) { res += "cheats = " + std::to_string(next + 1) + eol; had_count = true; }
    else res += l + eol;
  }
  if (!had_count) res = "cheats = " + std::to_string(next + 1) + eol + res;
  const std::string n = std::to_string(next);
  res += eol + "cheat" + n + "_desc = \"" + desc + "\"" + eol + "cheat" + n + "_code = \"" + code + "\"" + eol + "cheat" + n + "_enable = false" + eol;
  return res;
}
inline bool pnach_name_ok(const std::string& stem) {  // a name PCSX2 will load: "5A5AD3D4" or "SLUS-20312_5A5AD3D4"
  auto hex8 = [](const std::string& s) { if (s.size() != 8) return false; for (char c : s) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false; return true; };
  if (hex8(stem)) return true;
  const std::size_t u = stem.rfind('_');
  return u != std::string::npos && u > 0 && hex8(stem.substr(u + 1)) && stem.find('-') != std::string::npos && stem.find('-') < u;
}
inline bool pnach_matches(const CheatGame& g, const std::string& stem, const PnachInfo& info) {
  auto key = [](const std::string& s) { return norm_title(s, true); };
  std::vector<std::string> mine;
  for (const auto& n : cheat_names(g)) mine.push_back(key(n));
  const std::string a = key(stem), b = info.title.empty() ? std::string() : key(info.title);
  for (const auto& m : mine) if (!m.empty() && ((!a.empty() && a == m) || (!b.empty() && b == m))) return true;
  if (g.crc.size() == 8) {  // the game's CRC is known: a file named for it, or whose header carries it, is this game's
    const std::string c = lower(g.crc);
    if (lower(stem).find(c) != std::string::npos || lower(info.crc) == c) return true;
  }
  return false;
}
inline std::string read_text_file(const std::string& path, std::size_t max = 1u << 20) {
  std::ifstream in(path, std::ios::binary);
  std::string s(max, '\0');
  in.read(s.data(), static_cast<std::streamsize>(max));
  s.resize(static_cast<std::size_t>(in.gcount()));
  return s;
}
// A .pnach file holds many cheats: "[Name]" sections (newer format) or "comment=Name" followed by patch lines (older format). Each one can be switched
// off on its own: its patch lines get a "//[off] " prefix (PCSX2 skips comments), and the prefix is taken off again when it is ticked.
struct PnachCheat { std::string name; std::size_t first = 0, last = 0; bool enabled = false; int codes = 0; };  // lines [first, last)
inline const std::string& pnach_off_mark() { static const std::string m = "//[off] "; return m; }
inline std::vector<std::string> pnach_lines(const std::string& text) {
  std::vector<std::string> L;
  std::size_t p = 0;
  while (p <= text.size()) {
    const std::size_t e = text.find('\n', p);
    if (e == std::string::npos) { if (p < text.size()) L.push_back(text.substr(p)); break; }
    L.push_back(text.substr(p, e - p));
    p = e + 1;
  }
  return L;
}
inline bool pnach_code_line(const std::string& l) {  // a line PCSX2 acts on: patch=..., gsaspectratio=..., etc.
  const std::string t = trim_ws(l);
  if (t.empty() || t[0] == '/' || t[0] == ';' || t[0] == '#' || t[0] == '[') return false;
  const std::size_t eq = t.find('=');
  if (eq == std::string::npos) return false;
  const std::string k = lower(trim_ws(t.substr(0, eq)));
  return k != "comment" && k != "description" && k != "author" && k != "gametitle" && k != "desc";
}
inline bool pnach_off_line(const std::string& l) { return l.compare(0, pnach_off_mark().size(), pnach_off_mark()) == 0 && pnach_code_line(l.substr(pnach_off_mark().size())); }
inline std::vector<PnachCheat> parse_pnach_cheats(const std::vector<std::string>& L) {
  std::vector<PnachCheat> v;
  int cur = -1;
  bool from_header = false;
  auto open = [&](const std::string& name, std::size_t at, bool hdr) {
    if (cur >= 0) v[static_cast<std::size_t>(cur)].last = at;
    PnachCheat c;
    c.name = name; c.first = at; c.last = L.size();
    v.push_back(c);
    cur = static_cast<int>(v.size()) - 1;
    from_header = hdr;
  };
  for (std::size_t i = 0; i < L.size(); ++i) {
    const std::string t = trim_ws(L[i]);
    if (t.size() >= 2 && t[0] == '[' && t.back() == ']') { open(trim_ws(t.substr(1, t.size() - 2)), i, true); continue; }
    if (lower(t).compare(0, 8, "comment=") == 0) {
      if (cur < 0 || (!from_header && v[static_cast<std::size_t>(cur)].codes > 0)) open(trim_ws(t.substr(8)), i, false);
      continue;
    }
    const bool code = pnach_code_line(L[i]), off = pnach_off_line(L[i]);
    if (!code && !off) continue;
    if (cur < 0) open("(patches without a name)", i, false);
    PnachCheat& c = v[static_cast<std::size_t>(cur)];
    ++c.codes;
    if (code) c.enabled = true;
  }
  std::vector<PnachCheat> out;
  for (auto& c : v) if (c.codes > 0) { if (c.name.empty()) c.name = "(unnamed)"; out.push_back(c); }
  return out;
}
inline std::string pnach_apply(std::vector<std::string> L, const std::vector<PnachCheat>& cs, const std::vector<bool>& on) {
  for (std::size_t k = 0; k < cs.size(); ++k)
    for (std::size_t i = cs[k].first; i < cs[k].last && i < L.size(); ++i) {
      if (on[k]) { if (pnach_off_line(L[i])) L[i] = L[i].substr(pnach_off_mark().size()); }
      else if (pnach_code_line(L[i])) L[i] = pnach_off_mark() + L[i];
    }
  std::string r;
  for (std::size_t i = 0; i < L.size(); ++i) { r += L[i]; r += '\n'; }
  return r;
}
inline bool pnach_ext(const std::string& l, const char* e) { const std::size_t n = std::strlen(e); return l.size() > n && l.compare(l.size() - n, n, e) == 0; }
/// The .pnach files already in the PCSX2 cheat folder that belong to this game, one row per cheat inside them. code = "<full path>|<cheat number>"
/// (-1 = the file as a whole, for one too big or without cheats to pick from). A file ending in .pnach.off is treated as all switched off.
inline std::vector<Cheat> load_pnach_cheats(const CheatGame& g) {
  namespace fs = std::filesystem;
  std::vector<std::vector<Cheat>> files;
  std::vector<std::string> stems;
  for (const auto& e : safe_list(fs::path(pnach_dir(g)), 5000)) {
    std::error_code ec;
    if (!e.is_regular_file(ec)) continue;
    const std::string name = e.path().filename().string(), l = lower(name);
    const bool on = pnach_ext(l, ".pnach") , off = pnach_ext(l, ".pnach.off");
    if (!on && !off) continue;
    const std::string stem = name.substr(0, name.size() - (on ? 6 : 10));
    const std::uintmax_t sz = fs::file_size(e.path(), ec);
    const std::string text = read_text_file(e.path().string(), 1u << 22);
    const PnachInfo info = parse_pnach(text);
    if (!pnach_matches(g, stem, info)) continue;
    std::vector<Cheat> part;
    auto L = pnach_lines(text);
    auto cs = (!ec && sz <= (1u << 22)) ? parse_pnach_cheats(L) : std::vector<PnachCheat>();
    if (!cs.empty() && text.find("//[furetro]") == std::string::npos) {  // a file seen for the first time: every cheat in it starts unticked
      std::string fresh = "//[furetro] cheats in this file start switched off; tick the ones you want in the Cheats window\n" + pnach_apply(L, cs, std::vector<bool>(cs.size(), false));
      std::ofstream o(e.path().string(), std::ios::binary | std::ios::trunc);
      o.write(fresh.data(), static_cast<std::streamsize>(fresh.size()));
      o.close();
      L = pnach_lines(fresh);
      cs = parse_pnach_cheats(L);
    }
    for (std::size_t k = 0; k < cs.size(); ++k) {
      Cheat c;
      c.desc = cs[k].name;
      c.code = e.path().string() + "|" + std::to_string(k);
      c.enabled = on && cs[k].enabled;
      part.push_back(std::move(c));
    }
    if (part.empty()) {
      Cheat c;
      c.desc = (info.title.empty() ? stem : info.title) + (info.patches ? "  (whole file, " + std::to_string(info.patches) + " patch lines)" : "");
      c.code = e.path().string() + "|-1";
      c.enabled = on;
      part.push_back(std::move(c));
    }
    files.push_back(std::move(part));
    stems.push_back(stem);
  }
  std::vector<Cheat> v;
  for (std::size_t i = 0; i < files.size(); ++i)
    for (auto& c : files[i]) { if (files.size() > 1) c.desc += "  [" + stems[i] + "]"; v.push_back(std::move(c)); }
  return v;
}
/// Applies the ticks: each cheat's patch lines are commented out or restored inside its file; a file that was .pnach.off becomes .pnach again once
/// something in it is ticked. (A file handled as a whole is renamed to .pnach / .pnach.off instead.)
inline void save_pnach_choices(std::vector<Cheat>& v) {
  namespace fs = std::filesystem;
  std::vector<std::string> order;
  std::map<std::string, std::vector<std::size_t>> by;
  for (std::size_t i = 0; i < v.size(); ++i) {
    const std::size_t bar = v[i].code.rfind('|');
    if (bar == std::string::npos) continue;
    const std::string p = v[i].code.substr(0, bar);
    if (!by.count(p)) order.push_back(p);
    by[p].push_back(i);
  }
  for (const auto& path : order) {
    std::error_code ec;
    const auto& rows = by[path];
    const std::string l = lower(path);
    const bool is_off = pnach_ext(l, ".pnach.off");
    std::string cur = path;
    bool any = false, whole = false;
    for (std::size_t i : rows) { any = any || v[i].enabled; whole = whole || v[i].code.substr(v[i].code.rfind('|') + 1) == "-1"; }
    if (!whole) {
      const std::string text = read_text_file(path, 1u << 22);
      const auto L = pnach_lines(text);
      const auto cs = parse_pnach_cheats(L);
      std::vector<bool> on(cs.size(), false);
      for (std::size_t i : rows) { const int k = std::atoi(v[i].code.c_str() + v[i].code.rfind('|') + 1); if (k >= 0 && static_cast<std::size_t>(k) < on.size()) on[static_cast<std::size_t>(k)] = v[i].enabled; }
      if (!cs.empty() && (any || !is_off)) {
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        const std::string out = pnach_apply(L, cs, on);
        o.write(out.data(), static_cast<std::streamsize>(out.size()));
      }
    }
    if (any && is_off) { const std::string to = path.substr(0, path.size() - 4); fs::rename(path, to, ec); if (!ec) cur = to; }
    else if (whole && !any && !is_off) { const std::string to = path + ".off"; fs::rename(path, to, ec); if (!ec) cur = to; }
    if (cur != path) for (std::size_t i : rows) v[i].code = cur + v[i].code.substr(v[i].code.rfind('|'));
  }
}
/// Looks through `dir` (and the folders under it) for .pnach files that belong to the game and copies them into PCSX2's cheat folder with a name PCSX2 loads.
inline int search_pnach_folder(const CheatGame& g, const std::string& dir, std::string& note, int max_depth = 4, std::size_t max_files = 60000) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (dir.empty() || !fs::is_directory(dir, ec)) { note = "That folder does not exist."; return 0; }
  std::vector<std::pair<fs::path, int>> todo{{fs::path(dir), 0}};
  std::size_t seen = 0, files = 0;
  int copied = 0, unnamed = 0;
  fs::create_directories(pnach_dir(g), ec);
  while (!todo.empty() && seen < max_files) {
    const auto [d, depth] = todo.back();
    todo.pop_back();
    for (const auto& e : safe_list(d, 20000)) {
      if (++seen > max_files) break;
      std::error_code e2;
      if (e.is_directory(e2)) { if (depth < max_depth) todo.emplace_back(e.path(), depth + 1); continue; }
      if (!e.is_regular_file(e2) || lower(extension_of(e.path().string())) != "pnach") continue;
      ++files;
      const std::string stem = e.path().stem().string();
      const PnachInfo info = parse_pnach(read_text_file(e.path().string(), 1u << 16));
      if (!pnach_matches(g, stem, info)) continue;
      std::string name = stem;
      if (!pnach_name_ok(stem)) {
        if (!info.serial.empty() && !info.crc.empty()) name = info.serial + "_" + info.crc;
        else if (!info.crc.empty()) name = info.crc;
        else ++unnamed;
      }
      const fs::path dest = fs::path(pnach_dir(g)) / (name + ".pnach");
      if (fs::equivalent(e.path(), dest, e2)) { ++copied; continue; }
      std::error_code e3;
      fs::copy_file(e.path(), dest, fs::copy_options::overwrite_existing, e3);
      if (!e3) { ++copied; fs::remove(dest.string() + ".off", e3); }
    }
  }
  if (copied) note = "Found " + std::to_string(copied) + " .pnach file(s) for this game." + (unnamed ? " (" + std::to_string(unnamed) + " have no CRC in their name or header, so PCSX2 will only load them if that name is the game's CRC.)" : "");
  else note = files ? "Looked through " + std::to_string(files) + " .pnach file(s); none match this game's name." : "No .pnach files found in that folder.";
  return copied;
}

inline std::vector<Cheat> load_game_cheats(const CheatGame& g) {
  if (is_ps2(g)) return load_pnach_cheats(g);
  const auto files = local_cheat_files(g);
  std::vector<Cheat> v;
  for (const auto& f : files) {
    std::ifstream in(f);
    auto part = parse_cht(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    std::string dev;
    strip_device(stem_of(f), &dev);
    for (auto& c : part) { if (files.size() > 1 && !dev.empty()) c.desc = "[" + dev + "] " + c.desc; v.push_back(std::move(c)); }
  }
  std::ifstream on(cheat_on_file(g));
  if (on) enabled_apply(std::string((std::istreambuf_iterator<char>(on)), std::istreambuf_iterator<char>()), v);
  else for (auto& c : v) c.enabled = false;  // a file's own "enable = true" lines are only a hint: nothing is switched on until you choose it
  return v;
}
inline void save_game_cheat_choices(const CheatGame& g, std::vector<Cheat>& v) {
  if (is_ps2(g)) { save_pnach_choices(v); return; }
  std::error_code ec;
  std::filesystem::create_directories(cheat_dir_for(g), ec);
  std::ofstream f(cheat_on_file(g), std::ios::trunc);
  f << enabled_serialize(v);
}

}  // namespace mapview::retro
