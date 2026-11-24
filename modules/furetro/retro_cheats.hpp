#pragma once
// Libretro cheats window: the cheat list for the running game with tick boxes, a download button (libretro-database's cht files) and an import button.
// Windows only; the cheat file handling is in retro_db.hpp.
#include "furn/ui_theme.hpp"
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "retro_db.hpp"
#include "retro_online.hpp"
#include "retro_options.hpp"

namespace mapview::retro {

/// Editor for one cheat file: a RetroArch .cht file, or a PCSX2 .pnach file (whose first line must name the game, title + serial + CRC, in the form
/// "gametitle=Final Fantasy X [SCES-50492] [941BB7D9]" - the header fields at the top write that line for you, and the file is named after the CRC).
class CheatEditor {
 public:
  using SavedFn = std::function<void(const std::string& note)>;
  ~CheatEditor() { close(); if (font_) DeleteObject(font_); }
  [[nodiscard]] bool is_open() const { return hwnd_ && IsWindow(hwnd_); }
  void close() { if (is_open()) { dirty_ = false; DestroyWindow(hwnd_); } hwnd_ = nullptr; }
  [[nodiscard]] HWND handle() const { return hwnd_; }
  /// `path` empty = a new file for the game.
  void open(const CheatGame& game, const std::string& path, SavedFn saved) {
    close();
    game_ = game; path_ = path; saved_ = std::move(saved); ps2_ = is_ps2(game_); dirty_ = false;
    init_common_controls();
    static bool reg = false;
    if (!reg) {
      WNDCLASSA wc{};
      wc.style = CS_HREDRAW | CS_VREDRAW;
      wc.lpfnWndProc = &CheatEditor::proc;
      wc.hInstance = GetModuleHandleA(nullptr);
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
      wc.lpszClassName = "FurnRetroCheatEdit";
      RegisterClassA(&wc);
      reg = true;
    }
    hwnd_ = CreateWindowExA(WS_EX_APPWINDOW, "FurnRetroCheatEdit", "Furetro - edit cheat file", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 760, 560, nullptr, nullptr,
                            GetModuleHandleA(nullptr), this);
    if (hwnd_) furn::ui::skin(hwnd_);
  }

 private:
  enum { ID_TEXT = 401, ID_PATH = 402, ID_TL = 403, ID_T = 404, ID_SL = 405, ID_S = 406, ID_CL = 407, ID_C = 408, ID_HDR = 409, ID_ADD = 410, ID_SAVE = 411, ID_SAVEAS = 412, ID_CLOSE = 413, ID_STATUS = 414 };
  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    CheatEditor* c = nullptr;
    if (m == WM_NCCREATE) {
      c = static_cast<CheatEditor*>(reinterpret_cast<CREATESTRUCTA*>(l)->lpCreateParams);
      SetWindowLongPtrA(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
      c->hwnd_ = h;
    } else c = reinterpret_cast<CheatEditor*>(GetWindowLongPtrA(h, GWLP_USERDATA));
    return c ? c->handle_msg(h, m, w, l) : DefWindowProcA(h, m, w, l);
  }
  HWND mk(const char* cls, const char* text, DWORD style, int id, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  }
  std::string get_text(int id) const {
    HWND c = GetDlgItem(hwnd_, id);
    const int n = GetWindowTextLengthA(c);
    std::string s(static_cast<std::size_t>(n) + 1, '\0');
    GetWindowTextA(c, s.data(), n + 1);
    s.resize(static_cast<std::size_t>(n));
    return s;
  }
  static std::string to_crlf(const std::string& in) {
    std::string o;
    for (std::size_t i = 0; i < in.size(); ++i) {
      if (in[i] == '\r') { if (i + 1 < in.size() && in[i + 1] == '\n') ++i; o += "\r\n"; }
      else if (in[i] == '\n') o += "\r\n";
      else o += in[i];
    }
    return o;
  }
  void set_body(const std::string& t) {
    loading_ = true;
    SetWindowTextA(GetDlgItem(hwnd_, ID_TEXT), to_crlf(t).c_str());
    loading_ = false;
  }
  void status(const std::string& t) { SetDlgItemTextA(hwnd_, ID_STATUS, t.c_str()); }
  void show_path() {
    SetDlgItemTextA(hwnd_, ID_PATH, (path_.empty() ? std::string("New file (not saved yet) - it will be written to ") + default_path() : path_).c_str());
  }
  static bool crc_ok(const std::string& s) {
    if (s.size() != 8) return false;
    for (char c : s) if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    return true;
  }
  std::string crc_field() const { std::string c = trim_ws(get_text(ID_C)); for (auto& ch : c) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch))); return c; }
  /// Where a new file goes: PCSX2 loads <CRC>.pnach or <SERIAL>_<CRC>.pnach from its cheat folder; RetroArch-style cheats are named after the game.
  std::string default_path() const {
    if (ps2_) {
      const std::string c = crc_field(), ser = trim_ws(get_text(ID_S));
      const std::string stem = crc_ok(c) ? (ser.empty() ? c : ser + "_" + c) : "(enter the CRC)";
      return pnach_dir(game_) + "\\" + stem + ".pnach";
    }
    const std::string name = !game_.clean.empty() ? game_.clean : stem_of(game_.rom);
    return cheat_dir_for(game_) + "\\" + ascii_file_name(name) + ".cht";
  }
  void layout() {
    RECT c;
    GetClientRect(hwnd_, &c);
    const int w = c.right, h = c.bottom;
    const int hdr = ps2_ ? 58 : 0;
    HDWP d = BeginDeferWindowPos(16);
    auto mv = [&](int id, int x, int y, int cw, int ch) { HWND k = GetDlgItem(hwnd_, id); if (k) d = DeferWindowPos(d, k, nullptr, x, y, cw, ch, SWP_NOZORDER | SWP_NOACTIVATE); };
    mv(ID_PATH, 10, 8, w - 20, 18);
    if (ps2_) {
      mv(ID_TL, 10, 34, 40, 20);
      mv(ID_T, 52, 31, std::max(100, w - 52 - 10), 22);
      mv(ID_SL, 10, 62, 40, 20);
      mv(ID_S, 52, 59, 120, 22);
      mv(ID_CL, 182, 62, 34, 20);
      mv(ID_C, 218, 59, 100, 22);
      mv(ID_HDR, 328, 58, 190, 26);
    }
    const int top = 30 + hdr + (ps2_ ? 6 : 0);
    mv(ID_TEXT, 10, top, w - 20, std::max(60, h - top - 78));
    mv(ID_STATUS, 10, h - 70, w - 20, 34);
    mv(ID_ADD, 10, h - 34, 130, 28);
    mv(ID_SAVE, w - 10 - 90 - 6 - 100 - 6 - 80, h - 34, 80, 28);
    mv(ID_SAVEAS, w - 10 - 90 - 6 - 100, h - 34, 100, 28);
    mv(ID_CLOSE, w - 10 - 90, h - 34, 90, 28);
    if (d) EndDeferWindowPos(d);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);  // no leftovers of the old layout
  }
  /// PlayStation 2: fills the header fields from the game and from any existing file's gametitle line.
  void init_header(const std::string& existing) {
    std::string title = game_.title, serial, crc = game_.crc;
    const PnachInfo info = parse_pnach(existing);
    if (!info.title.empty()) { title = info.title; const std::size_t b = title.find(" ["); if (b != std::string::npos && b > 0) title.resize(b); const std::size_t pa = title.find(" ("); if (pa != std::string::npos && pa > 0) title.resize(pa); }
    if (!info.serial.empty()) serial = info.serial;
    if (!info.crc.empty() && crc.empty()) crc = info.crc;
    std::string how;
    if (serial.empty()) serial = game_.serial;
    if (game_.ids_from_log && !game_.crc.empty()) how = "CRC and serial taken from PCSX2's log of the last time this game ran.";
    const DiscBoot b = disc_boot(disc_data_file(game_.rom), true);
    if (serial.empty()) serial = b.serial;
    if (b.crc_ok) { char hx[16]; std::snprintf(hx, sizeof hx, "%08X", b.elf_crc); if (crc.empty() || crc != hx) { if (!crc.empty() && info.crc == crc) how = " The CRC in the file differs from the one computed from the disc."; crc = hx; } how = "CRC computed from the disc image (" + b.boot_file + ")." + how; }
    if (crc.empty() && !path_.empty()) { const std::string stem = stem_of(path_); const std::size_t u = stem.rfind('_'); const std::string c = u == std::string::npos ? stem : stem.substr(u + 1); if (crc_ok(c)) { crc = c; how = "CRC taken from the file name."; } }
    if (crc.empty()) how = "The CRC could not be worked out automatically (compressed disc image that has not been played yet?). Start the game once and reopen this window, or type it in: it is the 8-digit code PCSX2 prints in its log when the game starts (\"... CRC=...\"), or the name of any .pnach file for this game.";
    SetDlgItemTextA(hwnd_, ID_T, title.c_str());
    SetDlgItemTextA(hwnd_, ID_S, serial.c_str());
    SetDlgItemTextA(hwnd_, ID_C, crc.c_str());
    hdr_note_ = how;
  }
  /// The edit box's text with the header line rewritten from the fields (PlayStation 2).
  bool sync_header() {
    if (!ps2_) return true;
    const std::string crc = crc_field();
    if (!crc_ok(crc)) { MessageBoxA(hwnd_, "The CRC must be 8 hexadecimal digits (for example 941BB7D9).\nPCSX2 only loads a cheat file for the game whose CRC it carries.", "Furetro - cheat file", MB_OK | MB_ICONINFORMATION); return false; }
    std::string title = trim_ws(get_text(ID_T));
    if (title.empty()) title = game_.title;
    const std::string t = pnach_set_header(get_text(ID_TEXT), pnach_header_line(title, trim_ws(get_text(ID_S)), crc));
    const std::string before = get_text(ID_TEXT);
    set_body(t);
    if (to_crlf(t) != before) dirty_ = true;
    return true;
  }
  bool write(const std::string& path) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::string text = get_text(ID_TEXT);
    std::ofstream o(path, std::ios::binary | std::ios::trunc);
    if (!o) return false;
    o.write(text.data(), static_cast<std::streamsize>(text.size()));
    o.close();
    return !o.fail();
  }
  bool save(bool as) {
    if (!sync_header()) return false;
    std::string target = path_;
    if (as) {
      char buf[MAX_PATH] = {};
      const std::string init = path_.empty() ? default_path() : path_;
      std::snprintf(buf, sizeof buf, "%s", file_name_of(init).c_str());
      const std::string dir = dir_of(init);
      OPENFILENAMEA ofn{};
      ofn.lStructSize = sizeof ofn; ofn.hwndOwner = hwnd_; ofn.lpstrFile = buf; ofn.nMaxFile = MAX_PATH; ofn.lpstrInitialDir = dir.c_str();
      ofn.lpstrFilter = ps2_ ? "PCSX2 cheat files (*.pnach)\0*.pnach\0" : "Cheat files (*.cht)\0*.cht\0";
      ofn.lpstrDefExt = ps2_ ? "pnach" : "cht";
      ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
      if (!GetSaveFileNameA(&ofn)) return false;
      target = buf;
    } else if (target.empty()) target = default_path();
    if (ps2_ && !pnach_name_ok(stem_of(target)) && !as) {  // a name PCSX2 would not load: use the CRC name instead
      const std::string c = crc_field(), ser = trim_ws(get_text(ID_S));
      target = pnach_dir(game_) + "\\" + (ser.empty() ? c : ser + "_" + c) + ".pnach";
    }
    if (!write(target)) { status("Could not write " + target); return false; }
    path_ = target;
    dirty_ = false;
    show_path();
    std::string note = "Saved " + target + ".";
    if (ps2_ && !pnach_name_ok(stem_of(target))) note += " Note: PCSX2 only loads .pnach files named <CRC>.pnach or <SERIAL>_<CRC>.pnach.";
    if (ps2_) note += " PCSX2 reads cheat files when the game starts, so restart it.";
    status(note);
    if (saved_) saved_(note);
    if (is_open()) { set_body(read_text_file(path_, 1u << 22)); dirty_ = false; status(note); }  // the cheats window may have rewritten the file (tick marks): show what is on disk
    return true;
  }
  void add_cheat() {
    if (ps2_) {
      std::string t = get_text(ID_TEXT);
      if (!t.empty() && t.back() != '\n') t += "\r\n";
      t += "\r\n[New cheat]\r\nauthor=\r\ndescription=\r\npatch=1,EE,00000000,extended,00000000\r\n";
      set_body(t);
    } else set_body(cht_add_cheat(get_text(ID_TEXT), "New cheat", "00000000 0000"));
    dirty_ = true;
    HWND e = GetDlgItem(hwnd_, ID_TEXT);
    SendMessageA(e, EM_SETSEL, 0x7FFFFFFF, 0x7FFFFFFF);
    SendMessageA(e, EM_SCROLLCARET, 0, 0);
    SetFocus(e);
    status(ps2_ ? "Added a template cheat at the end: give it a name in [brackets] and put the address and value in the patch= line (patch=place,cpu,address,type,value)." : "Added a template cheat at the end: set its name and its code (several codes in one cheat are joined with +).");
  }
  bool confirm_close() {
    if (!dirty_) return true;
    const int r = MessageBoxA(hwnd_, "Save the changes to this cheat file?", "Furetro - cheat file", MB_YESNOCANCEL | MB_ICONQUESTION);
    if (r == IDCANCEL) return false;
    if (r == IDYES) return save(false);
    return true;
  }
  LRESULT handle_msg(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
      case WM_CREATE: {
        LOGFONTA lf{};
        lf.lfHeight = -14; lf.lfCharSet = DEFAULT_CHARSET; std::snprintf(lf.lfFaceName, sizeof lf.lfFaceName, "Consolas");
        font_ = CreateFontIndirectA(&lf);
        mk("STATIC", "", SS_LEFT | SS_PATHELLIPSIS | SS_NOPREFIX, ID_PATH);
        if (ps2_) {
          mk("STATIC", "Title:", SS_LEFT, ID_TL);
          mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_T, WS_EX_CLIENTEDGE);
          mk("STATIC", "Serial:", SS_LEFT, ID_SL);
          mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_S, WS_EX_CLIENTEDGE);
          mk("STATIC", "CRC:", SS_LEFT, ID_CL);
          mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_C, WS_EX_CLIENTEDGE);
          mk("BUTTON", "Write gametitle line", BS_PUSHBUTTON | WS_TABSTOP, ID_HDR);
        }
        HWND t = mk("EDIT", "", ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP, ID_TEXT, WS_EX_CLIENTEDGE);
        SendMessageA(t, EM_SETLIMITTEXT, 0x7FFFFFF, 0);
        if (font_) SendMessageA(t, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
        mk("STATIC", "", SS_LEFT, ID_STATUS);
        mk("BUTTON", "Add cheat", BS_PUSHBUTTON | WS_TABSTOP, ID_ADD);
        mk("BUTTON", "Save", BS_PUSHBUTTON | WS_TABSTOP, ID_SAVE);
        mk("BUTTON", "Save as...", BS_PUSHBUTTON | WS_TABSTOP, ID_SAVEAS);
        mk("BUTTON", "Close", BS_PUSHBUTTON | WS_TABSTOP, ID_CLOSE);
        std::string body;
        if (!path_.empty()) { body = read_text_file(path_, 1u << 22); }
        if (ps2_) init_header(body);
        if (path_.empty()) {
          if (ps2_) body = "";  // the header line is written from the fields below when saved; start with a template cheat
          else body = "cheats = 1\r\n\r\ncheat0_desc = \"New cheat\"\r\ncheat0_code = \"00000000 0000\"\r\ncheat0_enable = false\r\n";
        }
        set_body(body);
        if (ps2_ && path_.empty()) {
          const std::string crc = crc_field();
          std::string title = trim_ws(get_text(ID_T));
          set_body(pnach_header_line(title.empty() ? game_.title : title, trim_ws(get_text(ID_S)), crc_ok(crc) ? crc : std::string("XXXXXXXX")) +
                   "\r\n\r\n[New cheat]\r\nauthor=\r\ndescription=\r\npatch=1,EE,00000000,extended,00000000\r\n");
          dirty_ = true;
        }
        layout();
        show_path();
        status(ps2_ ? hdr_note_ : std::string());
        return 0;
      }
      case WM_SIZE: if (w != SIZE_MINIMIZED) layout(); return 0;
      case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(l); mm->ptMinTrackSize.x = 520; mm->ptMinTrackSize.y = 360; return 0; }
      case WM_COMMAND: {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id == ID_TEXT && code == EN_CHANGE && !loading_) dirty_ = true;
        else if ((id == ID_T || id == ID_S || id == ID_C) && code == EN_CHANGE) { if (id != ID_T && path_.empty()) show_path(); }
        else if (id == ID_HDR) { if (sync_header()) status("The gametitle line now reads: " + pnach_header_line(trim_ws(get_text(ID_T)), trim_ws(get_text(ID_S)), crc_field())); }
        else if (id == ID_ADD) add_cheat();
        else if (id == ID_SAVE) save(false);
        else if (id == ID_SAVEAS) save(true);
        else if (id == ID_CLOSE) { if (confirm_close()) { dirty_ = false; DestroyWindow(h); } }
        return 0;
      }
      case WM_CLOSE: if (confirm_close()) { dirty_ = false; DestroyWindow(h); } return 0;
      case WM_DESTROY: hwnd_ = nullptr; return 0;
      default: break;
    }
    return DefWindowProcA(h, m, w, l);
  }
  HWND hwnd_ = nullptr;
  HFONT font_ = nullptr;
  CheatGame game_;
  std::string path_, hdr_note_;
  SavedFn saved_;
  bool ps2_ = false, dirty_ = false, loading_ = false;
};

class CheatsWindow {
 public:
  using ApplyFn = std::function<void(const std::vector<Cheat>&)>;
  using FolderFn = std::function<void(const std::string&)>;  // called when the search folder changes (so it can be remembered)
  ~CheatsWindow() { close(); }
  [[nodiscard]] bool is_open() const { return hwnd_ && IsWindow(hwnd_); }
  void close() { editor_.close(); if (is_open()) DestroyWindow(hwnd_); hwnd_ = nullptr; }
  /// `apply` is called with the full list whenever a tick box changes (it gives the codes to the running core).
  void open(const CheatGame& game, bool online, ApplyFn apply, const std::string& folder = std::string(), FolderFn save_folder = nullptr,
            const std::string& pnach_folder = std::string(), FolderFn save_pnach_folder = nullptr) {
    editor_.close();
    if (is_open()) DestroyWindow(hwnd_);
    game_ = game; online_ = online; apply_ = std::move(apply); folder_ = folder; save_folder_ = std::move(save_folder); pfolder_ = pnach_folder; save_pfolder_ = std::move(save_pnach_folder);
    init_common_controls();
    static bool reg = false;
    if (!reg) {
      WNDCLASSA wc{};
      wc.style = CS_HREDRAW | CS_VREDRAW;  // a resize repaints the whole window: nothing of the old layout is left behind
      wc.lpfnWndProc = &CheatsWindow::proc;
      wc.hInstance = GetModuleHandleA(nullptr);
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
      wc.lpszClassName = "FurnRetroCheats";
      RegisterClassA(&wc);
      reg = true;
    }
    cheats_ = load_game_cheats(game_);
    state_ = std::make_shared<Shared>();
    hwnd_ = CreateWindowExA(WS_EX_APPWINDOW, "FurnRetroCheats", "Furetro - cheats", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 640, 480, nullptr, nullptr,
                            GetModuleHandleA(nullptr), this);
    if (hwnd_) furn::ui::skin(hwnd_);
  }

 private:
  struct Shared { std::atomic<bool> alive{true}; std::mutex mu; std::string result_text; bool got_file = false; };
  enum { ID_LIST = 301, ID_DOWNLOAD = 302, ID_IMPORT = 303, ID_ALL_OFF = 304, ID_INFO = 305, ID_DIR = 306, ID_BROWSE = 307, ID_SEARCH = 308, ID_DIRL = 309, ID_PDIRL = 310, ID_PDIR = 311, ID_PBROWSE = 312, ID_PSEARCH = 313, ID_EDIT = 314, WM_DONE = WM_APP + 5 };

  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    CheatsWindow* c = nullptr;
    if (m == WM_NCCREATE) {
      c = static_cast<CheatsWindow*>(reinterpret_cast<CREATESTRUCTA*>(l)->lpCreateParams);
      SetWindowLongPtrA(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(c));
      c->hwnd_ = h;
    } else c = reinterpret_cast<CheatsWindow*>(GetWindowLongPtrA(h, GWLP_USERDATA));
    return c ? c->handle(h, m, w, l) : DefWindowProcA(h, m, w, l);
  }
  HWND mk(const char* cls, const char* text, DWORD style, int id, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  }
  void layout() {
    RECT c;
    GetClientRect(hwnd_, &c);
    const int w = c.right, h = c.bottom;
    HDWP d = BeginDeferWindowPos(20);
    auto mv = [&](int id, int x, int y, int cw, int ch) { HWND k = GetDlgItem(hwnd_, id); if (k) d = DeferWindowPos(d, k, nullptr, x, y, cw, ch, SWP_NOZORDER | SWP_NOACTIVATE); };
    mv(ID_INFO, 10, 8, w - 20, 36);
    const int ex = is_ps2(game_) ? 32 : 0;  // PlayStation 2 games get a second folder row (.pnach) below the first
    mv(ID_LIST, 10, 48, w - 20, std::max(40, h - 48 - 80 - ex));
    mv(ID_DIRL, 10, h - 72 - ex, 90, 22);
    mv(ID_DIR, 102, h - 74 - ex, std::max(80, w - 102 - 10 - 34 - 6 - 110 - 6), 22);
    mv(ID_BROWSE, w - 10 - 110 - 6 - 34, h - 75 - ex, 34, 24);
    mv(ID_SEARCH, w - 10 - 110, h - 75 - ex, 110, 24);
    if (ex) {
      mv(ID_PDIRL, 10, h - 72, 90, 22);
      mv(ID_PDIR, 102, h - 74, std::max(80, w - 102 - 10 - 34 - 6 - 110 - 6), 22);
      mv(ID_PBROWSE, w - 10 - 110 - 6 - 34, h - 75, 34, 24);
      mv(ID_PSEARCH, w - 10 - 110, h - 75, 110, 24);
    }
    mv(ID_DOWNLOAD, 10, h - 36, 180, 28);
    mv(ID_IMPORT, 198, h - 36, 130, 28);
    mv(ID_ALL_OFF, 336, h - 36, 110, 28);
    mv(ID_EDIT, 454, h - 36, 150, 28);
    if (d) EndDeferWindowPos(d);
    HWND lv = GetDlgItem(hwnd_, ID_LIST);
    const int cw = std::max(120, w - 20 - 24);
    ListView_SetColumnWidth(lv, 0, cw * 6 / 10);
    ListView_SetColumnWidth(lv, 1, cw * 4 / 10);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
  }
  void set_info(const std::string& extra = std::string()) {
    std::string t = "Cheats for " + game_.title + ": " + std::to_string(cheats_.size()) + (is_ps2(game_) ? " cheat(s) from the .pnach files in system\\pcsx2\\cheats. Tick the ones you want (an unticked cheat has its lines commented out in the file); PCSX2 reads them when the game starts, so restart it after changing." : " code(s). Tick the ones you want; they apply at once and are remembered for this game.");
    if (!extra.empty()) t += "\n" + extra;
    SetDlgItemTextA(hwnd_, ID_INFO, t.c_str());
  }
  void fill() {
    HWND lv = GetDlgItem(hwnd_, ID_LIST);
    filling_ = true;
    ListView_DeleteAllItems(lv);
    for (std::size_t i = 0; i < cheats_.size(); ++i) {
      LVITEMA it{};
      it.mask = LVIF_TEXT;
      it.iItem = static_cast<int>(i);
      it.pszText = const_cast<char*>(cheats_[i].desc.c_str());
      const int idx = static_cast<int>(SendMessageA(lv, LVM_INSERTITEMA, 0, reinterpret_cast<LPARAM>(&it)));
      ListView_SetItemText(lv, idx, 1, const_cast<char*>(cheats_[i].code.c_str()));
      ListView_SetCheckState(lv, idx, cheats_[i].enabled);
    }
    filling_ = false;
  }
  void changed() {
    save_game_cheat_choices(game_, cheats_);
    if (apply_) apply_(cheats_);
  }
  void download() {
    if (is_ps2(game_)) { set_info("PlayStation 2 cheats are .pnach files - libretro has no online list for them. Search a folder that holds them, or Import one."); return; }
    if (game_.db.empty()) { set_info("This game's console is not known, so libretro has no cheat folder for it. Right-click the game in the game picker and move it to its console first, or use Import."); return; }
    if (!online_) { set_info("Online features are switched off (the Online button in the game picker)."); return; }
    EnableWindow(GetDlgItem(hwnd_, ID_DOWNLOAD), FALSE);
    set_info("Downloading...");
    auto st = state_;
    HWND hw = hwnd_;
    const CheatGame g = game_;
    std::thread([st, hw, g] {
      std::string msg;
      bool ok = false;
      try { ok = fetch_cheats(g, msg); } catch (...) { msg = "Something went wrong while downloading."; }
      { std::lock_guard<std::mutex> lk(st->mu); st->result_text = msg; st->got_file = ok; }
      if (st->alive) PostMessageA(hw, WM_DONE, 0, 0);
    }).detach();
  }
  /// The cheat file names libretro-database has for a console (cached for 30 days; asks GitHub's API for the folder listing).
  static std::vector<std::string> cheat_index(const CheatGame& g, std::string& why) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string cache = g.cheats_dir + "\\_index\\" + ascii_file_name(g.db) + ".txt";
    std::vector<std::string> files;
    if (fs::exists(cache, ec)) {
      const auto age = fs::file_time_type::clock::now() - fs::last_write_time(cache, ec);
      if (!ec && age < std::chrono::hours(24 * 30)) {
        std::ifstream f(cache);
        std::string l;
        while (std::getline(f, l)) if (!l.empty()) files.push_back(l);
        if (!files.empty()) return files;
      }
    }
    std::string top, tree;
    int st = http_get("https://api.github.com/repos/libretro/libretro-database/contents/cht?ref=master", top, 8u << 20);
    if (st != 200) { why = st == 403 ? "GitHub is limiting requests from this connection right now" : (st == 0 ? "could not reach GitHub" : "GitHub answered " + std::to_string(st)); return {}; }
    const std::string sha = json_sha_of(top, g.db);
    if (sha.empty()) { why = "libretro-database has no cheat folder called \"" + g.db + "\""; return {}; }
    st = http_get("https://api.github.com/repos/libretro/libretro-database/git/trees/" + sha, tree, 32u << 20);
    if (st != 200) { why = "could not read the cheat folder listing (" + std::to_string(st) + ")"; return {}; }
    files = json_cht_paths(tree);
    if (!files.empty()) {
      fs::create_directories(fs::path(cache).parent_path(), ec);
      std::ofstream f(cache, std::ios::trunc);
      for (const auto& x : files) f << x << "\n";
    }
    return files;
  }
  /// Downloads every cheat file the database has for the game (one per cheat device). True if at least one arrived.
  static bool fetch_cheats(const CheatGame& g, std::string& msg) {
    namespace fs = std::filesystem;
    std::string why;
    const auto names = cheat_names(g);
    std::vector<std::string> want;
    const auto index = cheat_index(g, why);
    if (!index.empty()) want = match_cheat_files(index, names);
    if (want.empty() && index.empty()) {  // no listing: guess the usual device suffixes
      for (const auto& n : names) for (const char* dev : {"GameShark", "Game Buster", "Action Replay", "Codebreaker", "Xploder"}) want.push_back(strip_disc(n) + " (" + dev + ")");
    }
    int got = 0, offline = 0;
    std::string devices;
    for (const auto& f : want) {
      const std::string base = lower(extension_of(f)) == "cht" ? stem_of(f) : f;
      const std::string dest = cheat_dir_for(g) + "\\" + ascii_file_name(base) + ".cht";
      const int code = http_download(cheat_url(g.db, base), dest);
      if (code == 200) { ++got; std::string dev; strip_device(base, &dev); devices += (devices.empty() ? "" : ", ") + (dev.empty() ? std::string("unlabelled") : dev); }
      else if (code == 0) ++offline;
    }
    if (got > 0) { msg = "Downloaded " + std::to_string(got) + " cheat file(s) (" + devices + ")."; return true; }
    if (offline > 0 && !want.empty() && offline == static_cast<int>(want.size())) msg = "Could not reach the libretro servers (are you online?).";
    else if (!index.empty()) msg = "libretro-database has no cheats for \"" + (names.empty() ? std::string() : names[0]) + "\" in " + g.db + ". You can Import a .cht file yourself.";
    else msg = "Could not look up the cheat list (" + why + ") and the usual file names were not found. You can Import a .cht file yourself.";
    return false;
  }
  /// Searches the chosen folder (and its sub-folders) for this game's .cht files and copies the matches into the game's cheat list.
  void search_folder() {
    char buf[1024] = {};
    GetDlgItemTextA(hwnd_, ID_DIR, buf, sizeof buf);
    folder_ = buf;
    while (!folder_.empty() && (folder_.back() == ' ' || folder_.back() == '"')) folder_.pop_back();
    while (!folder_.empty() && (folder_.front() == ' ' || folder_.front() == '"')) folder_.erase(0, 1);
    if (save_folder_) save_folder_(folder_);
    std::string note;
    const int n = search_cheat_folder(game_, folder_, note);
    if (n > 0) reload(note); else set_info(note);
  }
  /// PlayStation 2: searches the chosen folder for this game's .pnach files and puts them where PCSX2 reads them.
  void search_pnach() {
    char buf[1024] = {};
    GetDlgItemTextA(hwnd_, ID_PDIR, buf, sizeof buf);
    pfolder_ = buf;
    while (!pfolder_.empty() && (pfolder_.back() == ' ' || pfolder_.back() == '"')) pfolder_.pop_back();
    while (!pfolder_.empty() && (pfolder_.front() == ' ' || pfolder_.front() == '"')) pfolder_.erase(0, 1);
    if (save_pfolder_) save_pfolder_(pfolder_);
    std::string note;
    if (lower(pfolder_) == lower(pnach_dir(game_))) { reload("Showing the .pnach files in PCSX2's own cheat folder."); return; }
    const int n = search_pnach_folder(game_, pfolder_, note);
    if (n > 0) reload(note); else set_info(note);
  }
  void browse_pnach_folder() {
    char buf[MAX_PATH] = {};
    BROWSEINFOA bi{};
    bi.hwndOwner = hwnd_; bi.pszDisplayName = buf; bi.lpszTitle = "Choose a folder that holds .pnach cheat files (sub-folders are searched too)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    if (LPITEMIDLIST pidl = SHBrowseForFolderA(&bi)) {
      char path[MAX_PATH] = {};
      if (SHGetPathFromIDListA(pidl, path)) { SetDlgItemTextA(hwnd_, ID_PDIR, path); CoTaskMemFree(pidl); search_pnach(); return; }
      CoTaskMemFree(pidl);
    }
  }
  void browse_folder() {
    char buf[MAX_PATH] = {};
    BROWSEINFOA bi{};
    bi.hwndOwner = hwnd_; bi.pszDisplayName = buf; bi.lpszTitle = "Choose a folder that holds .cht cheat files (sub-folders are searched too)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    if (LPITEMIDLIST pidl = SHBrowseForFolderA(&bi)) {
      char path[MAX_PATH] = {};
      if (SHGetPathFromIDListA(pidl, path)) { SetDlgItemTextA(hwnd_, ID_DIR, path); CoTaskMemFree(pidl); search_folder(); return; }
      CoTaskMemFree(pidl);
    }
  }
  void import_file() {
    char file[MAX_PATH] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = is_ps2(game_) ? "PCSX2 cheat files (*.pnach)\0*.pnach\0All files\0*.*\0" : "Cheat files (*.cht)\0*.cht\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = "Import a RetroArch cheat file";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameA(&ofn)) return;
    std::error_code ec;
    if (is_ps2(game_)) {  // .pnach: copy it into PCSX2's cheat folder under a name PCSX2 loads
      const PnachInfo info = parse_pnach(read_text_file(file, 1u << 16));
      std::string stem = stem_of(file_name_of(file));
      if (!pnach_name_ok(stem)) { if (!info.serial.empty() && !info.crc.empty()) stem = info.serial + "_" + info.crc; else if (!info.crc.empty()) stem = info.crc; }
      std::filesystem::create_directories(pnach_dir(game_), ec);
      std::filesystem::copy_file(file, pnach_dir(game_) + "\\" + stem + ".pnach", std::filesystem::copy_options::overwrite_existing, ec);
      reload(ec ? "Could not copy that file." : pnach_name_ok(stem) ? "Imported." : "Imported, but its name is not a CRC: PCSX2 only loads files named for the game's CRC (e.g. 5A5AD3D4.pnach).");
      return;
    }
    const std::string name = !game_.clean.empty() ? game_.clean : stem_of(game_.rom);
    std::filesystem::create_directories(cheat_dir_for(game_), ec);
    std::filesystem::copy_file(file, cheat_dir_for(game_) + "\\" + ascii_file_name(name) + ".cht", std::filesystem::copy_options::overwrite_existing, ec);
    reload(ec ? "Could not copy that file." : "Imported.");
  }
  /// The "Edit cheat file..." button: the game's existing cheat files, any other file, or a new file for this game.
  void edit_menu() {
    std::vector<std::string> files;
    if (is_ps2(game_)) {
      for (const auto& c : cheats_) { const std::size_t bar = c.code.rfind('|'); const std::string f = bar == std::string::npos ? c.code : c.code.substr(0, bar); if (!f.empty() && std::find(files.begin(), files.end(), f) == files.end()) files.push_back(f); }
    } else files = local_cheat_files(game_);
    if (files.size() > 12) files.resize(12);
    HMENU m = CreatePopupMenu();
    for (std::size_t i = 0; i < files.size(); ++i) AppendMenuA(m, MF_STRING, 1000 + i, ("Edit " + file_name_of(files[i])).c_str());
    if (!files.empty()) AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, 1100, "Edit another file...");
    AppendMenuA(m, MF_STRING, 1101, is_ps2(game_) ? "New .pnach file for this game..." : "New cheat file for this game...");
    RECT r;
    GetWindowRect(GetDlgItem(hwnd_, ID_EDIT), &r);
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_BOTTOMALIGN, r.left, r.top, 0, hwnd_, nullptr);
    DestroyMenu(m);
    std::string path;
    if (cmd >= 1000 && cmd < 1000 + static_cast<int>(files.size())) path = files[static_cast<std::size_t>(cmd - 1000)];
    else if (cmd == 1100) {
      char buf[MAX_PATH] = {};
      const std::string dir = is_ps2(game_) ? pnach_dir(game_) : cheat_dir_for(game_);
      OPENFILENAMEA ofn{};
      ofn.lStructSize = sizeof ofn; ofn.hwndOwner = hwnd_; ofn.lpstrFile = buf; ofn.nMaxFile = MAX_PATH; ofn.lpstrInitialDir = dir.c_str();
      ofn.lpstrFilter = is_ps2(game_) ? "PCSX2 cheat files (*.pnach)\0*.pnach\0All files\0*.*\0" : "Cheat files (*.cht)\0*.cht\0All files\0*.*\0";
      ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
      if (!GetOpenFileNameA(&ofn)) return;
      path = buf;
    } else if (cmd != 1101) return;
    editor_.open(game_, path, [this](const std::string& note) { reload(note); });
  }
  void reload(const std::string& note) {
    cheats_ = load_game_cheats(game_);
    fill();
    set_info(note);
    if (apply_) apply_(cheats_);
  }
  LRESULT handle(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
      case WM_CREATE: {
        mk("STATIC", "", SS_LEFT, ID_INFO);
        HWND lv = mk("SysListView32", "", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_BORDER, ID_LIST);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        LVCOLUMNA col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.cx = 300; col.pszText = const_cast<char*>("Cheat");
        SendMessageA(lv, LVM_INSERTCOLUMNA, 0, reinterpret_cast<LPARAM>(&col));
        col.cx = 200; col.pszText = const_cast<char*>("Code");
        SendMessageA(lv, LVM_INSERTCOLUMNA, 1, reinterpret_cast<LPARAM>(&col));
        mk("BUTTON", "Download from libretro", BS_PUSHBUTTON | WS_TABSTOP, ID_DOWNLOAD);
        mk("BUTTON", "Import .cht file...", BS_PUSHBUTTON | WS_TABSTOP, ID_IMPORT);
        mk("BUTTON", "All off", BS_PUSHBUTTON | WS_TABSTOP, ID_ALL_OFF);
        mk("BUTTON", "Edit cheat file...", BS_PUSHBUTTON | WS_TABSTOP, ID_EDIT);
        mk("STATIC", "Cheat folder:", SS_LEFT, ID_DIRL);
        mk("EDIT", folder_.c_str(), ES_AUTOHSCROLL | WS_TABSTOP, ID_DIR, WS_EX_CLIENTEDGE);
        mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, ID_BROWSE);
        mk("BUTTON", "Search folder", BS_PUSHBUTTON | WS_TABSTOP, ID_SEARCH);
        if (is_ps2(game_)) {
          mk("STATIC", "PS2 .pnach folder:", SS_LEFT, ID_PDIRL);
          mk("EDIT", (pfolder_.empty() ? pnach_dir(game_) : pfolder_).c_str(), ES_AUTOHSCROLL | WS_TABSTOP, ID_PDIR, WS_EX_CLIENTEDGE);
          mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, ID_PBROWSE);
          mk("BUTTON", "Search folder", BS_PUSHBUTTON | WS_TABSTOP, ID_PSEARCH);
        }
        layout();
        fill();
        std::string extra;
        if (cheats_.empty()) extra = "No cheat file yet - press Download (names are matched against libretro-database), search a folder you keep cheat files in, or Import your own.";
        if (is_ps2(game_)) {
          if (cheats_.empty()) extra = "No .pnach file for this game in PCSX2's cheat folder yet - search a folder that holds .pnach files below, or Import one.";
          if (!pfolder_.empty() && lower(pfolder_) != lower(pnach_dir(game_))) {
            std::string note;
            if (search_pnach_folder(game_, pfolder_, note) > 0) { cheats_ = load_game_cheats(game_); fill(); extra = note; }
          }
        } else if (cheats_.empty() && !folder_.empty()) {  // a folder is remembered: look there first
          std::string note;
          if (search_cheat_folder(game_, folder_, note) > 0) { cheats_ = load_game_cheats(game_); fill(); if (apply_) apply_(cheats_); extra = note; }
          else extra = note + " Press Download or Import, or pick another folder.";
        }
        set_info(extra);
        return 0;
      }
      case WM_SIZE: if (w != SIZE_MINIMIZED) layout(); return 0;
      case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(l); mm->ptMinTrackSize.x = 640; mm->ptMinTrackSize.y = 360; return 0; }
      case WM_DONE: {
        std::string msg;
        bool got;
        { std::lock_guard<std::mutex> lk(state_->mu); msg = state_->result_text; got = state_->got_file; }
        EnableWindow(GetDlgItem(h, ID_DOWNLOAD), TRUE);
        if (got) reload(msg); else set_info(msg);
        return 0;
      }
      case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(l);
        if (nm->idFrom == ID_LIST && nm->code == LVN_ITEMCHANGED && !filling_) {
          auto* lv = reinterpret_cast<NMLISTVIEW*>(l);
          if ((lv->uChanged & LVIF_STATE) && lv->iItem >= 0 && static_cast<std::size_t>(lv->iItem) < cheats_.size() && ((lv->uOldState ^ lv->uNewState) & LVIS_STATEIMAGEMASK)) {
            const bool on = ((lv->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;
            if (cheats_[static_cast<std::size_t>(lv->iItem)].enabled != on) { cheats_[static_cast<std::size_t>(lv->iItem)].enabled = on; changed(); }
          }
        }
        return 0;
      }
      case WM_COMMAND: {
        const int id = LOWORD(w);
        if (id == ID_DOWNLOAD) download();
        else if (id == ID_IMPORT) import_file();
        else if (id == ID_BROWSE) browse_folder();
        else if (id == ID_PBROWSE) browse_pnach_folder();
        else if (id == ID_PSEARCH) search_pnach();
        else if (id == ID_SEARCH) search_folder();
        else if (id == ID_EDIT) edit_menu();
        else if (id == ID_ALL_OFF) { for (auto& c : cheats_) c.enabled = false; fill(); changed(); }
        return 0;
      }
      case WM_CLOSE: DestroyWindow(h); return 0;
      case WM_DESTROY: if (state_) state_->alive = false; hwnd_ = nullptr; return 0;
      default: break;
    }
    return DefWindowProcA(h, m, w, l);
  }

  HWND hwnd_ = nullptr;
  CheatGame game_;
  bool online_ = true, filling_ = false;
  std::string folder_, pfolder_;
  FolderFn save_folder_, save_pfolder_;
  ApplyFn apply_;
  std::vector<Cheat> cheats_;
  std::shared_ptr<Shared> state_;
  CheatEditor editor_;
};

}  // namespace mapview::retro
