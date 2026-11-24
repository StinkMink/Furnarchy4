// Quirky: gives what you type a "quirk" - pirate talk, backwards speech, uwu, stutter and so on. Quirks are plain text
// files in scripts\quirks; the right-click window lists them, edits them, makes new ones and tries them out live.
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "furn/text.hpp"
#include "quirk_logic.hpp"

namespace fs = std::filesystem;

class Quirky;
static Quirky* g_q = nullptr;
namespace {
enum : int { ID_LIST = 301, ID_USE, ID_OFF, ID_NEW, ID_DELETE, ID_FOLDER, ID_RELOAD, ID_EDIT, ID_FILE, ID_SAVE, ID_TRY, ID_OUT, ID_EMOTES, ID_SHOUTS, ID_WHISPERS, ID_MARKED, ID_PREFIX, ID_SUFFIX, ID_CLOSE };
constexpr const char* kWinClass = "Furnarchy4Quirky";
LRESULT CALLBACK q_proc(HWND, UINT, WPARAM, LPARAM);
HINSTANCE this_instance() {
  HMODULE m = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&q_proc), &m);
  return m;
}
std::string wtext(HWND h) {
  const int n = GetWindowTextLengthA(h);
  std::string s(static_cast<std::size_t>(n) + 1, '\0');
  GetWindowTextA(h, s.data(), n + 1);
  s.resize(static_cast<std::size_t>(n));
  return s;
}
std::string to_crlf(const std::string& s) {
  std::string o;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\r') continue;
    if (s[i] == '\n') o += '\r';
    o += s[i];
  }
  return o;
}
std::string from_crlf(const std::string& s) {
  std::string o;
  for (char c : s) if (c != '\r') o += c;
  return o;
}
std::string slurp(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
constexpr const char* kTemplate =
    "name: My quirk\r\nabout: What it does, in one line.\r\n\r\n"
    "# word: replaces a whole word (any case); a capital first letter is kept\r\nword: hello = greetings\r\n\r\n"
    "# swap: changes pieces inside each word (a pattern, then what it becomes). Add /i for any case.\r\nswap: /ing$/i = in'\r\n\r\n"
    "# text: like swap but sees the whole message\r\n# text: /good night/i = good night, sweet dreams\r\n\r\n"
    "# stutter: 20     stretch: 20     case: upper|lower|mock     reverse: text|words\r\n"
    "# start: Yarr      end: yo-ho-ho    maybe-end: 25 = Arr!\r\nmaybe-end: 25 = *flourish*\r\n";
}  // namespace

class Quirky final : public furn::Module {
 public:
  explicit Quirky(const FurnHost& h) : Module(h) { g_q = this; }
  ~Quirky() override { g_q = nullptr; }

  void on_start() override {
    register_command("quirk");
    register_command("quirky");
    root_ = fs::path(data_dir()).parent_path();
    qdir_ = root_ / "scripts" / "quirks";
    std::error_code ec;
    fs::create_directories(qdir_, ec);
    fs::create_directories(fs::path(data_dir()) / "quirky", ec);
    load_settings();
    rng_ = quirky::Rng(static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    reload();
  }
  void on_stop() override { if (win_ && IsWindow(win_)) DestroyWindow(win_); win_ = nullptr; }
  void on_enable(bool e) override { if (!e && win_) ShowWindow(win_, SW_HIDE); }
  void on_configure() override { open_window(); }

  void on_tick(unsigned ms) override {
    since_scan_ += ms;
    if (since_scan_ < 3000) return;
    since_scan_ = 0;
    if (scan_stamp() != stamp_) { reload(); if (win_ && IsWindowVisible(win_)) fill_list(selected_id()); }
  }

  void on_outbound(const FurnLine& line) override {
    if (line.revision != FURN_REV_REVISING || line.origin != FURN_ORIGIN_WIRE || !line.text) return;
    const quirky::Quirk* q = active();
    if (!q && prefix_.empty() && suffix_.empty()) return;
    const auto sp = quirky::split_line(line.text);
    if (!sp.kind || sp.body.empty()) return;
    if (sp.kind == ':' && !emotes_) return;
    if (sp.kind == '-' && !shouts_) return;
    if (sp.kind == 'w' && !whispers_) return;
    std::string body = sp.body;
    bool marked = false;
    if (q && sp.body.find('{') != std::string::npos) body = quirky::apply_marked(*q, sp.body, rng_, marked);
    if (!marked && (!marked_only_ || !q)) {
      if (q) body = quirky::apply(*q, sp.body, rng_);
      if (!prefix_.empty()) body = prefix_ + " " + body;
      if (!suffix_.empty()) body += " " + suffix_;
    }
    if (body.size() > 250) body.resize(250);
    if (body != sp.body) revise_line(sp.head + body);
  }

  bool on_command(const std::vector<std::string_view>& argv) override {
    if (argv.empty()) return false;
    const std::string c = quirky::lower(std::string(argv[0]));
    if (c != "quirk" && c != "quirky") return false;
    const std::string arg = argv.size() > 1 ? quirky::lower(std::string(argv[1])) : "";
    if (arg.empty()) {
      const auto* q = active();
      speak(q ? "[f] Quirk: " + furn::text::escape_markup(describe(*q)) : "[f] No quirk is active. <b>@quirk list</b> shows them, <b>@quirk window</b> opens the settings.");
    } else if (arg == "list") {
      reload();
      for (const auto& q : quirks_) speak("[f] <b>" + furn::text::escape_markup(q.id) + "</b> - " + furn::text::escape_markup(describe(q)) + (q.bad ? " (" + std::to_string(q.bad) + " line(s) skipped)" : ""));
      if (quirks_.empty()) speak("[f] No quirks found in the scripts\\quirks folder.");
    } else if (arg == "off") {
      mode_.clear();
      save_settings();
      speak("[f] Talking normally.");
    } else if (arg == "window" || arg == "settings" || arg == "config") {
      open_window();
    } else {
      reload();
      if (find(arg)) { mode_ = arg; save_settings(); speak("[f] Quirk: " + furn::text::escape_markup(describe(*find(arg)))); }
      else speak("[f] No such quirk. <b>@quirk list</b> shows them.", true);
    }
    return true;
  }

  // ---- window --------------------------------------------------------------------------------------------------
  LRESULT window_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
      case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        switch (id) {
          case ID_LIST:
            if (code == LBN_SELCHANGE) load_selected();
            else if (code == LBN_DBLCLK) use_selected();
            break;
          case ID_USE: use_selected(); break;
          case ID_OFF: mode_.clear(); save_settings(); fill_list(selected_id()); break;
          case ID_NEW: new_quirk(); break;
          case ID_DELETE: delete_selected(); break;
          case ID_FOLDER: ShellExecuteA(nullptr, "open", qdir_.string().c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
          case ID_RELOAD: reload(); fill_list(selected_id()); break;
          case ID_SAVE: save_file(); break;
          case ID_EDIT: case ID_TRY: if (code == EN_CHANGE && !loading_) update_preview(); break;
          case ID_EMOTES: case ID_SHOUTS: case ID_WHISPERS: case ID_MARKED: if (code == BN_CLICKED) read_options(); break;
          case ID_PREFIX: case ID_SUFFIX: if (code == EN_CHANGE && !loading_) read_options(); break;
          case ID_CLOSE: ShowWindow(h, SW_HIDE); break;
          default: break;
        }
        return 0;
      }
      case WM_CLOSE: ShowWindow(h, SW_HIDE); return 0;
      default: break;
    }
    return DefWindowProcA(h, m, wp, lp);
  }

 private:
  // ---- quirks ----
  const quirky::Quirk* find(const std::string& id) const {
    for (const auto& q : quirks_) if (q.id == id) return &q;
    return nullptr;
  }
  const quirky::Quirk* active() const { return mode_.empty() ? nullptr : find(mode_); }
  static std::string describe(const quirky::Quirk& q) { return q.name + (q.about.empty() ? "" : ": " + q.about); }
  std::uint64_t scan_stamp() const {
    std::uint64_t s = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(qdir_, ec)) {
      if (e.path().extension() != ".txt") continue;
      s += static_cast<std::uint64_t>(e.last_write_time(ec).time_since_epoch().count() / 10000) + e.file_size(ec) + 1;
    }
    return s;
  }
  void reload() {
    quirks_.clear();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(qdir_, ec)) {
      if (e.path().extension() != ".txt") continue;
      auto q = quirky::parse(e.path().filename().string(), slurp(e.path()));
      if (q.id.empty() || q.id == "off" || q.id == "list" || q.id == "window") continue;
      quirks_.push_back(std::move(q));
    }
    std::sort(quirks_.begin(), quirks_.end(), [](const auto& a, const auto& b) { return quirky::lower(a.name) < quirky::lower(b.name); });
    stamp_ = scan_stamp();
  }

  // ---- settings ----
  fs::path settings_path() const { return fs::path(data_dir()) / "quirky" / "settings.ini"; }
  void load_settings() {
    std::istringstream is(slurp(settings_path()));
    for (std::string l; std::getline(is, l);) {
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const std::string k = quirky::trim(l.substr(0, eq)), v = quirky::trim(l.substr(eq + 1));
      if (k == "mode") mode_ = v;
      else if (k == "emotes") emotes_ = v == "1";
      else if (k == "marked") marked_only_ = v == "1";
      else if (k == "shouts") shouts_ = v == "1";
      else if (k == "whispers") whispers_ = v == "1";
      else if (k == "prefix") prefix_ = v;
      else if (k == "suffix") suffix_ = v;
    }
  }
  void save_settings() const {
    std::ofstream f(settings_path(), std::ios::trunc);
    f << "mode=" << mode_ << "\nemotes=" << emotes_ << "\nshouts=" << shouts_ << "\nwhispers=" << whispers_ << "\nmarked=" << marked_only_ << "\nprefix=" << prefix_ << "\nsuffix=" << suffix_ << "\n";
  }

  // ---- window helpers ----
  HWND mk(const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id = 0, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), this_instance(), nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  }
  void open_window() {
    if (!win_ || !IsWindow(win_)) {
      WNDCLASSA wc{};
      wc.lpfnWndProc = q_proc;
      wc.hInstance = this_instance();
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
      wc.lpszClassName = kWinClass;
      RegisterClassA(&wc);
      RECT r{0, 0, 610, 514};
      const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
      AdjustWindowRectEx(&r, style, FALSE, WS_EX_TOOLWINDOW);
      win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kWinClass, "Quirky - Furnarchy", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                             static_cast<HWND>(client_window()), nullptr, this_instance(), nullptr);
      if (win_) furn::ui::skin(win_, data_dir());
      if (!win_) { speak("[f] Quirky: couldn't open its window.", true); return; }
      mk("STATIC", "Quirks (the * one is on):", 0, 10, 8, 180, 16);
      c_list_ = mk("LISTBOX", "", LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP | LBS_NOINTEGRALHEIGHT, 10, 26, 180, 250, ID_LIST, WS_EX_CLIENTEDGE);
      mk("BUTTON", "Use this quirk", BS_PUSHBUTTON | WS_TABSTOP, 10, 282, 180, 26, ID_USE);
      mk("BUTTON", "Talk normally (off)", BS_PUSHBUTTON | WS_TABSTOP, 10, 312, 180, 26, ID_OFF);
      mk("BUTTON", "New quirk", BS_PUSHBUTTON | WS_TABSTOP, 10, 346, 88, 26, ID_NEW);
      mk("BUTTON", "Delete", BS_PUSHBUTTON | WS_TABSTOP, 102, 346, 88, 26, ID_DELETE);
      mk("BUTTON", "Open folder", BS_PUSHBUTTON | WS_TABSTOP, 10, 376, 88, 26, ID_FOLDER);
      mk("BUTTON", "Reload", BS_PUSHBUTTON | WS_TABSTOP, 102, 376, 88, 26, ID_RELOAD);
      c_about_ = mk("STATIC", "", 0, 200, 8, 400, 30);
      mk("STATIC", "The quirk's rules (this is its text file; edit it, then Save):", 0, 200, 40, 400, 16);
      c_edit_ = mk("EDIT", "", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP, 200, 58, 400, 190, ID_EDIT, WS_EX_CLIENTEDGE);
      SendMessageA(c_edit_, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(ANSI_FIXED_FONT)), TRUE);
      mk("STATIC", "File name:", 0, 200, 256, 60, 16);
      c_file_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 262, 252, 170, 22, ID_FILE, WS_EX_CLIENTEDGE);
      mk("STATIC", ".txt", 0, 436, 256, 30, 16);
      mk("BUTTON", "Save", BS_PUSHBUTTON | WS_TABSTOP, 520, 250, 80, 26, ID_SAVE);
      mk("STATIC", "Try it:", 0, 200, 288, 40, 16);
      c_try_ = mk("EDIT", "Hello friend, how are you doing today?", ES_AUTOHSCROLL | WS_TABSTOP, 242, 284, 358, 22, ID_TRY, WS_EX_CLIENTEDGE);
      c_out_ = mk("EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 200, 312, 400, 44, ID_OUT, WS_EX_CLIENTEDGE);
      c_emotes_ = mk("BUTTON", "Emotes", BS_AUTOCHECKBOX | WS_TABSTOP, 200, 366, 62, 20, ID_EMOTES);
      c_shouts_ = mk("BUTTON", "Shouts", BS_AUTOCHECKBOX | WS_TABSTOP, 264, 366, 62, 20, ID_SHOUTS);
      c_whispers_ = mk("BUTTON", "Whispers", BS_AUTOCHECKBOX | WS_TABSTOP, 328, 366, 76, 20, ID_WHISPERS);
      c_marked_ = mk("BUTTON", "Only text in { } braces", BS_AUTOCHECKBOX | WS_TABSTOP, 408, 366, 192, 20, ID_MARKED);
      mk("STATIC", "Always start with", 0, 200, 394, 100, 16);
      c_prefix_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 302, 390, 120, 22, ID_PREFIX, WS_EX_CLIENTEDGE);
      mk("STATIC", "and end with", 0, 430, 394, 70, 16);
      c_suffix_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 502, 390, 98, 22, ID_SUFFIX, WS_EX_CLIENTEDGE);
      const HWND help = mk("STATIC", "Quirks only change what you send (say, plus emotes, shouts and whispers if ticked). Put { } around part of a message to change only that part, e.g. \"I {really mean it} ok\". Rules: word, swap, text, stutter, stretch, "
                   "case, reverse, start, end, maybe-start, maybe-end. Copy a quirk, change it, give it a new file name and Save to make your own.", 0, 200, 418, 400, 84);
      mk("BUTTON", "Close", BS_PUSHBUTTON | WS_TABSTOP, 10, 476, 180, 26, ID_CLOSE);
      {  // size the help text to what it really needs (fonts and display scaling differ) and grow the window to fit
        int need = 84;
        if (HDC dc = GetDC(help)) {
          HGDIOBJ old = SelectObject(dc, reinterpret_cast<HGDIOBJ>(SendMessageA(help, WM_GETFONT, 0, 0)));
          char t[1200] = {};
          GetWindowTextA(help, t, sizeof t);
          RECT rc{0, 0, 400, 0};
          DrawTextA(dc, t, -1, &rc, DT_WORDBREAK | DT_CALCRECT);
          SelectObject(dc, old);
          ReleaseDC(help, dc);
          need = rc.bottom + 8;
        }
        SetWindowPos(help, nullptr, 0, 0, 400, need, SWP_NOMOVE | SWP_NOZORDER);
        RECT cr{0, 0, 610, std::max(514, 418 + need + 14)};
        AdjustWindowRectEx(&cr, style, FALSE, WS_EX_TOOLWINDOW);
        SetWindowPos(win_, nullptr, 0, 0, cr.right - cr.left, cr.bottom - cr.top, SWP_NOMOVE | SWP_NOZORDER);
        if (HWND cb = GetDlgItem(win_, ID_CLOSE)) SetWindowPos(cb, nullptr, 10, 418 + need - 26, 180, 26, SWP_NOZORDER);
      }
    }
    reload();
    loading_ = true;
    SendMessageA(c_emotes_, BM_SETCHECK, emotes_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(c_marked_, BM_SETCHECK, marked_only_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(c_shouts_, BM_SETCHECK, shouts_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(c_whispers_, BM_SETCHECK, whispers_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextA(c_prefix_, prefix_.c_str());
    SetWindowTextA(c_suffix_, suffix_.c_str());
    loading_ = false;
    fill_list(mode_);
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }
  std::string selected_id() const {
    const int i = static_cast<int>(SendMessageA(c_list_, LB_GETCURSEL, 0, 0));
    return i >= 0 && i < static_cast<int>(ids_.size()) ? ids_[static_cast<std::size_t>(i)] : std::string();
  }
  void fill_list(const std::string& select) {
    SendMessageA(c_list_, LB_RESETCONTENT, 0, 0);
    ids_.clear();
    int sel = -1;
    for (const auto& q : quirks_) {
      if (q.id == select) sel = static_cast<int>(ids_.size());
      ids_.push_back(q.id);
      const std::string label = std::string(q.id == mode_ ? "* " : "   ") + q.name;
      SendMessageA(c_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    if (sel >= 0) SendMessageA(c_list_, LB_SETCURSEL, static_cast<WPARAM>(sel), 0);
    load_selected();
  }
  void load_selected() {
    const std::string id = selected_id();
    loading_ = true;
    if (id.empty()) {
      SetWindowTextA(c_edit_, "");
      SetWindowTextA(c_file_, "");
      SetWindowTextA(c_about_, "Pick a quirk on the left, or press New quirk.");
    } else {
      SetWindowTextA(c_edit_, to_crlf(slurp(qdir_ / (id + ".txt"))).c_str());
      SetWindowTextA(c_file_, id.c_str());
      const auto* q = find(id);
      SetWindowTextA(c_about_, q ? describe(*q).c_str() : "");
    }
    loading_ = false;
    update_preview();
  }
  void update_preview() {
    const auto q = quirky::parse("preview", from_crlf(wtext(c_edit_)));
    const std::string in = wtext(c_try_);
    std::string out = in;
    bool marked = false;
    if (!q.empty() && in.find('{') != std::string::npos) out = quirky::apply_marked(q, in, rng_, marked);
    if (!marked && (!marked_only_ || q.empty())) {
      if (!q.empty()) out = quirky::apply(q, in, rng_);
      if (!prefix_.empty()) out = prefix_ + " " + out;
      if (!suffix_.empty()) out += " " + suffix_;
    }
    std::string msg = out;
    if (q.bad) msg += "\r\n(" + std::to_string(q.bad) + " line(s) in the rules aren't understood and are skipped)";
    SetWindowTextA(c_out_, msg.c_str());
  }
  void read_options() {
    emotes_ = SendMessageA(c_emotes_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    marked_only_ = SendMessageA(c_marked_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    shouts_ = SendMessageA(c_shouts_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    whispers_ = SendMessageA(c_whispers_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    prefix_ = quirky::trim(wtext(c_prefix_));
    suffix_ = quirky::trim(wtext(c_suffix_));
    save_settings();
    update_preview();
  }
  void use_selected() {
    const std::string id = selected_id();
    if (id.empty()) { MessageBoxA(win_, "Pick a quirk in the list first.", "Quirky", MB_OK | MB_ICONINFORMATION); return; }
    mode_ = id;
    save_settings();
    fill_list(id);
  }
  void new_quirk() {
    SendMessageA(c_list_, LB_SETCURSEL, static_cast<WPARAM>(-1), 0);
    loading_ = true;
    SetWindowTextA(c_edit_, kTemplate);
    SetWindowTextA(c_file_, "my-quirk");
    SetWindowTextA(c_about_, "A new quirk: change the file name, edit the rules and press Save.");
    loading_ = false;
    update_preview();
    SetFocus(c_file_);
  }
  void save_file() {
    const std::string id = quirky::make_id(wtext(c_file_));
    if (id.empty() || id == "off" || id == "list" || id == "window") { MessageBoxA(win_, "Give the quirk a file name (letters, digits and dashes).", "Quirky", MB_OK | MB_ICONINFORMATION); return; }
    const fs::path p = qdir_ / (id + ".txt");
    std::error_code ec;
    if (fs::exists(p, ec) && id != selected_id() &&
        MessageBoxA(win_, ("A quirk called '" + id + "' already exists. Replace it?").c_str(), "Quirky", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) { MessageBoxA(win_, "Couldn't write the file.", "Quirky", MB_OK | MB_ICONWARNING); return; }
    f << from_crlf(wtext(c_edit_));
    f.close();
    reload();
    fill_list(id);
  }
  void delete_selected() {
    const std::string id = selected_id();
    if (id.empty()) return;
    if (MessageBoxA(win_, ("Delete the quirk '" + id + "'? Its file is removed.").c_str(), "Quirky", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    std::error_code ec;
    fs::remove(qdir_ / (id + ".txt"), ec);
    if (mode_ == id) { mode_.clear(); save_settings(); }
    reload();
    fill_list("");
  }

  fs::path root_, qdir_;
  std::vector<quirky::Quirk> quirks_;
  std::vector<std::string> ids_;
  std::string mode_, prefix_, suffix_;
  bool marked_only_ = false, emotes_ = false, shouts_ = false, whispers_ = false, loading_ = false;
  quirky::Rng rng_;
  unsigned since_scan_ = 0;
  std::uint64_t stamp_ = 0;
  HWND win_ = nullptr, c_list_ = nullptr, c_about_ = nullptr, c_edit_ = nullptr, c_file_ = nullptr, c_try_ = nullptr, c_out_ = nullptr,
       c_marked_ = nullptr, c_emotes_ = nullptr, c_shouts_ = nullptr, c_whispers_ = nullptr, c_prefix_ = nullptr, c_suffix_ = nullptr;
};

namespace {
LRESULT CALLBACK q_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return g_q ? g_q->window_proc(h, m, w, l) : DefWindowProcA(h, m, w, l); }
}  // namespace

FURN_DEFINE_MODULE(Quirky, "Quirky", "1.0", "Furnarchy 4 (from the Typing Quirks module)", "Gives your typing a quirk: pirate, backwards, uwu, stutter... with an editor for your own")
