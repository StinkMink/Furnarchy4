#pragma once
// The Libretro game picker: a resizable window with a grid of the games in a folder you choose, with box art when it exists.
// Windows only; the grid maths, art lookup and file-type matching are in retro_logic.hpp (tested natively).
#include "furn/ui_theme.hpp"
#include <chrono>
#include <atomic>
#include <windows.h>
#include <shlobj.h>
#include <wincodec.h>

#include <algorithm>
#include <functional>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

#include <commdlg.h>

#include "retro.hpp"
#include "retro_db.hpp"
#include "retro_online.hpp"

namespace mapview::retro {

/// What the picker (and the overlay) remember between runs.
struct Prefs {
  std::string roms_dir, cores_dir, system_dir, core, rom;  // `core` is a core file name; blank = choose by file type; system_dir holds BIOS/firmware
  Binds binds = default_binding();
  int tile = 140, win_w = 780, win_h = 580;
  bool mute = false;
  std::string sections_file, thumbs_dir, db_dir, names_file;  // console sections, downloaded thumbnails, downloaded DATs, remembered clean names (set by the overlay)
  std::vector<std::string> roots;  // where to look for cores / games / BIOS folders (set by the overlay, not saved)
};

/// What is known about a game before a core is chosen: the system it is for (from the disc's own data or its folder/file name) and whether it is too big for a cartridge.
struct GameHint { std::string sys; bool disc_sized = false; };
inline std::string read_head(const std::string& path, std::size_t n) {
  std::ifstream f(path, std::ios::binary);
  std::string b(n, '\0');
  if (!f) return {};
  f.read(b.data(), static_cast<std::streamsize>(n));
  b.resize(static_cast<std::size_t>(f.gcount()));
  return b;
}
inline unsigned long long file_size_of(const std::string& path) {
  WIN32_FILE_ATTRIBUTE_DATA d{};
  if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &d)) return 0;
  return (static_cast<unsigned long long>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
}
inline GameHint detect_game(const std::string& path) {
  GameHint gi;
  const std::string ext = lower(extension_of(path));
  std::string data_file = path;
  if (ext == "cue") {
    const std::string refs = read_head(path, 16384);
    const auto r = sheet_refs(refs);
    // the real (mixed-case) name of the first FILE entry
    std::size_t q = refs.find('"');
    if (q != std::string::npos && !r.empty()) { const std::size_t e = refs.find('"', q + 1); if (e != std::string::npos) data_file = dir_of(path) + "\\" + file_name_of(refs.substr(q + 1, e - q - 1)); }
    gi.disc_sized = true;
  }
  const bool sniffable = ext == "cue" || ext == "bin" || ext == "img" || ext == "iso" || ext == "mdf";
  if (sniffable) {
    const unsigned long long sz = file_size_of(data_file);
    if (ext != "cue") gi.disc_sized = sz > (8ull << 20);
    const std::string head = read_head(data_file, 98304);
    gi.sys = system_from_disc(head.data(), head.size());
  }
  if (ext == "chd" || ext == "m3u" || ext == "pbp") gi.disc_sized = true;
  if (gi.sys.empty() && ext == "chd" && (chd_kind(path) == "dvd" || file_size_of(path) > (900ull << 20))) gi.sys = "ps2";  // a DVD image, or too big for any CD: PlayStation 2
  if (gi.sys.empty() && ext == "iso" && file_size_of(path) > (750ull << 20)) gi.sys = "ps2";  // too big for a CD, and not a GameCube/Wii/PSP disc
  if (gi.sys.empty()) gi.sys = system_from_text(hint_text(path));
  return gi;
}

/// The libretro cores found in a folder (probed once per file; the result is remembered in a cache file so later starts are instant).
class CoreList {
 public:
  using Cache = std::map<std::string, CoreInfo>;
  void set_cache_file(const std::string& f) {
    if (cache_file_ == f) return;
    cache_file_ = f;
    load_cache();
  }
  /// Probes every *_libretro.dll in `dir` (slow the first time: each one is loaded). Pure with respect to this object, so it can run on a worker thread.
  static std::vector<CoreInfo> collect(const std::string& dir, Cache& cache, std::vector<std::string>* fails = nullptr) {
    std::vector<CoreInfo> list;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*.dll").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return list;
    do {
      const std::string name = fd.cFileName;
      if (lower(name).size() < 12 || lower(name).rfind("_libretro.dll") != lower(name).size() - 13) continue;
      const std::string full = dir + "\\" + name;
      const std::string key = lower(full) + "|" + std::to_string(fd.nFileSizeLow) + "|" + std::to_string(fd.ftLastWriteTime.dwLowDateTime);
      auto it = cache.find(key);
      if (it == cache.end()) {
        CoreInfo ci = Core::probe(full);
        if (!ci.ok) { if (fails) fails->push_back(name + ": " + (ci.error.empty() ? std::string("could not be probed") : ci.error)); continue; }  // a core that would not load is retried next time, never remembered as bad
        it = cache.emplace(key, std::move(ci)).first;
      }
      list.push_back(it->second);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(list.begin(), list.end(), [](const CoreInfo& a, const CoreInfo& b) { return lower(a.name) < lower(b.name); });
    return list;
  }
  void scan(const std::string& dir) {
    Cache c = cache_;
    auto l = collect(dir, c);
    adopt(std::move(l), std::move(c));
  }
  [[nodiscard]] Cache cache_copy() const { return cache_; }
  void adopt(std::vector<CoreInfo> list, Cache cache) {
    const bool grew = cache.size() != cache_.size();
    list_ = std::move(list);
    cache_ = std::move(cache);
    if (grew) save_cache();
  }
  [[nodiscard]] const std::vector<CoreInfo>& cores() const { return list_; }
  /// The core to use for a game: the one chosen in the picker if it plays that file, otherwise the best fit for the game's system. Null if none fits.
  [[nodiscard]] const CoreInfo* pick(const std::string& rom, const std::string& preferred_file, const GameHint* known = nullptr) const {
    const std::string ext = extension_of(rom);
    for (const auto& c : list_) if (!preferred_file.empty() && lower(file_name_of(c.file)) == lower(preferred_file) && ext_in_list(c.exts, ext)) return &c;
    const GameHint gi = known ? *known : info_of(rom);
    const CoreInfo* best = nullptr;
    int best_score = -1;
    for (const auto& c : list_) {
      const int s = rank_core(c.name + " " + stem_of(file_name_of(c.file)), c.exts, ext, gi.sys, gi.disc_sized);  // the file name counts too ("pcsx2_libretro")
      if (s > best_score) { best_score = s; best = &c; }
    }
    return best;
  }
  /// Why no core was offered: "PlayStation games need a PlayStation core (...)".
  [[nodiscard]] std::string describe_none(const std::string& rom, const GameHint* known = nullptr) const {
    const GameHint gi = known ? *known : info_of(rom);
    if (!gi.sys.empty()) return "this looks like a " + system_label(gi.sys) + " game and none of your cores plays that system";
    return "none of your cores plays ." + extension_of(rom) + " files";
  }
  [[nodiscard]] const CoreInfo* by_file(const std::string& file_name) const {
    for (const auto& c : list_) if (lower(file_name_of(c.file)) == lower(file_name)) return &c;
    return nullptr;
  }

 private:
  [[nodiscard]] GameHint info_of(const std::string& rom) const {
    auto it = info_.find(rom);
    if (it == info_.end()) it = info_.emplace(rom, detect_game(rom)).first;
    return it->second;
  }
  void load_cache() {
    std::ifstream f(cache_file_);
    std::string line;
    while (std::getline(f, line)) {
      std::vector<std::string> p;
      std::size_t a = 0;
      for (;;) { const std::size_t b = line.find('\t', a); if (b == std::string::npos) { p.push_back(line.substr(a)); break; } p.push_back(line.substr(a, b - a)); a = b + 1; }
      if (p.size() != 8) continue;
      CoreInfo c;
      c.ok = p[1] == "1"; c.need_fullpath = p[2] == "1"; c.block_extract = p[3] == "1";
      c.name = p[4]; c.version = p[5]; c.exts = p[6]; c.file = p[7];
      if (c.ok) cache_[p[0]] = c;  // failed probes are not remembered: a core may be fixed by a newer BIOS/runtime
    }
  }
  void save_cache() const {
    if (cache_file_.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(cache_file_).parent_path(), ec);
    std::ofstream f(cache_file_, std::ios::trunc);
    for (const auto& kv : cache_) {
      const CoreInfo& c = kv.second;
      if (!c.ok) continue;
      f << kv.first << '\t' << 1 << '\t' << c.need_fullpath << '\t' << c.block_extract << '\t' << c.name << '\t' << c.version << '\t' << c.exts << '\t' << c.file << '\n';
    }
  }
  std::vector<CoreInfo> list_;
  Cache cache_;
  std::string cache_file_;
  mutable std::map<std::string, GameHint> info_;
};

class Browser {
 public:
  using PickFn = std::function<void(const std::string& rom, const std::string& core_file)>;
  ~Browser() { close(); }

  [[nodiscard]] bool is_open() const { return hwnd_ && IsWindow(hwnd_); }
  void open(HWND owner, Prefs* prefs, CoreList* cores, std::function<void()> save, PickFn pick) {
    if (is_open()) { ShowWindow(hwnd_, SW_RESTORE); SetForegroundWindow(hwnd_); return; }
    p_ = prefs; cores_ = cores; save_ = std::move(save); pick_ = std::move(pick);
    static bool reg = false;
    if (!reg) {
      WNDCLASSA wc{};
      wc.style = CS_DBLCLKS;
      wc.lpfnWndProc = &Browser::proc;
      wc.hInstance = GetModuleHandleA(nullptr);
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.lpszClassName = "FurnRetroBrowser";
      wc.hbrBackground = nullptr;
      RegisterClassA(&wc);
      reg = true;
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) { /* already initialised another way: fine */ }
    sel_ = -1; scroll_ = 0; filter_.clear();
    if (!p_->sections_file.empty()) { std::ifstream sf(p_->sections_file); set_ = sections_parse(std::string((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>())); }
    default_open_ = !set_.seen;
    res_ = std::make_shared<Results>();
    net_names_ = std::make_shared<Online>();
    net_art_ = std::make_shared<Online>();
    hwnd_ = CreateWindowExA(WS_EX_APPWINDOW, "FurnRetroBrowser", "Furetro - choose a game", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                            std::clamp(p_->win_w, 480, 2400), std::clamp(p_->win_h, 360, 1600), owner, nullptr, GetModuleHandleA(nullptr), this);
    if (hwnd_) furn::ui::skin(hwnd_);
  }
  void close() {
    if (is_open()) DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    stop_net();
    free_art();
  }

 private:
  struct Item {
    std::string path, title, tags;
    HBITMAP art = nullptr;
    int aw = 0, ah = 0;
    bool art_tried = false, art_req = false;
    GameHint info;
    std::string serial;       // the game's serial number (from the disc or the database), if known
    std::string sec, clean;  // console section id ("" = uncategorized); the database name when known
  };
  struct SecView { std::string id, label; int y = 0, count = 0; bool open = false; std::size_t first = 0; };
  struct SecThumb { HBITMAP bmp = nullptr; int w = 0, h = 0; bool tried = false; };
  struct Results { std::mutex mu; bool alive = true, names_busy = false; std::vector<std::pair<std::string, std::string>> names, serials; std::vector<std::string> art; };
  struct Scan {
    std::vector<CoreInfo> cores;
    CoreList::Cache cache;
    std::vector<Item> items;
    Detected det;
  };
  struct Shared { std::mutex mu; std::shared_ptr<Scan> done; };
  enum { ID_DIR = 101, ID_BROWSE = 102, ID_CORE = 103, ID_FILTER = 104, ID_REFRESH = 105, ID_CDIR = 106, ID_CBROWSE = 107, ID_SDIR = 108, ID_SBROWSE = 109, ID_DETECT = 110,
         ID_LBL = 111, ID_VIEW = 114, ID_ONLINE = 115, kToolH = 126, kStatusH = 26, kRowH = 28, kHdrH = 40 };

  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Browser* b = nullptr;
    if (m == WM_NCCREATE) {
      b = static_cast<Browser*>(reinterpret_cast<CREATESTRUCTA*>(l)->lpCreateParams);
      SetWindowLongPtrA(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(b));
      b->hwnd_ = h;
    } else b = reinterpret_cast<Browser*>(GetWindowLongPtrA(h, GWLP_USERDATA));
    if (!b) return DefWindowProcA(h, m, w, l);
    return b->handle(h, m, w, l);
  }

  HWND mk(const char* cls, const char* text, DWORD style, int id, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  }
  [[nodiscard]] std::string text_of(int id) const {
    char b[1024] = {};
    GetDlgItemTextA(hwnd_, id, b, sizeof b);
    return b;
  }
  void layout_controls() {
    RECT c;
    GetClientRect(hwnd_, &c);
    const int w = c.right, lw = 50, bw = 34;
    const int ids[3][2] = {{ID_DIR, ID_BROWSE}, {ID_CDIR, ID_CBROWSE}, {ID_SDIR, ID_SBROWSE}};
    for (int r = 0; r < 3; ++r) {
      const int y = 8 + r * kRowH;
      MoveWindow(GetDlgItem(hwnd_, ID_LBL + r), 8, y + 4, lw - 4, 18, TRUE);
      MoveWindow(GetDlgItem(hwnd_, ids[r][0]), 8 + lw, y, std::max(60, w - 16 - lw - bw - 6), 24, TRUE);
      MoveWindow(GetDlgItem(hwnd_, ids[r][1]), w - 8 - bw, y - 1, bw, 26, TRUE);
    }
    const int y4 = 8 + 3 * kRowH + 2;
    const int bwid[4] = {64, 64, 92, 98};  // refresh, detect, online, view (right to left)
    const int right = bwid[0] + bwid[1] + bwid[2] + bwid[3] + 4 * 4;
    const int half = std::max(80, (w - 16 - right - 12) / 2);
    MoveWindow(GetDlgItem(hwnd_, ID_CORE), 8, y4, half, 200, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_FILTER), 8 + half + 6, y4, std::max(60, w - 8 - (8 + half + 6) - right - 4), 24, TRUE);
    int bx = w - 8;
    int bi = 0;
    for (int id : {ID_REFRESH, ID_DETECT, ID_ONLINE, ID_VIEW}) { bx -= bwid[bi]; MoveWindow(GetDlgItem(hwnd_, id), bx, y4 - 1, bwid[bi], 26, TRUE); bx -= 4; ++bi; }
  }
  [[nodiscard]] RECT grid_rect() const {
    RECT c;
    GetClientRect(hwnd_, &c);
    return {0, kToolH, c.right, std::max<LONG>(kToolH + 10, c.bottom - kStatusH)};
  }
  // ---- scanning ----
  void fill_core_combo() {
    HWND cb = GetDlgItem(hwnd_, ID_CORE);
    SendMessageA(cb, CB_RESETCONTENT, 0, 0);
    SendMessageA(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(cores_->cores().empty() ? "(no cores found - see the message below)" : "Any core (chosen by file type)"));
    int cur = 0, i = 1;
    for (const auto& c : cores_->cores()) {
      const std::string label = c.name + "  -  " + file_name_of(c.file);
      SendMessageA(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
      if (!p_->core.empty() && lower(file_name_of(c.file)) == lower(p_->core)) cur = i;
      ++i;
    }
    if (cur == 0) p_->core.clear();
    SendMessageA(cb, CB_SETCURSEL, static_cast<WPARAM>(cur), 0);
  }
  static bool wanted_ext(const std::vector<CoreInfo>& cores, const std::string& core_pref, const std::string& ext) {
    if (!typical_rom_ext(ext)) return false;  // some cores accept almost anything (exe, txt, dat...): only typical game file types are listed
    if (cores.empty()) {
      static const char* const common = "nes|fds|unf|sfc|smc|gb|gbc|gba|md|gen|smd|sms|gg|pce|sgx|n64|z64|v64|a26|a78|col|lnx|ws|wsc|ngp|ngc|vb|32x|cue|chd|iso|zip|7z";
      return ext_in_list(common, ext);
    }
    if (!core_pref.empty()) {
      for (const auto& c : cores) if (lower(file_name_of(c.file)) == lower(core_pref)) return ext_in_list(c.exts, ext);
      return false;
    }
    for (const auto& c : cores) if (ext_in_list(c.exts, ext)) return true;
    return false;
  }
  static void scan_dir(const std::string& dir, int depth, const std::vector<CoreInfo>& cores, const std::string& core_pref, std::vector<Item>& out, std::vector<std::string>& referenced) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
      const std::string n = fd.cFileName;
      if (n == "." || n == "..") continue;
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
        const std::string l = lower(n);
        if (depth < 2 && l != "boxart" && l != "named_boxarts" && l != "images" && l != "art" && l != "media" && l != "covers" && l != "thumbnails" && l != "saves" && l != "states" && l != "bios" && l != "system" && l != "firmware" && l != "cheats" && l != "cores" && l != "db" && l != "thumbs" && l != "options") scan_dir(dir + "\\" + n, depth + 1, cores, core_pref, out, referenced);
        continue;
      }
      const std::string ext = extension_of(n);
      if (ext_in_list("cue|m3u", ext)) for (const auto& r : sheet_refs(read_head(dir + "\\" + n, 32768))) referenced.push_back(lower(dir) + "\\" + r);  // the tracks / discs it lists are not games of their own
      if (is_firmware_name(lower(n))) continue;                                                                                                // a BIOS dump is not a game
      if (!wanted_ext(cores, core_pref, ext) || out.size() >= 6000) continue;
      Item it;
      it.path = dir + "\\" + n;
      it.title = pretty_title(clean_title(stem_of(n)), &it.tags);
      out.push_back(std::move(it));
    } while (FindNextFileA(h, &fd));
    FindClose(h);
  }
  /// Cores + games (+ folder detection), run on a worker thread: loading every core DLL the first time takes seconds and must not freeze the window.
  static void blog(const std::string& file, const std::string& msg) {
    if (file.empty()) return;
    std::error_code ec;
    if (std::filesystem::exists(file, ec) && std::filesystem::file_size(file, ec) > 65536) std::filesystem::remove(file, ec);
    std::ofstream f(file, std::ios::app);
    f << GetTickCount() << " " << msg << "\n";
  }
  void start_scan(bool force_detect) {
    if (scan_running_) { again_ = true; again_force_ = again_force_ || force_detect; return; }  // one scan at a time; the latest request runs when this one ends
    scan_running_ = true;
    last_force_ = force_detect;
    ++gen_;
    scanning_ = true;
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    const std::string cores_dir = p_->cores_dir, roms_dir = p_->roms_dir, system_dir = p_->system_dir, pref = p_->core;
    const std::vector<std::string> roots = p_->roots;
    const std::string names_file = p_->names_file;
    const std::string logfile = p_->names_file.empty() ? std::string() : (std::filesystem::path(p_->names_file).parent_path() / "browser.log").string();
    CoreList::Cache cache = cores_->cache_copy();
    HWND hw = hwnd_;
    const int gen = gen_;
    auto sh = sh_;
    std::thread([=]() mutable {
      namespace fs = std::filesystem;
      std::error_code ec;
      auto scan = std::make_shared<Scan>();
      try {
      // Detecting only fills in what is missing: a folder that already holds 32-bit cores / exists is never replaced.
      const bool want_cores = cores_dir.empty() || !dir_has_cores(cores_dir);
      bool want_roms = roms_dir.empty() || !fs::is_directory(roms_dir, ec);
      if (!want_roms && force_detect && fs::is_empty(roms_dir, ec)) want_roms = true;  // Detect on an empty (default) folder: look for the user's games elsewhere
      const bool want_sys = system_dir.empty() || !fs::is_directory(system_dir, ec);
      blog(logfile, "scan #" + std::to_string(gen) + (force_detect ? " (detect)" : "") + ": cores=" + cores_dir + " roms=" + roms_dir + " bios=" + system_dir + " need[c,r,b]=" + std::to_string(want_cores) + std::to_string(want_roms) + std::to_string(want_sys));
      if (want_cores || want_roms || want_sys) scan->det = detect_folders(roots, want_cores, want_roms, want_sys);
      blog(logfile, "  detected: cores=" + scan->det.cores + " roms=" + scan->det.roms + " bios=" + scan->det.system);
      std::string cd = scan->det.cores.empty() ? cores_dir : scan->det.cores;
      const std::string rd = scan->det.roms.empty() ? roms_dir : scan->det.roms;
      std::vector<std::string> fails;
      scan->cores = CoreList::collect(cd, cache, &fails);
      for (const auto& f : fails) blog(logfile, "  core skipped - " + f);
      if (scan->cores.empty() && !scan->det.cores.empty() && !cores_dir.empty() && cd != cores_dir) {  // the detected folder had nothing usable: keep the old one
        scan->det.cores.clear();
        cd = cores_dir;
        scan->cores = CoreList::collect(cd, cache);
      }
      blog(logfile, "  cores found in " + cd + ": " + std::to_string(scan->cores.size()));
      scan->cache = std::move(cache);
      std::vector<std::string> referenced;
      if (!rd.empty()) scan_dir(rd, 0, scan->cores, pref, scan->items, referenced);
      std::sort(referenced.begin(), referenced.end());
      std::vector<Item> kept;
      for (auto& it : scan->items) {
        if (std::binary_search(referenced.begin(), referenced.end(), lower(dir_of(it.path)) + "\\" + lower(file_name_of(it.path)))) continue;
        it.info = detect_game(it.path);
        kept.push_back(std::move(it));
      }
      {  // one game, one entry: Game.cue + Game.ccd + Game.img + Game.sub list only the best of them
        std::map<std::string, std::size_t> best;  // dir + stem -> index in `kept`
        std::vector<bool> drop(kept.size(), false);
        for (std::size_t i = 0; i < kept.size(); ++i) {
          const int r = disc_rank(extension_of(kept[i].path));
          if (r < 0) continue;
          const std::string key = lower(dir_of(kept[i].path)) + "\\" + lower(stem_of(file_name_of(kept[i].path)));
          auto it = best.find(key);
          if (it == best.end()) { best.emplace(key, i); continue; }
          const int rb = disc_rank(extension_of(kept[it->second].path));
          if (r < rb) { drop[it->second] = true; it->second = i; } else drop[i] = true;
        }
        std::vector<Item> uniq;
        for (std::size_t i = 0; i < kept.size(); ++i) if (!drop[i]) uniq.push_back(std::move(kept[i]));
        kept = std::move(uniq);
      }
      scan->items = std::move(kept);
      if (!names_file.empty()) {  // clean names found earlier
        const auto nc = names_load(names_file);
        for (auto& it : scan->items) {
          auto f = nc.find(names_key(it.path));
          if (f == nc.end() || f->second.empty()) continue;
          it.clean = f->second;
          it.title = pretty_title(clean_title(it.clean), &it.tags);
        }
      }
      if (!names_file.empty()) {  // serial numbers: remembered ones first, discs are read once and remembered
        const std::string sfile = (std::filesystem::path(names_file).parent_path() / "serials.cache").string();
        auto sc = names_load(sfile);
        bool sdirty = false;
        for (auto& it : scan->items) {
          const std::string key = names_key(it.path);
          auto f = sc.find(key);
          if (f == sc.end()) {
            std::string ser;
            const std::string ext = lower(extension_of(it.path));
            std::string data = it.path;
            if (ext == "cue") { const std::string head = read_head(it.path, 16384); const std::size_t q = head.find('"'), e = q == std::string::npos ? q : head.find('"', q + 1); data = e == std::string::npos ? std::string() : dir_of(it.path) + "\\" + file_name_of(head.substr(q + 1, e - q - 1)); }
            if (!data.empty() && ext_in_list("iso|bin|img|mdf|cue", ext)) ser = disc_serial(data);
            f = sc.emplace(key, ser.empty() ? "-" : ser).first;
            sdirty = true;
          }
          if (f->second != "-") it.serial = f->second;
        }
        if (sdirty) names_save(sfile, sc);
      }
      blog(logfile, "  games: " + std::to_string(scan->items.size()));
      } catch (const std::exception& e) {  // whatever went wrong, hand back what was gathered so the window never waits forever
        blog(logfile, std::string("  scan error: ") + e.what());
      } catch (...) {
        blog(logfile, "  scan error (unknown)");
      }
      { std::lock_guard<std::mutex> lk(sh->mu); sh->done = scan; }
      PostMessageA(hw, WM_APP + 1, static_cast<WPARAM>(gen), 0);
    }).detach();
  }
  void rescan() { start_scan(false); }
  void finish_scan(int gen) {
    std::shared_ptr<Scan> sc;
    { std::lock_guard<std::mutex> lk(sh_->mu); sc.swap(sh_->done); }
    scan_running_ = false;
    const bool again = again_, again_force = again_force_;
    again_ = again_force_ = false;
    if (gen != gen_ || !sc) { if (again) start_scan(again_force); return; }
    scanning_ = false;
    bool changed = false;
    auto adopt_dir = [&](const std::string& found, std::string& pref) { if (!found.empty() && found != pref) { pref = found; changed = true; } };
    sc_det_ = sc->det;
    adopt_dir(sc->det.cores, p_->cores_dir);
    adopt_dir(sc->det.roms, p_->roms_dir);
    adopt_dir(sc->det.system, p_->system_dir);
    if (changed) { save_(); set_dir_texts(); }
    free_art();
    cores_->adopt(std::move(sc->cores), std::move(sc->cache));
    all_ = std::move(sc->items);
    fill_core_combo();
    std::sort(all_.begin(), all_.end(), [](const Item& a, const Item& b) { return lower(a.title + a.path) < lower(b.title + b.path); });
    for (auto& it : all_) it.sec = section_of(set_, it.path, it.info.sys);
    if (default_open_ && !all_.empty()) {  // first run: open the console of the remembered game, or the only console
      std::set<std::string> ids;
      for (const auto& it : all_) ids.insert(it.sec);
      for (const auto& it : all_) if (it.path == p_->rom) set_.open.insert(it.sec);
      if (ids.size() == 1) set_.open.insert(*ids.begin());
      default_open_ = false;
      save_sections();
    }
    reselect(p_->rom);
    start_names_job();
    {
      std::string n;
      if (!sc_det_.cores.empty()) n += "Cores: " + sc_det_.cores + "  ";
      if (!sc_det_.roms.empty()) n += "Games: " + sc_det_.roms + "  ";
      if (!sc_det_.system.empty()) n += "BIOS: " + sc_det_.system;
      notice_ = !n.empty() ? "Found " + n : (last_force_ ? std::string("Detect: your Games, Cores and BIOS folders already look right (it only fills in missing ones)") : std::string());
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
    if (again) start_scan(again_force);
  }
  void set_dir_texts() {
    updating_ = true;
    SetDlgItemTextA(hwnd_, ID_DIR, p_->roms_dir.c_str());
    SetDlgItemTextA(hwnd_, ID_CDIR, p_->cores_dir.c_str());
    SetDlgItemTextA(hwnd_, ID_SDIR, p_->system_dir.c_str());
    updating_ = false;
  }
  /// Folders typed or pasted into the boxes: a folder that exists becomes the setting (and the lists refresh).
  void commit_dirs() {
    namespace fs = std::filesystem;
    bool changed = false;
    auto one = [&](int id, std::string& pref) {
      std::string t = text_of(id);
      while (!t.empty() && (t.back() == ' ' || t.back() == '"' || t.back() == '\\' || t.back() == '/' || t.back() == '\r' || t.back() == '\n')) t.pop_back();
      t.erase(0, t.find_first_not_of(" \t\"'"));
      std::error_code ec;
      if (!t.empty() && t != pref && fs::is_directory(t, ec)) { pref = t; changed = true; }
    };
    one(ID_DIR, p_->roms_dir);
    one(ID_CDIR, p_->cores_dir);
    one(ID_SDIR, p_->system_dir);
    if (changed) { save_(); rescan(); }
  }
  void apply_filter() { relayout(); }
  [[nodiscard]] int grid_h() const { const RECT g = grid_rect(); return static_cast<int>(g.bottom - g.top); }

  // ---- layout: console headers with their games under them (or one flat list) ----
  void relayout() {
    shown_.clear(); pos_.clear(); views_.clear();
    const RECT gr = grid_rect();
    tg_ = layout(static_cast<int>(gr.right - gr.left), 1, p_->tile);
    const int cols = tg_.cols;
    auto place = [&](const std::vector<std::size_t>& idxs, int y0) {
      for (std::size_t k = 0; k < idxs.size(); ++k) {
        const int ki = static_cast<int>(k);
        shown_.push_back(idxs[k]);
        pos_.push_back(POINT{tg_.pad + (ki % cols) * (tg_.tile_w + tg_.gap), y0 + (ki / cols) * (tg_.tile_h + tg_.gap)});
      }
      const int n = static_cast<int>(idxs.size());
      return y0 + ((n + cols - 1) / cols) * (tg_.tile_h + tg_.gap);
    };
    std::vector<std::size_t> vis;
    for (std::size_t i = 0; i < all_.size(); ++i) if (matches_filter(all_[i].title + " " + all_[i].tags + " " + all_[i].clean, filter_)) vis.push_back(i);
    int y = tg_.pad;
    if (set_.view_all) y = place(vis, y);
    else {
      std::map<std::string, std::vector<std::size_t>> by;
      for (std::size_t i : vis) by[all_[i].sec].push_back(i);
      std::vector<std::string> ids;
      for (const auto& kv : by) ids.push_back(kv.first);
      std::sort(ids.begin(), ids.end(), [](const std::string& a, const std::string& b) { return a.empty() != b.empty() ? b.empty() : lower(section_label(a)) < lower(section_label(b)); });
      for (const auto& id : ids) {
        SecView v;
        v.id = id; v.label = section_label(id); v.count = static_cast<int>(by[id].size());
        v.open = set_.open.count(id) > 0 || !filter_.empty();
        v.y = y; v.first = by[id][0];
        y += kHdrH + 6;
        views_.push_back(v);
        if (v.open) y = place(by[id], y) + 6;
      }
    }
    vis_count_ = static_cast<int>(vis.size());
    content_h_ = y + tg_.pad;
  }
  void update_scrollbar() {
    SCROLLINFO si{};
    si.cbSize = sizeof si;
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = std::max(0, content_h_ - 1);
    si.nPage = static_cast<UINT>(grid_h());
    si.nPos = scroll_;
    SetScrollInfo(hwnd_, SB_VERT, &si, TRUE);
  }
  void set_scroll(int s) {
    s = std::clamp(s, 0, std::max(0, content_h_ - grid_h()));
    if (s == scroll_) return;
    scroll_ = s;
    update_scrollbar();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
  void scroll_to_tile(int i) {
    if (i < 0 || i >= static_cast<int>(pos_.size())) return;
    const int y = pos_[static_cast<std::size_t>(i)].y, ch = grid_h();
    if (y - 8 < scroll_) set_scroll(y - 8);
    else if (y + tg_.tile_h + 8 > scroll_ + ch) set_scroll(y + tg_.tile_h + 8 - ch);
  }
  /// Re-lays out the list and selects a game by path (nothing selected if it is hidden in a closed console).
  void reselect(const std::string& path) {
    relayout();
    sel_ = -1;
    for (std::size_t i = 0; i < shown_.size(); ++i) if (all_[shown_[i]].path == path) sel_ = static_cast<int>(i);
    relayout_after_select();
  }
  void relayout_after_select() {
    update_scrollbar();
    if (sel_ >= 0) scroll_to_tile(sel_); else scroll_ = std::min(scroll_, std::max(0, content_h_ - grid_h()));
    update_scrollbar();
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
  void save_sections() {
    if (p_->sections_file.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(p_->sections_file).parent_path(), ec);
    std::ofstream f(p_->sections_file, std::ios::trunc);
    f << sections_serialize(set_);
  }
  void toggle_section(const std::string& id) {
    const std::string keep = sel_ >= 0 && sel_ < static_cast<int>(shown_.size()) ? all_[shown_[static_cast<std::size_t>(sel_)]].path : std::string();
    if (set_.open.count(id)) set_.open.erase(id); else set_.open.insert(id);
    save_sections();
    relayout();
    sel_ = -1;
    for (std::size_t i = 0; i < shown_.size(); ++i) if (all_[shown_[i]].path == keep) sel_ = static_cast<int>(i);
    update_scrollbar();
    set_scroll(scroll_);
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
  [[nodiscard]] int hit_tile(int x, int y) const {  // x, y: client coordinates
    const int cy = y - kToolH;
    for (std::size_t i = 0; i < pos_.size(); ++i) {
      const int tx = pos_[i].x, ty = pos_[i].y - scroll_;
      if (x >= tx && x < tx + tg_.tile_w && cy >= ty && cy < ty + tg_.tile_h) return static_cast<int>(i);
    }
    return -1;
  }
  [[nodiscard]] int hit_header(int x, int y) const {
    RECT c;
    GetClientRect(hwnd_, &c);
    const int cy = y - kToolH;
    if (x < 8 || x > c.right - 8) return -1;
    for (std::size_t i = 0; i < views_.size(); ++i) { const int hy = views_[i].y - scroll_; if (cy >= hy && cy < hy + kHdrH) return static_cast<int>(i); }
    return -1;
  }
  /// The tile in the next row up or down (dy < 0 / > 0), nearest in column; for page keys `page` is how far to jump.
  [[nodiscard]] int tile_vertical(int from, int dir, int page) const {
    if (from < 0 || from >= static_cast<int>(pos_.size())) return pos_.empty() ? -1 : 0;
    const POINT c = pos_[static_cast<std::size_t>(from)];
    int best = -1;
    long long bd = 1LL << 60;
    for (std::size_t i = 0; i < pos_.size(); ++i) {
      const int dy = (pos_[i].y - c.y) * dir;
      if (dy <= 0) continue;
      const long long score = (page > 0 ? std::llabs(static_cast<long long>(dy) - page) * 4 : static_cast<long long>(dy) * 4) * 1000 + std::abs(pos_[i].x - c.x);
      if (score < bd) { bd = score; best = static_cast<int>(i); }
    }
    return best;
  }

  // ---- box art (WIC: PNG, JPEG, BMP, GIF, TIFF ...) ----
  void free_art() {
    for (auto& i : all_) if (i.art) { DeleteObject(i.art); i.art = nullptr; }
  }
  static HBITMAP load_image(const std::string& path, int max_side, int& ow, int& oh) {
    IWICImagingFactory* f = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) || !f) return nullptr;
    HBITMAP bmp = nullptr;
    wchar_t wp[MAX_PATH * 2];
    MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, wp, static_cast<int>(sizeof wp / sizeof wp[0]));
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* conv = nullptr;
    IWICBitmapScaler* sc = nullptr;
    if (SUCCEEDED(f->CreateDecoderFromFilename(wp, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) && dec && SUCCEEDED(dec->GetFrame(0, &fr)) && fr &&
        SUCCEEDED(f->CreateFormatConverter(&conv)) && conv && SUCCEEDED(conv->Initialize(fr, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
      UINT w = 0, h = 0;
      conv->GetSize(&w, &h);
      IWICBitmapSource* src = conv;
      if (w > 0 && h > 0) {
        UINT tw = w, th = h;
        if (static_cast<int>(std::max(w, h)) > max_side) {
          const double k = static_cast<double>(max_side) / std::max(w, h);
          tw = std::max<UINT>(1, static_cast<UINT>(w * k));
          th = std::max<UINT>(1, static_cast<UINT>(h * k));
          if (SUCCEEDED(f->CreateBitmapScaler(&sc)) && sc && SUCCEEDED(sc->Initialize(conv, tw, th, WICBitmapInterpolationModeFant))) src = sc;
          else { tw = w; th = h; }
        }
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = static_cast<LONG>(tw);
        bi.bmiHeader.biHeight = -static_cast<LONG>(th);
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp && bits && SUCCEEDED(src->CopyPixels(nullptr, tw * 4, tw * th * 4, static_cast<BYTE*>(bits)))) { ow = static_cast<int>(tw); oh = static_cast<int>(th); }
        else if (bmp) { DeleteObject(bmp); bmp = nullptr; }
      }
    }
    if (sc) sc->Release();
    if (conv) conv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    f->Release();
    return bmp;
  }
  static bool file_exists(const std::string& p) {
    const DWORD a = GetFileAttributesA(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
  }
  void load_art_for(Item& it) {
    it.art_tried = true;
    std::vector<std::string> cands = art_candidates(it.path);
    if (const SystemDb* d = system_db(it.sec)) {  // thumbnails downloaded from libretro
      if (!it.clean.empty()) cands.push_back(thumb_path(p_->thumbs_dir, d->db, it.clean));
      cands.push_back(thumb_path(p_->thumbs_dir, d->db, stem_of(it.path)));
    }
    for (const std::string& c : cands) {
      std::string p = c;
      for (auto& ch : p) if (ch == '/') ch = '\\';
      if (!file_exists(p)) continue;
      it.art = load_image(p, 360, it.aw, it.ah);
      if (it.art) return;
      debug_note(p_->thumbs_dir, "file exists but could not be read as an image: " + p);
    }
    if (set_.online) { debug_note(p_->thumbs_dir, std::string("art requested for ") + it.path + (system_db(it.sec) ? "" : " (console unknown: nothing to download)")); request_art(it); }
    else debug_note(p_->thumbs_dir, "no art on disk and Online is Off: " + it.path);
  }
  void free_sthumbs() {
    for (auto& kv : sthumbs_) if (kv.second.bmp) DeleteObject(kv.second.bmp);
    sthumbs_.clear();
  }
  [[nodiscard]] std::string icon_path(const SystemDb& d) const { return p_->thumbs_dir + "\\_systems\\" + thumb_name(d.db) + ".png"; }
  void load_sec_thumb(const std::string& id, SecThumb& st) {
    st.tried = true;
    if (st.bmp) { DeleteObject(st.bmp); st.bmp = nullptr; }
    auto u = set_.thumb.find(id);
    if (u != set_.thumb.end() && file_exists(u->second)) { st.bmp = load_image(u->second, 96, st.w, st.h); if (st.bmp) return; }
    if (const SystemDb* d = system_db(id)) {
      const std::string ip = icon_path(*d);
      if (file_exists(ip)) { st.bmp = load_image(ip, 96, st.w, st.h); if (st.bmp) return; }
      if (set_.online) request_icon(*d, id);
    }
  }
  /// Loads box art for a few visible tiles per call (so a big folder never freezes the window). True if anything was loaded.
  bool load_visible_art(int budget) {
    const int ch = grid_h();
    bool any = false;
    for (std::size_t i = 0; i < shown_.size() && budget > 0; ++i) {
      const int y = pos_[i].y - scroll_;
      if (y + tg_.tile_h < -tg_.tile_h || y > ch + tg_.tile_h) continue;  // one tile of look-ahead each way
      Item& it = all_[shown_[i]];
      if (it.art_tried) continue;
      load_art_for(it);
      --budget;
      any = any || it.art != nullptr;
    }
    for (const auto& v : views_) {
      const int y = v.y - scroll_;
      if (y + kHdrH < 0 || y > ch || budget <= 0) continue;
      SecThumb& st = sthumbs_[v.id];
      if (st.tried) continue;
      load_sec_thumb(v.id, st);
      --budget;
      any = true;
    }
    return any;
  }
  [[nodiscard]] bool art_pending() {
    const int ch = grid_h();
    for (std::size_t i = 0; i < shown_.size(); ++i) {
      const int y = pos_[i].y - scroll_;
      if (y + tg_.tile_h < -tg_.tile_h || y > ch + tg_.tile_h) continue;
      if (!all_[shown_[i]].art_tried) return true;
    }
    for (const auto& v : views_) {
      const int y = v.y - scroll_;
      if (y + kHdrH < 0 || y > ch) continue;
      if (!sthumbs_[v.id].tried) return true;
    }
    return false;
  }

  // ---- libretro database: clean names, thumbnails (online, on background threads) ----
  void stop_net() {
    if (net_names_) net_names_->stop();
    if (net_art_) net_art_->stop();
    if (res_) { std::lock_guard<std::mutex> lk(res_->mu); res_->alive = false; }
  }
  static void notify(const std::shared_ptr<Results>& r, HWND hw, UINT msg) {
    bool alive;
    { std::lock_guard<std::mutex> lk(r->mu); alive = r->alive; }
    if (alive) PostMessageA(hw, msg, 0, 0);
  }
  /// Appends a line to furetro_debug.log (next to the thumbnails folder); at most 300 lines per run so it cannot grow.
  static void debug_note(const std::string& thumbs_dir, const std::string& line) {
    static std::atomic<int> n{0};
    if (n++ >= 300) return;
    std::error_code ec;
    const std::filesystem::path d = std::filesystem::path(thumbs_dir).parent_path();
    std::filesystem::create_directories(d, ec);
    std::ofstream f(d / "furetro_debug.log", std::ios::app | std::ios::binary);
    f << line << "\r\n";
  }
  void request_art(Item& it) {
    if (it.art_req || !net_art_) return;
    const SystemDb* d = system_db(it.sec);
    if (!d) return;
    it.art_req = true;
    const std::string name = it.clean.empty() ? stem_of(it.path) : it.clean, db = d->db, dest = thumb_path(p_->thumbs_dir, db, name), path = it.path, tdir = p_->thumbs_dir;
    auto res = res_;
    HWND hw = hwnd_;
    net_art_->post([=] {
      namespace fs = std::filesystem;
      std::error_code ec;
      fs::remove(dest + ".none", ec);  // notes left by builds before 1.0.4 (some were wrong)
      if (fs::exists(dest + ".nf", ec)) {  // "not on the server" is remembered, but only for a week (it may have been a download problem)
        const auto age = fs::file_time_type::clock::now() - fs::last_write_time(dest + ".nf", ec);
        if (ec || age < std::chrono::hours(24 * 7)) { debug_note(tdir, "skipped (remembered as not on the server): " + name); return; }
        fs::remove(dest + ".nf", ec);
      }
      const std::string url = thumb_url(db, name);
      int st = http_download(url, dest);
      if (st == 404) {  // the thumbnail server does not have it: try the libretro-thumbnails repository on GitHub
        const std::string gu = thumb_url_github(db, name);
        st = http_download(gu, dest);
        debug_note(tdir, "second source (GitHub) status " + std::to_string(st) + ": " + gu);
      }
      if (st == 404) { debug_note(tdir, "no thumbnail on the server (404): " + url); std::ofstream(dest + ".nf") << "no thumbnail on the server\n"; return; }  // remembered, so it is not asked for again
      if (st != 200) { debug_note(tdir, "thumbnail download failed: status " + std::to_string(st) + ", Windows error " + std::to_string(http_last_error()) + ", " + url); return; }
      debug_note(tdir, "downloaded: " + url);
      { std::lock_guard<std::mutex> lk(res->mu); res->art.push_back(path); }
      notify(res, hw, WM_APP + 3);
    });
  }
  void request_icon(const SystemDb& d, const std::string& id) {
    if (!net_art_ || icon_req_.count(id)) return;
    icon_req_.insert(id);
    const std::string dest = icon_path(d), db = d.db;
    auto res = res_;
    HWND hw = hwnd_;
    net_art_->post([=] {
      namespace fs = std::filesystem;
      std::error_code ec;
      if (fs::exists(dest + ".nf", ec)) return;
      const int st = http_download(icon_url(db), dest);
      if (st == 404) { std::ofstream(dest + ".nf") << "no icon on the server\n"; return; }
      if (st != 200) return;
      { std::lock_guard<std::mutex> lk(res->mu); res->art.push_back("icon:" + id); }
      notify(res, hw, WM_APP + 3);
    });
  }
  /// Looks up the database name of every game that has none: downloads the console's DAT (once), then matches by CRC (cartridges) or file name.
  void start_names_job() {
    if (!net_names_ || p_->names_file.empty()) return;
    struct Req { std::string path, stem, sec; };
    std::vector<Req> reqs;
    for (const auto& it : all_) if (it.clean.empty() && system_db(it.sec) && *system_db(it.sec)->dat) reqs.push_back({it.path, stem_of(it.path), it.sec});
    if (reqs.empty()) return;
    const std::string db_dir = p_->db_dir, names_file = p_->names_file;
    const bool online = set_.online;
    auto res = res_;
    HWND hw = hwnd_;
    net_names_->post([=] {
      namespace fs = std::filesystem;
      { std::lock_guard<std::mutex> lk(res->mu); res->names_busy = true; }
      notify(res, hw, WM_APP + 2);
      auto cache = names_load(names_file);
      const std::string sfile = (fs::path(names_file).parent_path() / "serials.cache").string();
      auto scache = names_load(sfile);
      std::vector<std::pair<std::string, std::string>> sbatch;
      bool sdirty = false;
      std::map<std::string, DatIndex> idx;
      std::vector<std::pair<std::string, std::string>> batch;
      bool dirty = false;
      auto flush = [&] {
        if (batch.empty()) return;
        { std::lock_guard<std::mutex> lk(res->mu); for (auto& b : batch) res->names.push_back(std::move(b)); for (auto& b : sbatch) res->serials.push_back(std::move(b)); }
        sbatch.clear();
        batch.clear();
        notify(res, hw, WM_APP + 2);
      };
      for (const auto& rq : reqs) {
        { std::lock_guard<std::mutex> lk(res->mu); if (!res->alive) return; }
        const SystemDb* d = system_db(rq.sec);
        auto it = idx.find(rq.sec);
        if (it == idx.end()) {
          const std::string file = db_dir + "\\" + thumb_name(d->db) + ".dat";
          std::error_code ec;
          if (!fs::exists(file, ec) && online) http_download(dat_url(*d), file);
          DatIndex di;
          if (fs::exists(file, ec)) { std::ifstream f(file, std::ios::binary); di.build(parse_dat(std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()))); }
          it = idx.emplace(rq.sec, std::move(di)).first;
        }
        if (it->second.empty()) continue;
        bool ok = false;
        std::uint32_t crc = 0;
        if (*d->exts) crc = file_crc(rq.path, ok);  // cartridges: exact match by CRC; discs match by name
        const std::string name = it->second.lookup(crc, ok, "", rq.stem);
        if (name.empty()) continue;
        cache[names_key(rq.path)] = name;
        batch.emplace_back(rq.path, name);
        if (const std::string ser = it->second.serial_of(name); !ser.empty()) {
          sbatch.emplace_back(rq.path, ser);
          scache[names_key(rq.path)] = ser;
          sdirty = true;
        }
        dirty = true;
        if (batch.size() >= 40) flush();
      }
      flush();
      if (dirty) names_save(names_file, cache);
      if (sdirty) names_save(sfile, scache);
      { std::lock_guard<std::mutex> lk(res->mu); res->names_busy = false; }
      notify(res, hw, WM_APP + 2);
    });
  }
  void apply_results_names() {
    std::vector<std::pair<std::string, std::string>> names, serials;
    { std::lock_guard<std::mutex> lk(res_->mu); names.swap(res_->names); serials.swap(res_->serials); }
    if (names.empty()) return;
    std::map<std::string, std::size_t> at;
    for (std::size_t i = 0; i < all_.size(); ++i) at[all_[i].path] = i;
    const std::string keep = sel_ >= 0 && sel_ < static_cast<int>(shown_.size()) ? all_[shown_[static_cast<std::size_t>(sel_)]].path : std::string();
    for (const auto& sv : serials) { auto f = at.find(sv.first); if (f != at.end() && all_[f->second].serial.empty()) all_[f->second].serial = sv.second; }
    for (const auto& nm : names) {
      auto f = at.find(nm.first);
      if (f == at.end()) continue;
      Item& it = all_[f->second];
      it.clean = nm.second;
      it.tags.clear();
      it.title = pretty_title(clean_title(it.clean), &it.tags);
      it.art_req = false;
      if (!it.art) it.art_tried = false;
    }
    std::sort(all_.begin(), all_.end(), [](const Item& a, const Item& b) { return lower(a.title + a.path) < lower(b.title + b.path); });
    reselect(keep);
  }
  void apply_results_art() {
    std::vector<std::string> art;
    { std::lock_guard<std::mutex> lk(res_->mu); art.swap(res_->art); }
    for (const auto& a : art) {
      if (a.compare(0, 5, "icon:") == 0) { auto f = sthumbs_.find(a.substr(5)); if (f != sthumbs_.end()) f->second.tried = false; continue; }
      for (auto& it : all_) if (it.path == a && !it.art) { it.art_tried = false; break; }
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
  }

  // ---- painting ----
  void paint() {
    PAINTSTRUCT ps;
    HDC wdc = BeginPaint(hwnd_, &ps);
    RECT cr;
    GetClientRect(hwnd_, &cr);
    const RECT gr = grid_rect();
    const int gw = static_cast<int>(gr.right - gr.left);
    HDC dc = CreateCompatibleDC(wdc);
    HBITMAP bm = CreateCompatibleBitmap(wdc, cr.right, cr.bottom);
    HGDIOBJ old = SelectObject(dc, bm);
    HBRUSH bg = CreateSolidBrush(RGB(24, 26, 32));
    FillRect(dc, &cr, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    SelectObject(dc, font);

    IntersectClipRect(dc, 0, gr.top, gw, gr.bottom);
    HDC mem = CreateCompatibleDC(dc);
    // console headers
    {
      LOGFONTA lf{};
      GetObjectA(font, sizeof lf, &lf);
      lf.lfWeight = FW_BOLD;
      lf.lfHeight = lf.lfHeight * 5 / 4;
      HFONT bold = CreateFontIndirectA(&lf);
      for (const auto& v : views_) {
        const int hy = static_cast<int>(gr.top) + v.y - scroll_;
        if (hy + kHdrH < gr.top || hy > gr.bottom) continue;
        RECT hr{8, hy, gw - 8, hy + kHdrH};
        HBRUSH hb = CreateSolidBrush(RGB(36, 41, 54));
        FillRect(dc, &hr, hb);
        DeleteObject(hb);
        // expand / collapse triangle
        POINT tri[3];
        if (v.open) { tri[0] = {18, hy + 15}; tri[1] = {30, hy + 15}; tri[2] = {24, hy + 24}; }
        else { tri[0] = {20, hy + 12}; tri[1] = {20, hy + 28}; tri[2] = {29, hy + 20}; }
        HBRUSH ab = CreateSolidBrush(RGB(150, 165, 200));
        HGDIOBJ oa = SelectObject(dc, ab);
        HPEN np = CreatePen(PS_NULL, 0, 0);
        HGDIOBJ op = SelectObject(dc, np);
        Polygon(dc, tri, 3);
        SelectObject(dc, op); SelectObject(dc, oa);
        DeleteObject(np); DeleteObject(ab);
        // thumbnail: your image, the console's icon, or the first game's box art
        RECT tb{40, hy + 4, 40 + 32, hy + kHdrH - 4};
        HBITMAP tbmp = nullptr; int bw = 0, bh = 0;
        auto st = sthumbs_.find(v.id);
        if (st != sthumbs_.end() && st->second.bmp) { tbmp = st->second.bmp; bw = st->second.w; bh = st->second.h; }
        else if (all_[v.first].art) { tbmp = all_[v.first].art; bw = all_[v.first].aw; bh = all_[v.first].ah; }
        if (tbmp) {
          int dw = 0, dh = 0;
          fit(tb.right - tb.left, tb.bottom - tb.top, bw, bh, 0, dw, dh);
          HGDIOBJ o2 = SelectObject(mem, tbmp);
          BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
          AlphaBlend(dc, tb.left + (tb.right - tb.left - dw) / 2, tb.top + (tb.bottom - tb.top - dh) / 2, dw, dh, mem, 0, 0, bw, bh, bf);
          SelectObject(mem, o2);
        } else {
          HBRUSH pb = CreateSolidBrush(RGB(52, 60, 80));
          FillRect(dc, &tb, pb);
          DeleteObject(pb);
          SetTextColor(dc, RGB(170, 182, 210));
          std::string ini = v.id.empty() ? "?" : v.id.substr(0, 3);
          for (auto& c : ini) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
          DrawTextA(dc, ini.c_str(), -1, &tb, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        SetTextColor(dc, RGB(230, 235, 245));
        HGDIOBJ of = SelectObject(dc, bold);
        RECT lr{80, hy, gw - 20, hy + kHdrH};
        DrawTextA(dc, (v.label + "   (" + std::to_string(v.count) + ")").c_str(), -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, of);
      }
      DeleteObject(bold);
    }
    for (std::size_t i = 0; i < shown_.size(); ++i) {
      const int x = pos_[i].x, y = static_cast<int>(gr.top) + pos_[i].y - scroll_;
      if (y + tg_.tile_h < gr.top || y > gr.bottom) continue;
      const Grid& g = tg_;
      Item& it = all_[shown_[i]];
      const bool sel = static_cast<int>(i) == sel_;
      RECT tr{x, y, x + g.tile_w, y + g.tile_h};
      HBRUSH tb = CreateSolidBrush(sel ? RGB(52, 70, 110) : RGB(38, 42, 52));
      FillRect(dc, &tr, tb);
      DeleteObject(tb);
      const int art_h = g.tile_w * 6 / 5;
      RECT ar{x + 4, y + 4, x + g.tile_w - 4, y + art_h - 2};
      if (it.art) {
        int dw = 0, dh = 0;
        fit(ar.right - ar.left, ar.bottom - ar.top, it.aw, it.ah, 0, dw, dh);
        HGDIOBJ o2 = SelectObject(mem, it.art);
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        AlphaBlend(dc, ar.left + (ar.right - ar.left - dw) / 2, ar.top + (ar.bottom - ar.top - dh) / 2, dw, dh, mem, 0, 0, it.aw, it.ah, bf);
        SelectObject(mem, o2);
      } else {
        HBRUSH pb = CreateSolidBrush(RGB(30, 33, 42));
        FillRect(dc, &ar, pb);
        DeleteObject(pb);
        SetTextColor(dc, RGB(120, 130, 150));
        std::string ph = it.art_tried ? "no box art\n" : "\n";
        ph += extension_of(it.path);
        for (auto& c : ph) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        RECT pr = ar;
        DrawTextA(dc, ph.c_str(), -1, &pr, DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
      }
      SetTextColor(dc, RGB(225, 230, 240));
      RECT lr{x + 5, y + art_h, x + g.tile_w - 5, y + g.tile_h - 16};
      DrawTextA(dc, it.title.c_str(), -1, &lr, DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX | DT_EDITCONTROL);
      if (!it.serial.empty()) {  // the serial number sits under the title
        SetTextColor(dc, RGB(130, 142, 165));
        RECT sr{x + 5, y + g.tile_h - 17, x + g.tile_w - 5, y + g.tile_h - 2};
        DrawTextA(dc, it.serial.c_str(), -1, &sr, DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
      }
      if (sel) {
        HBRUSH fb = CreateSolidBrush(RGB(110, 160, 245));
        FrameRect(dc, &tr, fb);
        RECT t2{tr.left + 1, tr.top + 1, tr.right - 1, tr.bottom - 1};
        FrameRect(dc, &t2, fb);
        DeleteObject(fb);
      }
    }
    DeleteDC(mem);
    SelectClipRgn(dc, nullptr);

    if (shown_.empty() && views_.empty()) {
      SetTextColor(dc, RGB(170, 180, 200));
      std::string msg;
      if (scanning_) msg = "Looking for cores and games...\n(the first time loads every core once, which can take a few seconds; later starts are instant)";
      else if (p_->roms_dir.empty()) msg = "No games folder found automatically.\nPaste its path above, press \"...\" to browse, or press Detect.";
      else if (cores_->cores().empty()) msg = "No libretro cores found in:\n" + p_->cores_dir + "\n\nPut cores (*_libretro.dll) there, then press Refresh. 32-bit cores always work; 64-bit\ncores need modules\\furetro\\furetro-helper64.exe. If a core you put there is missing,\nbrowser.log (in the retro folder) says why it was skipped.\nCores are free from buildbot.libretro.com (windows/x86 or x86_64).";
      else if (all_.empty()) msg = "No games for the chosen core(s) in this folder.";
      else msg = "No games match the search.";
      RECT mr{20, static_cast<int>(gr.top) + 20, gw - 20, static_cast<int>(gr.bottom) - 10};
      DrawTextA(dc, msg.c_str(), -1, &mr, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    }

    // status bar
    RECT sr{0, cr.bottom - kStatusH, cr.right, cr.bottom};
    HBRUSH sb = CreateSolidBrush(RGB(16, 18, 24));
    FillRect(dc, &sr, sb);
    DeleteObject(sb);
    SetTextColor(dc, RGB(190, 198, 215));
    std::string st = std::to_string(vis_count_) + " game(s)";
    if (sel_ >= 0 && sel_ < static_cast<int>(shown_.size())) {
      const Item& it = all_[shown_[sel_]];
      const GameHint hint = hint_for(it);
      const CoreInfo* c = cores_->pick(it.path, p_->core, &hint);
      st = it.title + (it.tags.empty() ? "" : "  " + it.tags) + "   -   " + (c ? "plays with " + c->name : "no core: " + cores_->describe_none(it.path, &hint)) + "   -   Enter or double-click to play";
    } else st += set_.view_all ? "   -   click a game, then Enter or double-click to play.  Right-click a game to move it to a console." : "   -   click a console to open it; double-click a game to play; right-click for more.";
    { std::lock_guard<std::mutex> lk(res_->mu); if (res_->names_busy) st += "   -   looking up game names..."; }
    if (!notice_.empty()) st += "   -   " + notice_;
    RECT tr2{8, sr.top + 4, cr.right - 8, cr.bottom};
    DrawTextA(dc, st.c_str(), -1, &tr2, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    BitBlt(wdc, 0, 0, cr.right, cr.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bm);
    DeleteDC(dc);
    EndPaint(hwnd_, &ps);
  }

  /// What is known about a game for choosing its core: the detection, overridden by the console section it is in (so a game moved to PlayStation 2 by hand gets a PS2 core).
  static GameHint hint_for(const Item& it) {
    GameHint h = it.info;
    if (!it.sec.empty()) h.sys = it.sec;
    return h;
  }
  void choose(int shown_index) {
    if (shown_index < 0 || shown_index >= static_cast<int>(shown_.size())) return;
    const Item& it = all_[shown_[shown_index]];
    const GameHint hint = hint_for(it);
    const CoreInfo* c = cores_->pick(it.path, p_->core, &hint);
    if (!c) { MessageBoxA(hwnd_, (std::string("No core can play this game: ") + cores_->describe_none(it.path, &hint) + ".\nPut a matching *_libretro.dll in the cores folder and press Refresh.").c_str(), "Libretro", MB_OK | MB_ICONINFORMATION); return; }
    p_->rom = it.path;
    const std::string path = it.path, core = c->file;
    save_();
    PickFn fn = pick_;
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    if (fn) fn(path, core);
  }

  void select(int i, bool visible) {
    sel_ = i;
    if (visible && i >= 0) scroll_to_tile(i);
    InvalidateRect(hwnd_, nullptr, FALSE);
  }
  void browse_folder(int edit_id, const char* title) {
    char buf[MAX_PATH] = {};
    BROWSEINFOA bi{};
    bi.hwndOwner = hwnd_;
    bi.pszDisplayName = buf;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    if (LPITEMIDLIST pidl = SHBrowseForFolderA(&bi)) {
      char path[MAX_PATH] = {};
      if (SHGetPathFromIDListA(pidl, path)) { SetDlgItemTextA(hwnd_, edit_id, path); commit_dirs(); }
      CoTaskMemFree(pidl);
    }
  }

  LRESULT handle(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
      case WM_CREATE: {
        mk("STATIC", "Games", SS_LEFT, ID_LBL);
        mk("STATIC", "Cores", SS_LEFT, ID_LBL + 1);
        mk("STATIC", "BIOS", SS_LEFT, ID_LBL + 2);
        mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_DIR, WS_EX_CLIENTEDGE);
        mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, ID_BROWSE);
        mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_CDIR, WS_EX_CLIENTEDGE);
        mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, ID_CBROWSE);
        mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_SDIR, WS_EX_CLIENTEDGE);
        mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, ID_SBROWSE);
        mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, ID_CORE);
        mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_FILTER, WS_EX_CLIENTEDGE);
        SendDlgItemMessageA(h, ID_FILTER, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search"));
        mk("BUTTON", "", BS_PUSHBUTTON | WS_TABSTOP, ID_VIEW);
        mk("BUTTON", "", BS_PUSHBUTTON | WS_TABSTOP, ID_ONLINE);
        mk("BUTTON", "Detect", BS_PUSHBUTTON | WS_TABSTOP, ID_DETECT);
        mk("BUTTON", "Refresh", BS_PUSHBUTTON | WS_TABSTOP, ID_REFRESH);
        set_dir_texts();
        toggle_texts();
        layout_controls();
        SetTimer(h, 1, 30, nullptr);
        PostMessageA(h, WM_APP, 0, 0);  // scan once the window is up
        return 0;
      }
      case WM_APP: rescan(); return 0;
      case WM_APP + 1: finish_scan(static_cast<int>(w)); return 0;
      case WM_CTLCOLORSTATIC: {
        HDC sdc = reinterpret_cast<HDC>(w);
        SetTextColor(sdc, RGB(190, 198, 215));
        SetBkColor(sdc, RGB(24, 26, 32));
        static HBRUSH br = CreateSolidBrush(RGB(24, 26, 32));
        return reinterpret_cast<LRESULT>(br);
      }
      case WM_APP + 2: apply_results_names(); InvalidateRect(h, nullptr, FALSE); return 0;
      case WM_APP + 3: apply_results_art(); return 0;
      case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(l); mm->ptMinTrackSize.x = 660; mm->ptMinTrackSize.y = 420; return 0; }
      case WM_SIZE:
        layout_controls();
        relayout();
        set_scroll(scroll_);
        update_scrollbar();
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        return 0;
      case WM_EXITSIZEMOVE: case WM_DESTROY:
        if (p_ && !IsIconic(h)) { RECT r; GetWindowRect(h, &r); if (r.right - r.left > 200) { p_->win_w = static_cast<int>(r.right - r.left); p_->win_h = static_cast<int>(r.bottom - r.top); if (save_) save_(); } }
        if (m == WM_DESTROY) { KillTimer(h, 1); KillTimer(h, 2); ++gen_; stop_net(); free_art(); free_sthumbs(); hwnd_ = nullptr; }
        return 0;
      case WM_TIMER:
        if (w == 2) { KillTimer(h, 2); commit_dirs(); }
        if (w == 1 && art_pending()) { load_visible_art(3); InvalidateRect(h, nullptr, FALSE); }
        return 0;
      case WM_ERASEBKGND: return 1;
      case WM_PAINT: paint(); return 0;
      case WM_VSCROLL: {
        SCROLLINFO si{};
        si.cbSize = sizeof si;
        si.fMask = SIF_ALL;
        GetScrollInfo(h, SB_VERT, &si);
        int s = scroll_;
        switch (LOWORD(w)) {
          case SB_LINEUP: s -= 40; break;
          case SB_LINEDOWN: s += 40; break;
          case SB_PAGEUP: s -= static_cast<int>(si.nPage); break;
          case SB_PAGEDOWN: s += static_cast<int>(si.nPage); break;
          case SB_THUMBTRACK: case SB_THUMBPOSITION: s = si.nTrackPos; break;
          default: break;
        }
        set_scroll(s);
        return 0;
      }
      case WM_MOUSEWHEEL: {
        const int d = static_cast<short>(HIWORD(w));
        if (LOWORD(w) & MK_CONTROL) retile(d > 0 ? 16 : -16);
        else set_scroll(scroll_ - d / 3);
        return 0;
      }
      case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
        SetFocus(h);
        const int cx = static_cast<short>(LOWORD(l)), cy = static_cast<short>(HIWORD(l));
        const int hh = hit_header(cx, cy);
        if (hh >= 0) { if (m == WM_LBUTTONDOWN) toggle_section(views_[static_cast<std::size_t>(hh)].id); return 0; }
        const int i = hit_tile(cx, cy);
        if (i >= 0) { select(i, true); if (m == WM_LBUTTONDBLCLK) choose(i); }
        return 0;
      }
      case WM_RBUTTONUP: {
        SetFocus(h);
        const int cx = static_cast<short>(LOWORD(l)), cy = static_cast<short>(HIWORD(l));
        POINT sp{cx, cy};
        ClientToScreen(h, &sp);
        const int hh = hit_header(cx, cy);
        if (hh >= 0) { header_menu(views_[static_cast<std::size_t>(hh)], sp); return 0; }
        const int i = hit_tile(cx, cy);
        if (i >= 0) { select(i, false); tile_menu(i, sp); }
        return 0;
      }
      case WM_KEYDOWN: {
        const unsigned vk = static_cast<unsigned>(w);
        if (vk == VK_RETURN) { choose(sel_); return 0; }
        if (vk == VK_ESCAPE) { DestroyWindow(h); return 0; }
        if (vk == VK_ADD || vk == VK_OEM_PLUS || vk == VK_SUBTRACT || vk == VK_OEM_MINUS) {
          retile((vk == VK_ADD || vk == VK_OEM_PLUS) ? 16 : -16);
          return 0;
        }
        const int n = static_cast<int>(shown_.size());
        if (n == 0) return 0;
        int ni = sel_;
        if (sel_ < 0) ni = 0;
        else if (vk == VK_LEFT) ni = std::max(0, sel_ - 1);
        else if (vk == VK_RIGHT) ni = std::min(n - 1, sel_ + 1);
        else if (vk == VK_UP || vk == VK_DOWN) { const int t = tile_vertical(sel_, vk == VK_DOWN ? 1 : -1, 0); if (t >= 0) ni = t; }
        else if (vk == VK_PRIOR || vk == VK_NEXT) { const int t = tile_vertical(sel_, vk == VK_NEXT ? 1 : -1, grid_h()); if (t >= 0) ni = t; }
        else if (vk == VK_HOME) ni = 0;
        else if (vk == VK_END) ni = n - 1;
        else return 0;
        select(ni, true);
        return 0;
      }
      case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
      case WM_COMMAND: {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id == ID_BROWSE && code == BN_CLICKED) browse_folder(ID_DIR, "Choose the folder that holds your games");
        else if (id == ID_CBROWSE && code == BN_CLICKED) browse_folder(ID_CDIR, "Choose the folder that holds your libretro cores (*_libretro.dll, 32 or 64-bit)");
        else if (id == ID_SBROWSE && code == BN_CLICKED) browse_folder(ID_SDIR, "Choose the folder that holds your BIOS / firmware files");
        else if (id == ID_DETECT && code == BN_CLICKED) start_scan(true);
        else if (id == ID_VIEW && code == BN_CLICKED) { set_.view_all = !set_.view_all; save_sections(); toggle_texts(); scroll_ = 0; reselect(sel_ >= 0 && sel_ < static_cast<int>(shown_.size()) ? all_[shown_[static_cast<std::size_t>(sel_)]].path : std::string()); }
        else if (id == ID_ONLINE && code == BN_CLICKED) {
          set_.online = !set_.online; save_sections(); toggle_texts();
          if (set_.online) { for (auto& it : all_) { it.art_req = false; if (!it.art) it.art_tried = false; } for (auto& kv : sthumbs_) if (!kv.second.bmp) kv.second.tried = false; icon_req_.clear(); start_names_job(); }
          InvalidateRect(h, nullptr, FALSE);
        }
        else if (id == ID_REFRESH && code == BN_CLICKED) { commit_dirs(); rescan(); }
        else if ((id == ID_DIR || id == ID_CDIR || id == ID_SDIR) && code == EN_CHANGE) { if (!updating_) SetTimer(h, 2, 700, nullptr); }  // typed or pasted: apply once it settles
        else if (id == ID_CORE && code == CBN_SELCHANGE) {
          const int i = static_cast<int>(SendDlgItemMessageA(h, ID_CORE, CB_GETCURSEL, 0, 0));
          p_->core = i > 0 && i - 1 < static_cast<int>(cores_->cores().size()) ? file_name_of(cores_->cores()[static_cast<std::size_t>(i - 1)].file) : std::string();
          save_();
          rescan();
        } else if (id == ID_FILTER && code == EN_CHANGE) {
          filter_ = text_of(ID_FILTER);
          const std::string keep = sel_ >= 0 && sel_ < static_cast<int>(shown_.size()) ? all_[shown_[static_cast<std::size_t>(sel_)]].path : std::string();
          scroll_ = 0;
          reselect(keep);
          if (sel_ < 0) { scroll_ = 0; update_scrollbar(); }
        }
        return 0;
      }
      default: break;
    }
    return DefWindowProcA(h, m, w, l);
  }

  void toggle_texts() {
    SetDlgItemTextA(hwnd_, ID_VIEW, set_.view_all ? "View: All" : "View: Consoles");
    SetDlgItemTextA(hwnd_, ID_ONLINE, set_.online ? "Online: On" : "Online: Off");
  }
  void retile(int delta) {
    p_->tile = std::clamp(p_->tile + delta, 80, 320);
    save_();
    const std::string keep = sel_ >= 0 && sel_ < static_cast<int>(shown_.size()) ? all_[shown_[static_cast<std::size_t>(sel_)]].path : std::string();
    reselect(keep);
  }
  void header_menu(const SecView& v, POINT sp) {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, 1, v.open ? "Collapse" : "Expand");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, 2, "Set thumbnail image...");
    AppendMenuA(m, MF_STRING | (set_.thumb.count(v.id) ? 0 : MF_GRAYED), 3, "Use the default thumbnail");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, 4, "Expand all");
    AppendMenuA(m, MF_STRING, 5, "Collapse all");
    const int cmd = static_cast<int>(TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, sp.x, sp.y, 0, hwnd_, nullptr));
    DestroyMenu(m);
    const std::string id = v.id;
    if (cmd == 1) toggle_section(id);
    else if (cmd == 2) {
      char file[MAX_PATH] = {};
      OPENFILENAMEA ofn{};
      ofn.lStructSize = sizeof ofn;
      ofn.hwndOwner = hwnd_;
      ofn.lpstrFilter = "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tga;*.ico\0All files\0*.*\0";
      ofn.lpstrFile = file;
      ofn.nMaxFile = MAX_PATH;
      ofn.lpstrTitle = "Thumbnail for this console";
      ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
      if (GetOpenFileNameA(&ofn)) { set_.thumb[id] = file; save_sections(); sthumbs_[id].tried = false; InvalidateRect(hwnd_, nullptr, FALSE); }
    } else if (cmd == 3) { set_.thumb.erase(id); save_sections(); sthumbs_[id].tried = false; InvalidateRect(hwnd_, nullptr, FALSE); }
    else if (cmd == 4 || cmd == 5) {
      set_.open.clear();
      if (cmd == 4) for (const auto& sv : views_) set_.open.insert(sv.id);
      save_sections();
      reselect(std::string());
    }
  }
  void tile_menu(int i, POINT sp) {
    const Item& it = all_[shown_[static_cast<std::size_t>(i)]];
    const auto systems = assignable_systems();
    HMENU m = CreatePopupMenu(), sub = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, 1, "Play");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(sub, MF_STRING | (set_.assign.count(it.path) ? 0 : MF_CHECKED), 2999, "Automatic");
    AppendMenuA(sub, MF_SEPARATOR, 0, nullptr);
    for (std::size_t k = 0; k < systems.size(); ++k) AppendMenuA(sub, MF_STRING | (it.sec == systems[k].first && set_.assign.count(it.path) ? MF_CHECKED : 0), static_cast<UINT_PTR>(3000 + k), systems[k].second.c_str());
    AppendMenuA(m, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), (std::string("Move to console (now: ") + section_label(it.sec) + ")").c_str());
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING | MF_GRAYED, 0, ("File: " + file_name_of(it.path)).c_str());
    if (!it.clean.empty()) AppendMenuA(m, MF_STRING | MF_GRAYED, 0, ("Database name: " + it.clean).c_str());
    const int cmd = static_cast<int>(TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, sp.x, sp.y, 0, hwnd_, nullptr));
    DestroyMenu(m);
    if (cmd == 1) { choose(i); return; }
    if (cmd == 2999 || (cmd >= 3000 && cmd < 3000 + static_cast<int>(systems.size()))) {
      const std::string path = it.path;
      if (cmd == 2999) set_.assign.erase(path);
      else { set_.assign[path] = systems[static_cast<std::size_t>(cmd - 3000)].first; set_.open.insert(set_.assign[path]); }
      for (auto& x : all_) x.sec = section_of(set_, x.path, x.info.sys);
      for (auto& x : all_) if (x.path == path) { x.art_req = false; if (!x.art) x.art_tried = false; }
      save_sections();
      reselect(path);
      start_names_job();
    }
  }

  HWND hwnd_ = nullptr;
  Prefs* p_ = nullptr;
  CoreList* cores_ = nullptr;
  std::function<void()> save_;
  PickFn pick_;
  std::vector<Item> all_;
  std::vector<std::size_t> shown_;  // indexes into all_, in display order
  std::vector<POINT> pos_;          // top-left of each shown tile, in content coordinates
  std::vector<SecView> views_;
  std::map<std::string, SecThumb> sthumbs_;
  std::set<std::string> icon_req_;
  Grid tg_;
  int content_h_ = 0, vis_count_ = 0;
  Sections set_;
  bool default_open_ = false;
  std::shared_ptr<Results> res_ = std::make_shared<Results>();
  std::shared_ptr<Online> net_names_, net_art_;
  std::string filter_;
  int sel_ = -1, scroll_ = 0, gen_ = 0;
  bool scanning_ = false, updating_ = false, scan_running_ = false, last_force_ = false, again_ = false, again_force_ = false;
  Detected sc_det_;
  std::string notice_;
  std::shared_ptr<Shared> sh_ = std::make_shared<Shared>();
};

}  // namespace mapview::retro
