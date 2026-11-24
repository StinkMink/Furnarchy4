// Director module: a window to run, stop and set up Furnarchy scripts, and to open script forms (.dfrm).
#include <windows.h>

#include "furn/sys_load.hpp"
#include <commctrl.h>
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "director_logic.hpp"
#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "furn/text.hpp"

namespace fs = std::filesystem;

class Director;
static Director* g_dir = nullptr;

namespace {
enum : int { ID_AVAIL = 101, ID_RUN = 102, ID_RUNNING = 103, ID_KILL = 104, ID_AUTO = 105, ID_EDIT = 106, ID_FOLDER = 107, ID_FORM = 108, ID_DESC = 109, ID_REFRESH = 110, ID_FORMBASE = 1000 };
constexpr const char* kMain = "Furnarchy4Director";
constexpr const char* kForm = "Furnarchy4DirectorForm";
LRESULT CALLBACK main_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK form_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK edit_proc(HWND, UINT, WPARAM, LPARAM);
WNDPROC g_edit_old = nullptr;
HINSTANCE this_instance() {
  HMODULE m = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&main_proc), &m);
  return m;
}
std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream ss; ss << f.rdbuf(); return ss.str(); }
std::string window_text(HWND h) { char b[1024] = {}; GetWindowTextA(h, b, sizeof b); return b; }
}  // namespace

struct FormWin {
  HWND wnd = nullptr;
  std::string script;
  director::Form form;
  std::vector<HWND> ctl;
};

class Director final : public furn::Module {
 public:
  explicit Director(const FurnHost& h) : Module(h) { g_dir = this; }
  ~Director() override { g_dir = nullptr; }

  void on_start() override {
    root_ = fs::path(data_dir()).parent_path();
    register_command("director");
  }
  void on_stop() override {
    for (auto& f : forms_) if (f && f->wnd && IsWindow(f->wnd)) DestroyWindow(f->wnd);
    forms_.clear();
    if (win_ && IsWindow(win_)) DestroyWindow(win_);
    win_ = nullptr;
  }
  void on_enable(bool e) override { if (!e && win_) ShowWindow(win_, SW_HIDE); }
  void on_tick(unsigned) override {
    if (!win_ || !IsWindowVisible(win_)) return;
    if (++polls_ % 4) return;
    refresh(false);
  }
  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty() || !furn::text::iequals(a[0], "director")) return false;
    if (a.size() > 2 && furn::text::iequals(a[1], "form")) { open_form(std::string(a[2])); return true; }
    open();
    return true;
  }
  void on_configure() override { open(); }

  // ---- window callbacks
  void on_command_msg(int id, int code) {
    switch (id) {
      case ID_RUN: if (code == BN_CLICKED) run_selected(); break;
      case ID_AVAIL:
        if (code == LBN_DBLCLK) run_selected();
        if (code == LBN_SELCHANGE) update_desc();
        break;
      case ID_KILL: if (code == BN_CLICKED) kill_selected(); break;
      case ID_RUNNING: if (code == LBN_DBLCLK) kill_selected(); break;
      case ID_AUTO: if (code == BN_CLICKED) toggle_autorun(); break;
      case ID_EDIT: if (code == BN_CLICKED) edit_selected(); break;
      case ID_FOLDER: if (code == BN_CLICKED) ShellExecuteA(nullptr, "open", (root_ / "scripts").string().c_str(), nullptr, nullptr, SW_SHOW); break;
      case ID_FORM: if (code == BN_CLICKED) { const auto n = selected_available(); if (!n.empty()) open_form(n); } break;
      case ID_REFRESH: if (code == BN_CLICKED) refresh(true); break;
      default: break;
    }
  }
  void layout(int w, int h) {
    const int half = (w - 30) / 2, lh = h - 120;
    MoveWindow(lb_avail_, 10, 28, half, lh, TRUE);
    MoveWindow(lb_run_, 20 + half, 28, half, lh, TRUE);
    SetWindowPos(lbl_a_, nullptr, 10, 8, half, 18, SWP_NOZORDER);
    SetWindowPos(lbl_r_, nullptr, 20 + half, 8, half, 18, SWP_NOZORDER);
    const int by = 32 + lh;
    int bx = 10;
    for (auto [btn, bw] : {std::pair<HWND, int>{btn_run_, 60}, {btn_auto_, 104}, {btn_edit_, 56}, {btn_form_, 56}, {btn_kill_, 60}, {btn_folder_, 70}}) {
      MoveWindow(btn, bx, by, bw, 26, TRUE);
      bx += bw + 8;
    }
    MoveWindow(desc_, 10, by + 34, w - 20, std::max(20, h - by - 40), TRUE);
  }

  void open_form(const std::string& script) {
    for (auto& f : forms_) if (f && f->script == script && IsWindow(f->wnd)) { SetForegroundWindow(f->wnd); return; }
    const auto path = root_ / "scripts" / (script + ".dfrm");
    if (!fs::exists(path)) { speak("[f] " + script + " has no form (.dfrm).", true); return; }
    auto fw = std::make_unique<FormWin>();
    fw->script = script;
    fw->form = director::parse_form(slurp(path));
    if (fw->form.empty()) { speak("[f] The form for " + script + " is empty or invalid.", true); return; }
    register_classes();
    HINSTANCE inst = this_instance();
    RECT r{0, 0, fw->form.width(), fw->form.height() + (fw->form.desc.empty() ? 0 : 0)};
    const DWORD style = WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    AdjustWindowRectEx(&r, style, FALSE, WS_EX_TOOLWINDOW);
    fw->wnd = CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kForm, script.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, static_cast<HWND>(client_window()), nullptr, inst, nullptr);
    if (fw->wnd) furn::ui::skin(fw->wnd, data_dir());
    if (!fw->wnd) return;
    HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    const int cw = fw->form.width() - 20;
    HWND tips = CreateWindowExA(WS_EX_TOPMOST, TOOLTIPS_CLASSA, nullptr, WS_POPUP | TTS_ALWAYSTIP, 0, 0, 0, 0, fw->wnd, nullptr, inst, nullptr);
    for (std::size_t i = 0; i < fw->form.controls.size(); ++i) {
      const auto& c = fw->form.controls[i];
      const int x = c.center ? 10 + (cw - c.width) / 2 : c.left;
      HWND h = nullptr;
      const int id = ID_FORMBASE + static_cast<int>(i);
      switch (c.type) {
        case director::Control::Type::Label: h = CreateWindowExA(0, "STATIC", c.caption.c_str(), WS_CHILD | WS_VISIBLE | (c.center ? SS_CENTER : 0), x, c.top, c.width, c.height, fw->wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr); break;
        case director::Control::Type::Button: h = CreateWindowExA(0, "BUTTON", c.caption.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, x, c.top, c.width, c.height, fw->wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr); break;
        case director::Control::Type::Edit: h = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, x, c.top, c.width, c.height, fw->wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr); break;
        case director::Control::Type::DropList:
          h = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, x, c.top, c.width, 200, fw->wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
          if (h) { for (const auto& cap : c.captions()) SendMessageA(h, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(cap.c_str())); SendMessageA(h, CB_SETCURSEL, static_cast<WPARAM>(-1), 0); }
          break;
        default: break;
      }
      if (h) {
        SendMessageA(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (c.type == director::Control::Type::Edit) {
          const auto old = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(edit_proc)));
          if (!g_edit_old) g_edit_old = old;
        }
        if (!c.hint.empty()) add_tip(fw->wnd, h, c.hint, tips);
      }
      fw->ctl.push_back(h);
    }
    SetWindowLongPtrA(fw->wnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(fw.get()));
    forms_.push_back(std::move(fw));
  }
  void form_command(FormWin* fw, int id, int code, HWND src) {
    const auto idx = static_cast<std::size_t>(id - ID_FORMBASE);
    if (idx >= fw->form.controls.size()) return;
    const auto& c = fw->form.controls[idx];
    std::vector<std::string> values;
    for (std::size_t i = 0; i < fw->ctl.size(); ++i) {
      HWND h = fw->ctl[i];
      if (!h) { values.emplace_back(); continue; }
      if (fw->form.controls[i].type == director::Control::Type::DropList) {
        const auto sel = static_cast<int>(SendMessageA(h, CB_GETCURSEL, 0, 0));
        char b[256] = {};
        if (sel >= 0) SendMessageA(h, CB_GETLBTEXT, static_cast<WPARAM>(sel), reinterpret_cast<LPARAM>(b));
        values.emplace_back(b);
      } else values.push_back(window_text(h));
    }
    if (c.type == director::Control::Type::Button && code == BN_CLICKED) run_command(director::substitute(c.command, values), false);
    else if (c.type == director::Control::Type::DropList && code == CBN_SELCHANGE) {
      const auto sel = static_cast<int>(SendMessageA(src, CB_GETCURSEL, 0, 0));
      const auto cmds = c.commands();
      if (sel >= 0 && static_cast<std::size_t>(sel) < cmds.size()) run_command(director::substitute(cmds[static_cast<std::size_t>(sel)], values), false);
    }
  }
  void form_enter(FormWin* fw, HWND edit) {
    for (std::size_t i = 0; i < fw->ctl.size(); ++i) {
      if (fw->ctl[i] != edit || fw->form.controls[i].type != director::Control::Type::Edit) continue;
      std::vector<std::string> values;
      for (std::size_t k = 0; k < fw->ctl.size(); ++k) values.push_back(fw->ctl[k] ? window_text(fw->ctl[k]) : std::string());
      const auto& cmd = fw->form.controls[i].command;
      if (!cmd.empty()) run_command(director::substitute(cmd, values), false);
    }
  }
  void form_closed(FormWin* fw) {
    for (auto it = forms_.begin(); it != forms_.end(); ++it) if (it->get() == fw) { forms_.erase(it); break; }
  }
  static void add_tip(HWND parent, HWND ctl, const std::string& text, HWND tips) {
    if (!tips) return;
    TOOLINFOA ti{};
    ti.cbSize = sizeof ti;
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = parent;
    ti.uId = reinterpret_cast<UINT_PTR>(ctl);
    ti.lpszText = const_cast<char*>(text.c_str());
    SendMessageA(tips, TTM_ADDTOOLA, 0, reinterpret_cast<LPARAM>(&ti));  // the tooltip copies the text
  }

 private:
  void register_classes() {
    if (classes_) return;
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    HINSTANCE inst = this_instance();
    WNDCLASSA wc{};
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpfnWndProc = main_proc; wc.lpszClassName = kMain; RegisterClassA(&wc);
    wc.lpfnWndProc = form_proc; wc.lpszClassName = kForm; RegisterClassA(&wc);
    classes_ = true;
  }
  void open() {
    register_classes();
    if (!win_ || !IsWindow(win_)) {
      HINSTANCE inst = this_instance();
      win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kMain, "Director - Furnarchy scripts", WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 600, 440, static_cast<HWND>(client_window()), nullptr, inst, nullptr);
      if (win_) furn::ui::skin(win_, data_dir());
      if (!win_) return;
      HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
      const auto mk = [&](const char* cls, const char* text, DWORD style, int id, DWORD ex = 0) {
        HWND h = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
        SendMessageA(h, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        return h;
      };
      lbl_a_ = mk("STATIC", "Available scripts", 0, 0);
      lbl_r_ = mk("STATIC", "Running scripts", 0, 0);
      lb_avail_ = mk("LISTBOX", "", WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_TABSTOP, ID_AVAIL, WS_EX_CLIENTEDGE);
      lb_run_ = mk("LISTBOX", "", WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_TABSTOP, ID_RUNNING, WS_EX_CLIENTEDGE);
      btn_run_ = mk("BUTTON", "Run", BS_PUSHBUTTON | WS_TABSTOP, ID_RUN);
      btn_auto_ = mk("BUTTON", "Autorun on/off", BS_PUSHBUTTON | WS_TABSTOP, ID_AUTO);
      btn_edit_ = mk("BUTTON", "Edit", BS_PUSHBUTTON | WS_TABSTOP, ID_EDIT);
      btn_form_ = mk("BUTTON", "Form", BS_PUSHBUTTON | WS_TABSTOP, ID_FORM);
      btn_kill_ = mk("BUTTON", "Kill", BS_PUSHBUTTON | WS_TABSTOP, ID_KILL);
      btn_folder_ = mk("BUTTON", "Folder", BS_PUSHBUTTON | WS_TABSTOP, ID_FOLDER);
      desc_ = mk("STATIC", "", 0, ID_DESC);
      RECT r;
      GetClientRect(win_, &r);
      layout(r.right, r.bottom);
    }
    refresh(true);
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }
  void refresh(bool force) {
    const std::string st = script_state();
    if (!force && st == last_state_) return;
    last_state_ = st;
    listing_ = director::parse_state(st);
    const std::string keep_a = selected_available(), keep_r = selected_running_name();
    SendMessageA(lb_avail_, WM_SETREDRAW, FALSE, 0); SendMessageA(lb_run_, WM_SETREDRAW, FALSE, 0);
    SendMessageA(lb_avail_, LB_RESETCONTENT, 0, 0); SendMessageA(lb_run_, LB_RESETCONTENT, 0, 0);
    for (const auto& a : listing_.available) SendMessageA(lb_avail_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>((a.name + (a.autorun ? "  [autorun]" : "") + (fs::exists(root_ / "scripts" / (a.name + ".dfrm")) ? "  (form)" : "")).c_str()));
    for (const auto& r : listing_.running) SendMessageA(lb_run_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>((r.name + "  #" + std::to_string(r.id)).c_str()));
    for (std::size_t i = 0; i < listing_.available.size(); ++i) if (listing_.available[i].name == keep_a) SendMessageA(lb_avail_, LB_SETCURSEL, i, 0);
    for (std::size_t i = 0; i < listing_.running.size(); ++i) if (listing_.running[i].name == keep_r) SendMessageA(lb_run_, LB_SETCURSEL, i, 0);
    SendMessageA(lb_avail_, WM_SETREDRAW, TRUE, 0); SendMessageA(lb_run_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(lb_avail_, nullptr, TRUE); InvalidateRect(lb_run_, nullptr, TRUE);
    update_desc();
  }
  std::string selected_available() const {
    const auto i = static_cast<int>(SendMessageA(lb_avail_, LB_GETCURSEL, 0, 0));
    return i >= 0 && static_cast<std::size_t>(i) < listing_.available.size() ? listing_.available[static_cast<std::size_t>(i)].name : std::string();
  }
  std::string selected_running_name() const {
    const auto i = static_cast<int>(SendMessageA(lb_run_, LB_GETCURSEL, 0, 0));
    return i >= 0 && static_cast<std::size_t>(i) < listing_.running.size() ? listing_.running[static_cast<std::size_t>(i)].name : std::string();
  }
  void update_desc() {
    const auto n = selected_available();
    std::string text;
    if (!n.empty()) {
      const auto form = director::parse_form(slurp(root_ / "scripts" / (n + ".dfrm")));
      if (!form.desc.empty()) text = form.desc;
      else {  // first comment block of the script
        std::istringstream is(slurp(root_ / "scripts" / (n + ".gm")));
        for (std::string l; std::getline(is, l);) {
          auto t = std::string(furn::text::trim(l));
          if (t.rfind("/*", 0) == 0 || t.rfind("//", 0) == 0) { while (!t.empty() && (t[0] == '/' || t[0] == '*' || t[0] == ' ')) t.erase(0, 1); while (!t.empty() && (t.back() == '/' || t.back() == '*' || t.back() == ' ' || t.back() == '\r')) t.pop_back(); if (!t.empty()) { text = t; break; } }
          else if (!t.empty()) break;
        }
      }
    }
    SetWindowTextA(desc_, text.c_str());
  }
  void run_selected() { const auto n = selected_available(); if (!n.empty()) { script_run(n); refresh(true); } }
  void kill_selected() {
    const auto i = static_cast<int>(SendMessageA(lb_run_, LB_GETCURSEL, 0, 0));
    if (i >= 0 && static_cast<std::size_t>(i) < listing_.running.size()) { script_kill(std::to_string(listing_.running[static_cast<std::size_t>(i)].id)); refresh(true); }
  }
  void toggle_autorun() {
    const auto i = static_cast<int>(SendMessageA(lb_avail_, LB_GETCURSEL, 0, 0));
    if (i < 0 || static_cast<std::size_t>(i) >= listing_.available.size()) return;
    const auto& a = listing_.available[static_cast<std::size_t>(i)];
    { script_autorun(a.name, !a.autorun); refresh(true); }
  }
  void edit_selected() {
    const auto n = selected_available();
    if (n.empty()) return;
    auto p = root_ / "scripts" / (n + ".gm");
    if (!fs::exists(p)) p = root_ / "scripts" / (n + ".gm.txt");
    ShellExecuteA(nullptr, "edit", p.string().c_str(), nullptr, nullptr, SW_SHOW);
    ShellExecuteA(nullptr, nullptr, furn::sys::system_path_a("notepad.exe").c_str(), ("\"" + p.string() + "\"").c_str(), nullptr, SW_SHOW);
  }

  fs::path root_;
  HWND win_ = nullptr, lb_avail_ = nullptr, lb_run_ = nullptr, lbl_a_ = nullptr, lbl_r_ = nullptr, btn_run_ = nullptr, btn_auto_ = nullptr,
       btn_edit_ = nullptr, btn_form_ = nullptr, btn_kill_ = nullptr, btn_folder_ = nullptr, desc_ = nullptr;
  director::Listing listing_;
  std::string last_state_;
  std::vector<std::unique_ptr<FormWin>> forms_;
  bool classes_ = false;
  unsigned polls_ = 0;
};

namespace {
LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_COMMAND: if (g_dir) g_dir->on_command_msg(LOWORD(w), HIWORD(w)); return 0;
    case WM_SIZE: if (g_dir) g_dir->layout(LOWORD(l), HIWORD(l)); return 0;
    case WM_CLOSE: ShowWindow(h, SW_HIDE); return 0;
    case WM_GETMINMAXINFO: { auto* mm = reinterpret_cast<MINMAXINFO*>(l); mm->ptMinTrackSize = {420, 300}; return 0; }
    default: break;
  }
  return DefWindowProcA(h, m, w, l);
}
LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_KEYDOWN && w == VK_RETURN) {
    auto* fw = reinterpret_cast<FormWin*>(GetWindowLongPtrA(GetParent(h), GWLP_USERDATA));
    if (fw && g_dir) g_dir->form_enter(fw, h);
    return 0;
  }
  if (m == WM_CHAR && w == '\r') return 0;
  return CallWindowProcA(g_edit_old, h, m, w, l);
}
LRESULT CALLBACK form_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  auto* fw = reinterpret_cast<FormWin*>(GetWindowLongPtrA(h, GWLP_USERDATA));
  switch (m) {
    case WM_COMMAND: if (fw && g_dir) g_dir->form_command(fw, LOWORD(w), HIWORD(w), reinterpret_cast<HWND>(l)); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: if (fw && g_dir) g_dir->form_closed(fw); return 0;
    default: break;
  }
  return DefWindowProcA(h, m, w, l);
}
}  // namespace

FURN_DEFINE_MODULE(Director, "Director", "1.0", "Furnarchy 4", "Manage Furnarchy scripts in a window, with script forms")
