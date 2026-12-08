// Outfits: save your description and colours under a trigger word and put them on with one command.
// Port of outfits.js 1.0.0. Right-clicking the icon opens the outfit window.
//   outfit               open the window          outfit NAME            put an outfit on
//   outfit save NAME     keep what you wear       outfit desc NAME TEXT  set an outfit's description
//   outfit del NAME      delete an outfit
// Long description (per character, up to 300 words / 2000 characters, far more than the client's own box allows):
//   @desc-edit  open the text file   @desc-reload  use it now   @desc-auto  use it at every login   @desc-delete  remove it
#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include <cstring>

#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "furn/text.hpp"
#include "outfit_logic.hpp"

namespace fs = std::filesystem;
using outfits::Outfit;

namespace {
enum Id { ID_LIST = 101, ID_NAME, ID_DESC, ID_COLORS, ID_SAVE, ID_WEAR, ID_DEL, ID_CLOSE, ID_FILL, ID_INFO, ID_STATUS };
LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
const char kClass[] = "FurnarchyOutfitsWindow";
}  // namespace
class OutfitsModule;
static OutfitsModule* g_mod = nullptr;

class OutfitsModule final : public furn::Module {
 public:
  explicit OutfitsModule(const FurnHost& h) : Module(h) { g_mod = this; }
  ~OutfitsModule() override { g_mod = nullptr; }

  void on_start() override {
    register_command("outfit");
    for (const char* c : {"desc-auto", "desc-reload", "desc-edit", "desc-delete"}) register_command(c);
    ldir_ = fs::path(data_dir()) / "longdesc";
    {
      std::ifstream a(ldir_ / "auto.txt", std::ios::binary);
      char ch = '1';  // on by default: a long description you wrote is meant to be used
      if (a.get(ch) && ch == '0') auto_long_ = false;
    }
    dir_ = fs::path(data_dir());
    std::ifstream f(dir_ / "outfits.txt", std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    list_ = outfits::parse(ss.str());
  }
  void on_stop() override { desc_long_set(""); if (win_ && IsWindow(win_)) DestroyWindow(win_); }
  void on_enable(bool on) override { if (on) apply_long(false); else desc_long_set(""); }
  void on_logged_in() override { apply_long(false); }
  void on_player_info() override { apply_long(false); }
  void on_disconnected() override { queue_.clear(); }

  // The proxy itself remembers your description and colour code from login (and from looking at yourself),
  // so this works even when Outfits was enabled after you logged in.
  void refresh() {
    const std::string d = self_description(), c = self_colors();
    if (!d.empty()) last_desc_ = d;
    if (!c.empty()) my_colors_ = c;
  }

  void on_tick(unsigned ms) override {
    if (queue_.empty()) return;
    wait_ -= static_cast<int>(ms);
    if (wait_ > 0) return;
    wait_ = 1200;  // one line at a time, a moment apart
    const std::string line = queue_.front();
    queue_.erase(queue_.begin());
    if (line.compare(0, 5, "desc ") == 0) desc_set_base(line.substr(5));  // tags (Amp and the like) stay on
    else send_to_server(line);
  }

  bool on_command(const std::vector<std::string_view>& a) override {
    refresh();
    if (!a.empty() && a[0].rfind("desc-", 0) == 0) return long_command(std::string(a[0]));
    if (a.empty() || a[0] != "outfit") return false;
    if (a.size() == 1) { open_window(); return true; }
    const std::string sub = outfits::lower(std::string(a[1]));
    std::string rest;
    for (std::size_t i = 1; i < a.size(); ++i) rest += (i > 1 ? " " : "") + std::string(a[i]);
    if (sub == "save" && a.size() >= 3) {
      const std::string name(a[2]);
      if (!outfits::valid_trigger(name)) { speak("A trigger word can't contain spaces.", true); return true; }
      Outfit* o = outfits::find(list_, name);
      if (!o) { list_.push_back({name, "", ""}); o = &list_.back(); }
      if (!my_colors_.empty()) o->colors = my_colors_;
      if (!last_desc_.empty()) o->text = last_desc_;
      store();
      speak("Saved outfit " + esc(name) + ": " + (o->colors.empty() ? "no colors" : "colors") + ", " +
            (o->text.empty() ? "no description (use outfit desc NAME TEXT)" : "description") + ".");
    } else if (sub == "desc" && a.size() >= 4) {
      const std::string name(a[2]);
      std::string text;
      for (std::size_t i = 3; i < a.size(); ++i) text += (i > 3 ? " " : "") + std::string(a[i]);
      Outfit* o = outfits::find(list_, name);
      if (!o) { if (!outfits::valid_trigger(name)) { speak("A trigger word can't contain spaces.", true); return true; } list_.push_back({name, "", ""}); o = &list_.back(); }
      o->text = outfits::one_line(text);
      store();
      speak("Description saved for " + esc(o->name) + ".");
    } else if ((sub == "del" || sub == "delete") && a.size() >= 3) {
      const std::string name(a[2]);
      const auto n = list_.size();
      list_.erase(std::remove_if(list_.begin(), list_.end(),
                                 [&](const Outfit& o) { return outfits::lower(o.name) == outfits::lower(name); }), list_.end());
      store();
      speak(list_.size() < n ? "Deleted." : "No outfit with that name.");
    } else if (sub == "list") {
      if (list_.empty()) speak("No outfits yet. Type outfit to open the outfit window.");
      for (const auto& o : list_) speak(esc(o.name));
    } else {
      Outfit* o = outfits::find(list_, rest);
      if (!o) speak("No outfit named " + esc(rest) + ". Type outfit to open the window.", true);
      else wear(*o);
    }
    return true;
  }

  void on_configure() override { open_window(); }

  // ---- long description ---------------------------------------------------------------------
  fs::path long_path() const {
    const std::string n = player_name();
    return n.empty() ? fs::path() : ldir_ / outfits::long_file_name(n);
  }
  static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
  }
  /// Loads this character's file and makes it the description the server gets. `say` reports what happened.
  void apply_long(bool say) {
    const fs::path p = long_path();
    if (p.empty()) { if (say) speak("Log in first; the long description is kept per character.", true); return; }
    std::error_code ec;
    if (!fs::exists(p, ec)) { if (say) speak("No long description yet. Type @desc-edit to write one.", true); return; }
    if (!say && !auto_long_) return;
    std::string t = outfits::normalize_long(slurp(p));
    if (t.empty()) { if (say) speak("The description file is empty, nothing done.", true); return; }
    std::string why;
    t = outfits::limit_long(t, &why);
    const bool cut = !why.empty();
    desc_long_set(t);
    const std::string cutmsg = "It is longer than the limit (" + std::to_string(outfits::kMaxWords) + " words, so tags still fit), so the end was cut off.";
    if (say) speak("Long description in use (" + std::to_string(t.size()) + " characters)." + (cut ? " " + cutmsg : ""));
    else if (cut) speak("Your long description: " + cutmsg, true);
  }
  bool long_command(const std::string& c) {
    if (c == "desc-auto") {
      auto_long_ = !auto_long_;
      std::error_code ec;
      fs::create_directories(ldir_, ec);
      std::ofstream(ldir_ / "auto.txt", std::ios::binary | std::ios::trunc) << (auto_long_ ? '1' : '0');
      speak(auto_long_ ? "The long description will be used at every login." : "The long description is off at login (@desc-reload still uses it).");
      if (auto_long_) apply_long(true); else desc_long_set("");
      return true;
    }
    if (c == "desc-reload") { apply_long(true); return true; }
    const fs::path p = long_path();
    if (p.empty()) { speak("Log in first; the long description is kept per character.", true); return true; }
    if (c == "desc-edit") {
      std::error_code ec;
      fs::create_directories(ldir_, ec);
      if (!fs::exists(p, ec)) {  // start from what you wear now, so there is something to extend
        refresh();
        std::ofstream(p, std::ios::binary | std::ios::trunc) << last_desc_;
      }
      ShellExecuteW(nullptr, L"open", p.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      speak("Opened your long description. Save the file, then type @desc-reload.");
      return true;
    }
    if (c == "desc-delete") {
      std::error_code ec;
      const bool had = fs::remove(p, ec);
      desc_long_set("");
      speak(had ? "Long description deleted; your normal description is back." : "There was no long description to delete.");
      return true;
    }
    return false;
  }

  // ---- window -----------------------------------------------------------------------------
  void open_window() {
    refresh();
    if (win_ && IsWindow(win_)) {
      ShowWindow(win_, SW_RESTORE);
      SetForegroundWindow(win_);
      refresh_list();
      return;
    }
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&wnd_proc), &inst);
    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    RegisterClassA(&wc);  // fails harmlessly if already registered

    const HWND owner = GetAncestor(GetActiveWindow(), GA_ROOTOWNER);
    RECT r{0, 0, 560, 372};
    const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&r, style, FALSE);
    const int w = r.right - r.left, h = r.bottom - r.top;
    RECT area{};
    if (owner) GetWindowRect(owner, &area);
    else SystemParametersInfoA(SPI_GETWORKAREA, 0, &area, 0);
    win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kClass, "Outfits", style, area.left + (area.right - area.left - w) / 2,
                           area.top + (area.bottom - area.top - h) / 2, w, h, owner, nullptr, inst, nullptr);
    if (win_) furn::ui::skin(win_, data_dir());
    if (!win_) { speak("Could not open the outfit window.", true); return; }
    const auto mk = [&](const char* cls, const char* text, DWORD st, int x, int y, int cw, int ch, int id, DWORD ex = 0) {
      const HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | st, x, y, cw, ch, win_,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
      SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      return c;
    };
    mk("STATIC", "Saved outfits", 0, 12, 10, 170, 16, 0);
    listbox_ = mk("LISTBOX", "", WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 12, 30, 170, 280, ID_LIST, WS_EX_CLIENTEDGE);
    mk("STATIC", "Trigger word (used as: @outfit word)", 0, 196, 10, 350, 16, 0);
    name_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 196, 30, 352, 24, ID_NAME, WS_EX_CLIENTEDGE);
    mk("STATIC", "Description", 0, 196, 64, 200, 16, 0);
    mk("BUTTON", "Use my current description", BS_PUSHBUTTON, 396, 60, 152, 22, ID_FILL);
    desc_ = mk("EDIT", "", ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, 196, 86, 352, 120, ID_DESC, WS_EX_CLIENTEDGE);
    colors_chk_ = mk("BUTTON", "Replace the saved colors with my current colors", BS_AUTOCHECKBOX, 196, 216, 352, 20, ID_COLORS);
    info_ = mk("STATIC", "", 0, 196, 240, 352, 34, ID_INFO);
    mk("BUTTON", "Save outfit", BS_DEFPUSHBUTTON, 196, 284, 110, 28, ID_SAVE);
    mk("BUTTON", "Wear it", BS_PUSHBUTTON, 314, 284, 110, 28, ID_WEAR);
    mk("BUTTON", "Delete", BS_PUSHBUTTON, 432, 284, 116, 28, ID_DEL);
    status_ = mk("STATIC", "", SS_LEFT, 12, 324, 536, 36, ID_STATUS);
    mk("BUTTON", "Close", BS_PUSHBUTTON, 12, 316, 0, 0, ID_CLOSE);  // hidden helper: Esc/close via the title bar
    refresh_list();
    new_outfit();
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }

  void command(int id, int code) {
    switch (id) {
      case ID_LIST:
        if (code == LBN_SELCHANGE) select(static_cast<int>(SendMessageA(listbox_, LB_GETCURSEL, 0, 0)));
        break;
      case ID_FILL:
        refresh();
        SetWindowTextA(desc_, last_desc_.c_str());
        status(last_desc_.empty() ? "No description known yet: click your own character in the game once." : "Filled in your current description.");
        break;
      case ID_SAVE: save_from_window(); break;
      case ID_WEAR: {
        const std::string n = text_of(name_);
        if (Outfit* o = outfits::find(list_, n)) wear(*o);
        else status("Save the outfit first, then wear it.");
        break;
      }
      case ID_DEL: {
        const std::string n = text_of(name_);
        const auto before = list_.size();
        list_.erase(std::remove_if(list_.begin(), list_.end(),
                                   [&](const Outfit& o) { return outfits::lower(o.name) == outfits::lower(n); }), list_.end());
        if (list_.size() < before) { store(); refresh_list(); new_outfit(); status("Deleted " + n + "."); }
        else status("Select an outfit to delete.");
        break;
      }
      case ID_CLOSE: DestroyWindow(win_); break;
      default: break;
    }
  }
  void closed() { win_ = nullptr; }


 private:
  static std::string esc(const std::string& s) { return furn::text::escape_markup(s); }
  static std::string text_of(HWND c) {
    const int n = GetWindowTextLengthA(c);
    std::string s(static_cast<std::size_t>(n) + 1, '\0');
    GetWindowTextA(c, s.data(), n + 1);
    s.resize(static_cast<std::size_t>(n));
    return s;
  }
  void status(const std::string& s) { if (status_) SetWindowTextA(status_, s.c_str()); }

  void refresh_list() {
    SendMessageA(listbox_, LB_RESETCONTENT, 0, 0);
    for (const auto& o : list_) SendMessageA(listbox_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(o.name.c_str()));
  }
  void new_outfit() {
    refresh();
    SetWindowTextA(name_, "");
    SetWindowTextA(desc_, last_desc_.c_str());
    SendMessageA(colors_chk_, BM_SETCHECK, my_colors_.empty() ? BST_UNCHECKED : BST_CHECKED, 0);
    SetWindowTextA(info_, my_colors_.empty() ? "Your current colors are not known yet (they are learned when you enter a map)."
                                             : "New outfit: your current colors will be saved with it.");
    status("Type a trigger word, adjust the description, then press Save outfit.");
  }
  void select(int idx) {
    if (idx < 0 || static_cast<std::size_t>(idx) >= list_.size()) return;
    const Outfit& o = list_[static_cast<std::size_t>(idx)];
    SetWindowTextA(name_, o.name.c_str());
    SetWindowTextA(desc_, o.text.c_str());
    SendMessageA(colors_chk_, BM_SETCHECK, BST_UNCHECKED, 0);
    SetWindowTextA(info_, o.colors.empty() ? "This outfit has no saved colors. Tick the box to save your current colors."
                                           : "This outfit has saved colors (kept unless you tick the box).");
    status("Use \"@outfit " + o.name + "\" in chat to wear it.");
  }
  void save_from_window() {
    const std::string name = text_of(name_);
    if (!outfits::valid_trigger(name)) { status("The trigger word must be one word, without spaces."); return; }
    Outfit* o = outfits::find(list_, name);
    if (!o) { list_.push_back({name, "", ""}); o = &list_.back(); }
    o->name = name;
    o->text = outfits::one_line(text_of(desc_));
    const bool take = SendMessageA(colors_chk_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    std::string note;
    if (take) {
      if (my_colors_.empty()) note = " (your colors are not known yet, so none were saved)";
      else o->colors = my_colors_;
    }
    store();
    refresh_list();
    const int at = static_cast<int>(SendMessageA(listbox_, LB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(name.c_str())));
    if (at >= 0) SendMessageA(listbox_, LB_SETCURSEL, static_cast<WPARAM>(at), 0);
    SetWindowTextA(info_, o->colors.empty() ? "This outfit has no saved colors." : "This outfit has saved colors.");
    status("Saved. Use \"@outfit " + name + "\" in chat to wear it" + note + ".");
  }

  void wear(const Outfit& o) {
    const auto steps = outfits::wear_steps(o);
    if (steps.empty()) { speak("Outfit " + esc(o.name) + " has no description or colors saved.", true); return; }
    queue_ = steps;
    wait_ = 0;
    speak("Wearing " + esc(o.name) + (o.colors.empty() ? "" : " (changing colors needs Silver Sponsorship or better)") + ".");
  }
  void store() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "outfits.txt", std::ios::binary | std::ios::trunc);
    f << outfits::serialize(list_);
  }

  fs::path dir_, ldir_;
  bool auto_long_ = true;
  std::vector<Outfit> list_;
  std::string my_colors_, last_desc_;
  std::vector<std::string> queue_;
  int wait_ = 0;
  HWND win_ = nullptr, listbox_ = nullptr, name_ = nullptr, desc_ = nullptr, colors_chk_ = nullptr, info_ = nullptr, status_ = nullptr;
};

namespace {
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_COMMAND:
      if (g_mod) g_mod->command(LOWORD(w), HIWORD(w));
      return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
      if (g_mod) g_mod->closed();
      return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
}  // namespace

FURN_DEFINE_MODULE(OutfitsModule, "Outfits", "1.1.0", "Port of Outfits by furc-relay",
                   "Save your description and colors under a trigger word and switch with one command")
