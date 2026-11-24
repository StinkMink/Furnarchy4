#pragma once
// Libretro core options and control remapping windows. Windows only; the data handling is in retro_logic.hpp / retro.hpp.
#include "furn/ui_theme.hpp"
#include <windows.h>
#include <commctrl.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "retro.hpp"

namespace mapview::retro {

inline void init_common_controls() {
  static bool done = false;
  if (done) return;
  done = true;
  INITCOMMONCONTROLSEX ic{sizeof ic, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES};
  InitCommonControlsEx(&ic);
}

inline std::string vk_name(unsigned vk) {
  switch (vk) {
    case 0x20: return "Space";   case 0x0D: return "Enter";   case 0x08: return "Backspace"; case 0x09: return "Tab";
    case 0xA0: return "Left Shift";  case 0xA1: return "Right Shift";  case 0xA2: return "Left Ctrl";  case 0xA3: return "Right Ctrl";
    case 0xA4: return "Left Alt";    case 0xA5: return "Right Alt";
    default: break;
  }
  const bool ext = (vk >= 0x21 && vk <= 0x28) || vk == 0x2D || vk == 0x2E || vk == 0x6F || vk == 0x90;
  const UINT sc = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
  char b[64] = {};
  if (sc && GetKeyNameTextA(static_cast<LONG>((sc << 16) | (ext ? (1u << 24) : 0u)), b, sizeof b) > 0) return b;
  char h[24];
  snprintf(h, sizeof h, "Key 0x%02X", vk);
  return h;
}

/// "Core options": every option the running core (or the last core that ran) offers, with a value picker.
class OptionsWindow {
 public:
  ~OptionsWindow() { close(); }
  [[nodiscard]] bool is_open() const { return hwnd_ && IsWindow(hwnd_); }
  void close() { if (is_open()) DestroyWindow(hwnd_); hwnd_ = nullptr; }
  /// `core` is where the options live; `restart` re-launches the game (some options only apply to a fresh start).
  void open(Core* core, std::function<void()> restart) {
    if (is_open()) { ShowWindow(hwnd_, SW_RESTORE); SetForegroundWindow(hwnd_); return; }
    core_ = core; restart_ = std::move(restart);
    init_common_controls();
    static bool reg = false;
    if (!reg) {
      WNDCLASSA wc{};
      wc.lpfnWndProc = &OptionsWindow::proc;
      wc.hInstance = GetModuleHandleA(nullptr);
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
      wc.lpszClassName = "FurnRetroOptions";
      RegisterClassA(&wc);
      reg = true;
    }
    hwnd_ = CreateWindowExA(WS_EX_APPWINDOW, "FurnRetroOptions", "Furetro - core options", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 640, 560, nullptr, nullptr,
                            GetModuleHandleA(nullptr), this);
    if (hwnd_) furn::ui::skin(hwnd_);
  }
  /// Refreshes the list (after a game started or stopped).
  void refresh() { if (is_open()) fill(); }

 private:
  enum { ID_FILTER = 201, ID_LIST, ID_INFO, ID_VALUE, ID_DEFAULT, ID_ALL, ID_RESTART, ID_NOTE };
  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    OptionsWindow* o = nullptr;
    if (m == WM_NCCREATE) {
      o = static_cast<OptionsWindow*>(reinterpret_cast<CREATESTRUCTA*>(l)->lpCreateParams);
      SetWindowLongPtrA(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(o));
      o->hwnd_ = h;
    } else o = reinterpret_cast<OptionsWindow*>(GetWindowLongPtrA(h, GWLP_USERDATA));
    return o ? o->handle(h, m, w, l) : DefWindowProcA(h, m, w, l);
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
    MoveWindow(GetDlgItem(hwnd_, ID_FILTER), 8, 8, w - 16, 22, TRUE);
    const int B = 160;  // bottom area: a five-line description, the value box and the buttons
    MoveWindow(GetDlgItem(hwnd_, ID_LIST), 8, 36, w - 16, std::max(60, h - 36 - B), TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_INFO), 8, h - B + 4, w - 16, 70, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_VALUE), 8, h - B + 78, std::max(120, w - 16), 200, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_DEFAULT), 8, h - B + 110, 120, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_ALL), 134, h - B + 110, 130, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_RESTART), 270, h - B + 110, 130, 26, TRUE);
    HWND lv = GetDlgItem(hwnd_, ID_LIST);
    ListView_SetColumnWidth(lv, 0, std::max(120, (w - 16) * 6 / 10));
    ListView_SetColumnWidth(lv, 1, std::max(80, (w - 16) * 4 / 10 - 24));
  }
  [[nodiscard]] std::string filter_text() const {
    char b[256] = {};
    GetDlgItemTextA(hwnd_, ID_FILTER, b, sizeof b);
    return b;
  }
  void fill() {
    HWND lv = GetDlgItem(hwnd_, ID_LIST);
    SendMessageA(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    rows_.clear();
    const auto& opts = core_->options();
    const std::string f = filter_text();
    for (std::size_t i = 0; i < opts.size(); ++i) {
      if (!opts[i].visible || !matches_filter(opts[i].desc + " " + opts[i].key + " " + opts[i].category, f)) continue;
      rows_.push_back(i);
      const std::string name = (opts[i].category.empty() ? "" : opts[i].category + ": ") + opts[i].desc;
      LVITEMA it{};
      it.mask = LVIF_TEXT;
      it.iItem = static_cast<int>(rows_.size()) - 1;
      it.pszText = const_cast<char*>(name.c_str());
      const int idx = static_cast<int>(SendMessageA(lv, LVM_INSERTITEMA, 0, reinterpret_cast<LPARAM>(&it)));
      const std::string v = opts[i].label_of(opts[i].cur) + (opts[i].cur == opts[i].def ? "" : "  *");
      LVITEMA sub{};
      sub.iSubItem = 1;
      sub.pszText = const_cast<char*>(v.c_str());
      SendMessageA(lv, LVM_SETITEMTEXTA, static_cast<WPARAM>(idx), reinterpret_cast<LPARAM>(&sub));
    }
    SendMessageA(lv, WM_SETREDRAW, TRUE, 0);
    SetDlgItemTextA(hwnd_, ID_NOTE, "");
    if (opts.empty()) SetDlgItemTextA(hwnd_, ID_INFO, "No options yet. Start a game: the core hands over its options when it loads. Your changes are remembered per core (a * marks a changed option).");
    else SetDlgItemTextA(hwnd_, ID_INFO, "Pick an option, then a value below. Changes apply right away; some cores only read an option when a game starts (use Restart game). A * marks options you changed.");
    SendDlgItemMessageA(hwnd_, ID_VALUE, CB_RESETCONTENT, 0, 0);
    EnableWindow(GetDlgItem(hwnd_, ID_VALUE), FALSE);
    EnableWindow(GetDlgItem(hwnd_, ID_DEFAULT), FALSE);
  }
  [[nodiscard]] int selected_row() const {
    return static_cast<int>(SendDlgItemMessageA(hwnd_, ID_LIST, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED));
  }
  void on_select() {
    const int r = selected_row();
    if (r < 0 || r >= static_cast<int>(rows_.size())) return;
    const Option& o = core_->options()[rows_[static_cast<std::size_t>(r)]];
    SendDlgItemMessageA(hwnd_, ID_VALUE, CB_RESETCONTENT, 0, 0);
    int cur = 0;
    for (std::size_t i = 0; i < o.values.size(); ++i) {
      const std::string l = o.labels[i] + (o.values[i] == o.def ? "   (default)" : "");
      SendDlgItemMessageA(hwnd_, ID_VALUE, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(l.c_str()));
      if (o.values[i] == o.cur) cur = static_cast<int>(i);
    }
    SendDlgItemMessageA(hwnd_, ID_VALUE, CB_SETCURSEL, static_cast<WPARAM>(cur), 0);
    EnableWindow(GetDlgItem(hwnd_, ID_VALUE), TRUE);
    EnableWindow(GetDlgItem(hwnd_, ID_DEFAULT), o.cur != o.def);
    SetDlgItemTextA(hwnd_, ID_INFO, (o.info.empty() ? o.desc : o.info).c_str());
  }
  void update_row(int r) {
    const Option& o = core_->options()[rows_[static_cast<std::size_t>(r)]];
    const std::string v = o.label_of(o.cur) + (o.cur == o.def ? "" : "  *");
    LVITEMA sub{};
    sub.iSubItem = 1;
    sub.pszText = const_cast<char*>(v.c_str());
    SendDlgItemMessageA(hwnd_, ID_LIST, LVM_SETITEMTEXTA, static_cast<WPARAM>(r), reinterpret_cast<LPARAM>(&sub));
    EnableWindow(GetDlgItem(hwnd_, ID_DEFAULT), o.cur != o.def);
  }
  LRESULT handle(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
      case WM_CREATE: {
        mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, ID_FILTER, WS_EX_CLIENTEDGE);
        SendDlgItemMessageA(h, ID_FILTER, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search options"));
        HWND lv = mk(WC_LISTVIEWA, "", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_BORDER, ID_LIST);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        LVCOLUMNA c{};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.cx = 300; c.pszText = const_cast<char*>("Option");
        SendMessageA(lv, LVM_INSERTCOLUMNA, 0, reinterpret_cast<LPARAM>(&c));
        c.cx = 200; c.pszText = const_cast<char*>("Value");
        SendMessageA(lv, LVM_INSERTCOLUMNA, 1, reinterpret_cast<LPARAM>(&c));
        mk("STATIC", "", SS_LEFT, ID_INFO);
        mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_VALUE);
        mk("BUTTON", "Default", BS_PUSHBUTTON | WS_TABSTOP, ID_DEFAULT);
        mk("BUTTON", "All defaults", BS_PUSHBUTTON | WS_TABSTOP, ID_ALL);
        mk("BUTTON", "Restart game", BS_PUSHBUTTON | WS_TABSTOP, ID_RESTART);
        layout();
        fill();
        return 0;
      }
      case WM_SIZE: layout(); return 0;
      case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(l); mm->ptMinTrackSize = {420, 360}; return 0; }
      case WM_NOTIFY: {
        const auto* nh = reinterpret_cast<const NMHDR*>(l);
        if (nh->idFrom == ID_LIST && nh->code == LVN_ITEMCHANGED) on_select();
        return 0;
      }
      case WM_COMMAND: {
        const int id = LOWORD(w), code = HIWORD(w);
        if (id == ID_FILTER && code == EN_CHANGE) fill();
        else if (id == ID_VALUE && code == CBN_SELCHANGE) {
          const int r = selected_row();
          const int v = static_cast<int>(SendDlgItemMessageA(h, ID_VALUE, CB_GETCURSEL, 0, 0));
          if (r >= 0 && r < static_cast<int>(rows_.size()) && v >= 0) {
            const Option& o = core_->options()[rows_[static_cast<std::size_t>(r)]];
            if (v < static_cast<int>(o.values.size())) { const std::string key = o.key, val = o.values[static_cast<std::size_t>(v)]; core_->set_option(key, val); update_row(r); }
          }
        } else if (id == ID_DEFAULT && code == BN_CLICKED) {
          const int r = selected_row();
          if (r >= 0 && r < static_cast<int>(rows_.size())) { const Option& o = core_->options()[rows_[static_cast<std::size_t>(r)]]; const std::string key = o.key, def = o.def; core_->set_option(key, def); update_row(r); on_select(); }
        } else if (id == ID_ALL && code == BN_CLICKED) {
          if (MessageBoxA(h, "Put every option of this core back to its default?", "Libretro", MB_YESNO | MB_ICONQUESTION) == IDYES) { core_->reset_options(); fill(); }
        } else if (id == ID_RESTART && code == BN_CLICKED) { if (restart_) restart_(); }
        return 0;
      }
      case WM_DESTROY: hwnd_ = nullptr; return 0;
      default: break;
    }
    return DefWindowProcA(h, m, w, l);
  }
  HWND hwnd_ = nullptr;
  Core* core_ = nullptr;
  std::function<void()> restart_;
  std::vector<std::size_t> rows_;
};

/// "Controls": which keyboard keys and gamepad buttons press each joypad button. Shows what the running game calls each button.
class ControlsWindow {
 public:
  ~ControlsWindow() { close(); }
  [[nodiscard]] bool is_open() const { return hwnd_ && IsWindow(hwnd_); }
  void close() { if (is_open()) DestroyWindow(hwnd_); hwnd_ = nullptr; }
  /// `binds` is edited in place; `changed` is called after every edit so the caller can save and apply it.
  void open(Binds* binds, Core* core, std::function<void()> changed) {
    if (is_open()) { ShowWindow(hwnd_, SW_RESTORE); SetForegroundWindow(hwnd_); return; }
    b_ = binds; core_ = core; changed_ = std::move(changed);
    init_common_controls();
    static bool reg = false;
    if (!reg) {
      WNDCLASSA wc{};
      wc.lpfnWndProc = &ControlsWindow::proc;
      wc.hInstance = GetModuleHandleA(nullptr);
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
      wc.lpszClassName = "FurnRetroControls";
      RegisterClassA(&wc);
      reg = true;
    }
    mode_ = Mode::None;
    hwnd_ = CreateWindowExA(WS_EX_APPWINDOW, "FurnRetroControls", "Furetro - controls", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 700, 560, nullptr, nullptr,
                            GetModuleHandleA(nullptr), this);
    if (hwnd_) furn::ui::skin(hwnd_);
  }
  void refresh() { if (is_open()) fill(); }

 private:
  enum class Mode { None, SetKey, AddKey, SetPad };
  enum { ID_LIST = 301, ID_SETKEY, ID_ADDKEY, ID_SETPAD, ID_CLEAR, ID_DEFAULTS, ID_STATUS };
  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    ControlsWindow* o = nullptr;
    if (m == WM_NCCREATE) {
      o = static_cast<ControlsWindow*>(reinterpret_cast<CREATESTRUCTA*>(l)->lpCreateParams);
      SetWindowLongPtrA(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(o));
      o->hwnd_ = h;
    } else o = reinterpret_cast<ControlsWindow*>(GetWindowLongPtrA(h, GWLP_USERDATA));
    return o ? o->handle(h, m, w, l) : DefWindowProcA(h, m, w, l);
  }
  HWND mk(const char* cls, const char* text, DWORD style, int id) {
    HWND c = CreateWindowExA(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  }
  void layout() {
    RECT c;
    GetClientRect(hwnd_, &c);
    const int w = c.right, h = c.bottom;
    HWND lv = GetDlgItem(hwnd_, ID_LIST);
    MoveWindow(lv, 8, 8, w - 16, std::max(80, h - 8 - 84), TRUE);
    const int tw = w - 16;
    ListView_SetColumnWidth(lv, 0, 70);
    ListView_SetColumnWidth(lv, 1, std::max(80, tw * 3 / 10));
    ListView_SetColumnWidth(lv, 2, std::max(80, tw * 3 / 10));
    ListView_SetColumnWidth(lv, 3, std::max(60, tw - 70 - tw * 6 / 10 - 24));
    const int y = h - 72;
    MoveWindow(GetDlgItem(hwnd_, ID_SETKEY), 8, y, 110, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_ADDKEY), 124, y, 110, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_SETPAD), 240, y, 130, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_CLEAR), 376, y, 90, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_DEFAULTS), 472, y, 110, 26, TRUE);
    MoveWindow(GetDlgItem(hwnd_, ID_STATUS), 8, y + 32, w - 16, 34, TRUE);
  }
  [[nodiscard]] std::string keys_text(int id) const {
    std::string o;
    for (unsigned k : b_->keys[id]) { if (!o.empty()) o += ", "; o += vk_name(k); }
    return o;
  }
  void set_row(int id, bool insert) {
    HWND lv = GetDlgItem(hwnd_, ID_LIST);
    const std::string name = button_name(id), what = id == kTurbo ? std::string("Fast-forward while held") : core_ ? core_->button_label(static_cast<unsigned>(id)) : std::string(), keys = keys_text(id), pad = pad_button_name(b_->pad[id]);
    if (insert) {
      LVITEMA it{};
      it.mask = LVIF_TEXT;
      it.iItem = id;
      it.pszText = const_cast<char*>(name.c_str());
      SendMessageA(lv, LVM_INSERTITEMA, 0, reinterpret_cast<LPARAM>(&it));
    }
    const std::string* cols[3] = {&what, &keys, &pad};
    for (int c = 0; c < 3; ++c) {
      LVITEMA sub{};
      sub.iSubItem = c + 1;
      sub.pszText = const_cast<char*>(cols[c]->c_str());
      SendMessageA(lv, LVM_SETITEMTEXTA, static_cast<WPARAM>(id), reinterpret_cast<LPARAM>(&sub));
    }
  }
  void fill() {
    ListView_DeleteAllItems(GetDlgItem(hwnd_, ID_LIST));
    for (int i = 0; i < kBindCount; ++i) set_row(i, true);
  }
  [[nodiscard]] int selected() const { return static_cast<int>(SendDlgItemMessageA(hwnd_, ID_LIST, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED)); }
  void begin(Mode m) {
    const int r = selected();
    if (r < 0) { SetDlgItemTextA(hwnd_, ID_STATUS, "Select a button in the list first."); return; }
    mode_ = m;
    armed_ = false;
    target_ = r;
    SetDlgItemTextA(hwnd_, ID_STATUS, (std::string(m == Mode::SetPad ? "Press the gamepad button for " : "Press the key for ") + button_name(r) + "...  (Esc cancels)").c_str());
    SetTimer(hwnd_, 1, 25, nullptr);
    SetFocus(hwnd_);
  }
  void end_capture(const std::string& msg) {
    KillTimer(hwnd_, 1);
    mode_ = Mode::None;
    SetDlgItemTextA(hwnd_, ID_STATUS, msg.c_str());
  }
  void changed() { set_row(target_, false); if (changed_) changed_(); }
  void poll_capture() {
    if (mode_ == Mode::SetPad) {
      unsigned b = 0;
      int lx = 0, ly = 0;
      if (!xi_.poll(b, lx, ly)) { if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) end_capture("Cancelled."); return; }
      static const unsigned kMask = 0xF3FF;  // every XInput button we map
      b &= kMask;
      if (!armed_) { if (!b) armed_ = true; return; }
      if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) { end_capture("Cancelled."); return; }
      if (!b) return;
      unsigned one = 1;
      while (!(b & one)) one <<= 1;
      b_->pad[target_] = one;
      changed();
      end_capture(std::string(button_name(target_)) + " is now gamepad button " + pad_button_name(one) + ".");
      return;
    }
    bool any = false;
    unsigned hit = 0;
    for (unsigned vk = 8; vk < 255; ++vk) {
      if (vk == 0x10 || vk == 0x11 || vk == 0x12 || vk == 0x14 || vk == 0x5B || vk == 0x5C || vk == 0x90 || vk == 0x91 || vk == 0xE5 || vk < 8) continue;
      if (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) { any = true; if (!hit) hit = vk; }
    }
    if (!armed_) { if (!any) armed_ = true; return; }  // wait until the key that clicked the button is let go
    if (!hit) return;
    if (hit == VK_ESCAPE) { end_capture("Cancelled."); return; }
    if (hit == 0x74 || hit == 0x77) { end_capture("F5 and F8 are always save/load state; pick another key."); return; }
    if (mode_ == Mode::SetKey) b_->keys[target_] = {hit};
    else if (std::find(b_->keys[target_].begin(), b_->keys[target_].end(), hit) == b_->keys[target_].end()) b_->keys[target_].push_back(hit);
    // a key can only press one button: take it from the others
    for (int i = 0; i < kBindCount; ++i) {
      if (i == target_) continue;
      auto& v = b_->keys[i];
      const auto before = v.size();
      v.erase(std::remove(v.begin(), v.end(), hit), v.end());
      if (v.size() != before) set_row(i, false);
    }
    changed();
    end_capture(std::string(button_name(target_)) + " = " + keys_text(target_) + ".");
  }
  LRESULT handle(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
      case WM_CREATE: {
        HWND lv = mk(WC_LISTVIEWA, "", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_BORDER, ID_LIST);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        const char* names[4] = {"Button", "Used for", "Keyboard", "Gamepad"};
        for (int i = 0; i < 4; ++i) {
          LVCOLUMNA c{};
          c.mask = LVCF_TEXT | LVCF_WIDTH;
          c.cx = 100;
          c.pszText = const_cast<char*>(names[i]);
          SendMessageA(lv, LVM_INSERTCOLUMNA, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&c));
        }
        mk("BUTTON", "Set key...", BS_PUSHBUTTON | WS_TABSTOP, ID_SETKEY);
        mk("BUTTON", "Add another key...", BS_PUSHBUTTON | WS_TABSTOP, ID_ADDKEY);
        mk("BUTTON", "Set gamepad button...", BS_PUSHBUTTON | WS_TABSTOP, ID_SETPAD);
        mk("BUTTON", "Clear", BS_PUSHBUTTON | WS_TABSTOP, ID_CLEAR);
        mk("BUTTON", "Defaults", BS_PUSHBUTTON | WS_TABSTOP, ID_DEFAULTS);
        mk("STATIC", "Pick a button, then Set key / Add another key / Set gamepad button and press it. \"Used for\" shows what the running game calls each button. F5/F8 (save/load state) and Scroll Lock (pause) are fixed.", SS_LEFT, ID_STATUS);
        layout();
        fill();
        return 0;
      }
      case WM_SIZE: layout(); return 0;
      case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(l); mm->ptMinTrackSize = {620, 340}; return 0; }
      case WM_TIMER: if (w == 1 && mode_ != Mode::None) poll_capture(); return 0;
      case WM_COMMAND: {
        const int id = LOWORD(w);
        if (HIWORD(w) != BN_CLICKED) return 0;
        if (id == ID_SETKEY) begin(Mode::SetKey);
        else if (id == ID_ADDKEY) begin(Mode::AddKey);
        else if (id == ID_SETPAD) begin(Mode::SetPad);
        else if (id == ID_CLEAR) {
          const int r = selected();
          if (r >= 0) { b_->keys[r].clear(); b_->pad[r] = 0; target_ = r; changed(); SetDlgItemTextA(h, ID_STATUS, (std::string(button_name(r)) + " is now unbound.").c_str()); }
        } else if (id == ID_DEFAULTS) {
          if (MessageBoxA(h, "Put the keyboard and gamepad controls back to the defaults?", "Libretro", MB_YESNO | MB_ICONQUESTION) == IDYES) { *b_ = default_binding(); fill(); if (changed_) changed_(); }
        }
        return 0;
      }
      case WM_DESTROY: KillTimer(h, 1); hwnd_ = nullptr; return 0;
      default: break;
    }
    return DefWindowProcA(h, m, w, l);
  }
  HWND hwnd_ = nullptr;
  Binds* b_ = nullptr;
  Core* core_ = nullptr;
  std::function<void()> changed_;
  Mode mode_ = Mode::None;
  bool armed_ = false;
  int target_ = 0;
  XInputPad xi_;
};

}  // namespace mapview::retro
