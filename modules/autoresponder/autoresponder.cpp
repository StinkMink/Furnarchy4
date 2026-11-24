// Auto-Responder module adapter (with the right-click settings window).
#include <windows.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "ar_logic.hpp"
#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "furn/text.hpp"
#include "furn/wire.hpp"
#include "idle_logic.hpp"

namespace fs = std::filesystem;

class AutoResponder;
static AutoResponder* g_ar = nullptr;
namespace {
enum : int { ID_MASTER = 201, ID_LIST, ID_SCOPE, ID_PATTERN, ID_REPLY, ID_SAYBACK, ID_RULEON, ID_ADD, ID_UPDATE, ID_DELETE, ID_UP, ID_DOWN, ID_COOLDOWN, ID_PERMIN, ID_APPLY, ID_CLOSE, ID_AUTOIDLE, ID_AWAYTAG, ID_AWAYMSG, ID_REPORT, ID_APPLYAWAY };
constexpr const char* kWinClass = "Furnarchy4AutoResponder";
LRESULT CALLBACK ar_proc(HWND, UINT, WPARAM, LPARAM);
HINSTANCE this_instance() {
  HMODULE m = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&ar_proc), &m);
  return m;
}
std::string wtext(HWND h) { char b[2048] = {}; GetWindowTextA(h, b, sizeof b); return b; }
}  // namespace

namespace {
std::int64_t now_ms() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
std::string slurp(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
void spit(const fs::path& p, const std::string& t, bool append = false) {
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  std::ofstream f(p, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
  f << t;
}
// "(<name shortname='x'>Name</name>: text"  /  "(<font color='emote'><name shortname='x'>Name</name> text</font>"
struct Said { autoresp::Scope kind; std::string name, short_name, text; };
std::optional<Said> parse_chat(std::string_view line) {
  constexpr std::string_view sp = "(<name shortname='", em = "(<font color='emote'><name shortname='";
  autoresp::Scope kind;
  std::size_t at;
  if (line.starts_with(sp)) { kind = autoresp::Scope::Say; at = sp.size(); }
  else if (line.starts_with(em)) { kind = autoresp::Scope::Emote; at = em.size(); }
  else return std::nullopt;
  const auto q = line.find('\'', at);
  if (q == std::string_view::npos) return std::nullopt;
  Said s;
  s.kind = kind;
  s.short_name = std::string(line.substr(at, q - at));
  const auto gt = line.find('>', q);
  const auto close = line.find("</name>", gt == std::string_view::npos ? q : gt);
  if (gt == std::string_view::npos || close == std::string_view::npos) return std::nullopt;
  s.name = std::string(line.substr(gt + 1, close - gt - 1));
  auto rest = line.substr(close + 7);
  if (kind == autoresp::Scope::Say) {
    if (!rest.starts_with(": ")) return std::nullopt;
    rest.remove_prefix(2);
  } else {
    if (rest.ends_with("</font>")) rest.remove_suffix(7);
  }
  s.text = furn::text::strip_markup(rest);
  return s;
}
// What the user's client sends that counts as "a message was really sent": speech, emote, shout or whisper.
bool is_chat_message(std::string_view t) {
  if (t.empty()) return false;
  if (t[0] == '"' || t[0] == ':' || t[0] == '-') return t.size() > 1;
  return t.size() > 3 && (t.starts_with("wh ") || t.starts_with("WH ") || t.starts_with("Wh "));
}
}  // namespace

class AutoResponder final : public furn::Module {
 public:
  explicit AutoResponder(const FurnHost& h) : Module(h), core_(set_), idle_(idle_set_, idle_sink_) { g_ar = this; }
  ~AutoResponder() override { g_ar = nullptr; }

  void on_start() override {
    dir_ = fs::path(data_dir());
    register_command("ar");
    register_command("autorespond");
    for (const char* c : {"afk", "aff", "afflock", "affunlock", "idle"}) register_command(c);
    tag_id_ = desctag_register();
    load();
    load_idle();
    if (set_.rules.empty()) {
      autoresp::parse_rules(set_, "whisper | * | Hi %name, I'm not at my keyboard right now. I'll get back to you!");
      set_.enabled = false;  // ship the example off: nobody should auto-reply by surprise
    }
  }
  void on_enable(bool e) override {
    idle_.set_enabled(e, now_ms());
    if (!e) { core_.reset_memory(); if (win_) ShowWindow(win_, SW_HIDE); }
  }
  void on_disconnected() override { core_.reset_memory(); idle_.on_disconnected(); }
  void on_logged_in() override { load_idle_profile(); }
  void on_player_info() override { load_idle_profile(); }
  void on_tick(unsigned) override {
    const auto t = now_ms();
    idle_.tick(t, t - static_cast<std::int64_t>(idle_ms()));
  }
  void on_outbound(const FurnLine& line) override {
    // Only a message that is really sent brings you back from away; other keys, the mouse and movement never do.
    if (line.origin != FURN_ORIGIN_WIRE || !line.text) return;
    const std::string_view t = line.text;
    if (t == furn::wire::kKeepAlive) return;
    if (is_chat_message(t)) idle_.on_message_sent(now_ms());
    else idle_.on_input(now_ms());
  }

  void on_inbound(const FurnLine& line) override {
    if (!line.text || line.origin != FURN_ORIGIN_WIRE) return;
    std::string_view t = line.text;
    std::optional<autoresp::Reply> r;
    if (auto w = furn::wire::parse_inbound_whisper(t)) {
      r = core_.on_message(autoresp::Scope::Whisper, w->from_name, w->from_short, furn::text::strip_markup(w->message), player_name(), now_ms());
      if (r) log("whisper from " + w->from_name + ": " + w->message);
      else idle_.on_whisper_in(w->from_short, w->from_name, now_ms());  // no rule answered: the away reply may
    } else if (auto s = parse_chat(t)) {
      r = core_.on_message(s->kind, s->name, s->short_name, s->text, player_name(), now_ms());
      if (r) log(std::string(autoresp::scope_name(s->kind)) + " from " + s->name + ": " + s->text);
    } else if (auto e = furn::wire::parse_whisper_echo(t)) {
      idle_.on_whisper_out(e->to_short, now_ms());
    }
    if (!r) return;
    if (r->say_back) send_to_server("\"" + r->text);
    else send_to_server(furn::wire::encode_whisper("%" + r->target_short, r->text));
    log("  -> " + r->text);
  }

  bool on_command(const std::vector<std::string_view>& argv) override {
    if (argv.empty()) return false;
    std::vector<std::string> a(argv.begin(), argv.end());
    if (a[0] == "idle") { idle_command(a); return true; }
    if (a[0] == "afk" || a[0] == "aff" || a[0] == "afflock" || a[0] == "affunlock") return idle_.command(a, now_ms());
    if (a.size() < 2 || a[1] == "status") { status(); return true; }
    const std::string& sub = a[1];
    if (sub == "window" || sub == "settings" || sub == "config") { open_window(); return true; }
    if (sub == "on" || sub == "off") {
      set_.enabled = sub == "on";
      save();
      explain(set_.enabled ? "Auto-Responder is ON. Replies will be sent automatically." : "Auto-Responder is off.");
    } else if (sub == "list") {
      std::ostringstream o;
      if (set_.rules.empty()) o << "No rules.";
      int i = 1;
      for (const auto& r : set_.rules) o << i++ << ". " << furn::text::escape_markup(autoresp::serialize_rule(r)) << "\n";
      explain(o.str());
    } else if (sub == "add" && a.size() >= 5) {
      // @ar add <scope> <pattern> <reply...>   (quote the pattern if it has spaces)
      std::string scope = a[2];
      autoresp::Rule r;
      if (!scope.empty() && scope.back() == '!') { r.say_back = true; scope.pop_back(); }
      const auto sc = autoresp::parse_scope(scope);
      if (!sc) { speak("Scope must be whisper, say, emote or any.", true); return true; }
      r.scope = *sc;
      r.pattern = a[3];
      for (std::size_t i = 4; i < a.size(); ++i) r.reply += (i > 4 ? " " : "") + a[i];
      set_.rules.push_back(r);
      save();
      explain("Rule " + std::to_string(set_.rules.size()) + " added.");
    } else if ((sub == "del" || sub == "toggle") && a.size() >= 3) {
      const auto n = std::atoi(a[2].c_str());
      if (n < 1 || n > static_cast<int>(set_.rules.size())) { speak("No such rule.", true); return true; }
      if (sub == "del") set_.rules.erase(set_.rules.begin() + (n - 1));
      else { auto& rr = set_.rules[static_cast<std::size_t>(n - 1)]; rr.enabled = !rr.enabled; }
      save();
      explain(sub == "del" ? "Rule removed." : "Rule toggled.");
    } else if (sub == "clear") {
      set_.rules.clear();
      save();
      explain("All rules removed.");
    } else if (sub == "cooldown" && a.size() >= 3) {
      set_.cooldown_sec = std::max(0, std::atoi(a[2].c_str()));
      save();
      explain("Each person gets at most one reply every " + std::to_string(set_.cooldown_sec) + " seconds.");
    } else if (sub == "log") {
      const auto p = (dir_ / "log.txt").string();
      explain("The log is at " + p);
    } else if (sub == "reset") {
      core_.reset_memory();
      explain("Forgot who has been answered.");
    } else {
      explain("@ar on|off|status|list|add <scope> <pattern> <reply>|del N|toggle N|clear|cooldown <sec>|reset|log\n"
              "Scope: whisper, say, emote or any (add ! to answer in the room). A plain pattern means \"contains\"; * and ? are wildcards.\n"
              "Reply may use %name %short %message %player.");
    }
    return true;
  }
  void on_configure() override { open_window(); }
  void on_stop() override {
    desctag_set(tag_id_, "");
    desctag_unregister(tag_id_);
    if (win_ && IsWindow(win_)) DestroyWindow(win_);
    win_ = nullptr;
  }

  // ---- settings window ------------------------------------------------------------------------------------------
  LRESULT window_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
      case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        switch (id) {
          case ID_MASTER: if (code == BN_CLICKED) { set_.enabled = SendMessageA(c_master_, BM_GETCHECK, 0, 0) == BST_CHECKED; save(); } break;
          case ID_LIST: if (code == LBN_SELCHANGE) load_fields(); break;
          case ID_ADD: add_rule(); break;
          case ID_UPDATE: update_rule(); break;
          case ID_DELETE: delete_rule(); break;
          case ID_UP: move_rule(-1); break;
          case ID_DOWN: move_rule(1); break;
          case ID_APPLY: apply_limits(); break;
          case ID_APPLYAWAY: apply_away(); break;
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
  static constexpr const char* kScopes[4] = {"whisper", "say", "emote", "any"};
  HWND mk(const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id = 0, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), this_instance(), nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  }
  void open_window() {
    if (!win_ || !IsWindow(win_)) {
      WNDCLASSA wc{};
      wc.lpfnWndProc = ar_proc;
      wc.hInstance = this_instance();
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
      wc.lpszClassName = kWinClass;
      RegisterClassA(&wc);
      RECT r{0, 0, 570, 612};
      const DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
      AdjustWindowRectEx(&r, style, FALSE, WS_EX_TOOLWINDOW);
      win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kWinClass, "Auto-Responder - Furnarchy", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                             static_cast<HWND>(client_window()), nullptr, this_instance(), nullptr);
      if (win_) furn::ui::skin(win_, data_dir());
      if (!win_) { speak("[f] Auto-Responder: couldn't open its window.", true); return; }
      c_master_ = mk("BUTTON", "Auto-Responder is on (replies are sent automatically)", BS_AUTOCHECKBOX | WS_TABSTOP, 10, 8, 400, 20, ID_MASTER);
      mk("STATIC", "Rules, checked from the top. The first rule that matches answers:", 0, 10, 34, 440, 16);
      c_list_ = mk("LISTBOX", "", LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP | LBS_NOINTEGRALHEIGHT, 10, 52, 550, 130, ID_LIST, WS_EX_CLIENTEDGE);
      mk("STATIC", "When it is a", 0, 10, 195, 70, 16);
      c_scope_ = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP, 82, 191, 90, 120, ID_SCOPE);
      for (const char* n : kScopes) SendMessageA(c_scope_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(n));
      mk("STATIC", "and the message matches", 0, 184, 195, 140, 16);
      c_pattern_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 328, 191, 232, 22, ID_PATTERN, WS_EX_CLIENTEDGE);
      mk("STATIC", "Reply", 0, 10, 227, 40, 16);
      c_reply_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 55, 223, 505, 22, ID_REPLY, WS_EX_CLIENTEDGE);
      c_sayback_ = mk("BUTTON", "Say the reply in the room instead of whispering it", BS_AUTOCHECKBOX | WS_TABSTOP, 55, 252, 300, 20, ID_SAYBACK);
      c_ruleon_ = mk("BUTTON", "This rule is on", BS_AUTOCHECKBOX | WS_TABSTOP, 400, 252, 160, 20, ID_RULEON);
      mk("BUTTON", "Add as new rule", BS_PUSHBUTTON | WS_TABSTOP, 10, 282, 110, 26, ID_ADD);
      mk("BUTTON", "Update selected", BS_PUSHBUTTON | WS_TABSTOP, 126, 282, 110, 26, ID_UPDATE);
      mk("BUTTON", "Delete", BS_PUSHBUTTON | WS_TABSTOP, 242, 282, 70, 26, ID_DELETE);
      mk("BUTTON", "Move up", BS_PUSHBUTTON | WS_TABSTOP, 440, 282, 56, 26, ID_UP);
      mk("BUTTON", "Down", BS_PUSHBUTTON | WS_TABSTOP, 502, 282, 58, 26, ID_DOWN);
      mk("STATIC", "Answer each person at most once every", 0, 10, 325, 220, 16);
      c_cool_ = mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 232, 321, 50, 22, ID_COOLDOWN, WS_EX_CLIENTEDGE);
      mk("STATIC", "seconds, and send at most", 0, 290, 325, 140, 16);
      c_permin_ = mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 430, 321, 40, 22, ID_PERMIN, WS_EX_CLIENTEDGE);
      mk("STATIC", "replies a minute.", 0, 476, 325, 90, 16);
      mk("BUTTON", "Apply", BS_PUSHBUTTON | WS_TABSTOP, 10, 352, 80, 26, ID_APPLY);
      mk("STATIC", "A plain pattern means \"contains\"; * matches any run of characters and ? any one. The reply can use %name (their name), "
                   "%short (their short name), %message (what they said) and %player (your name).", 0, 100, 350, 460, 52);
      mk("STATIC", "", SS_ETCHEDHORZ, 10, 410, 550, 2);
      mk("STATIC", "Away status (Idle Hands). Only a message you really send brings you back (unless you used @afflock).", 0, 10, 418, 550, 16);
      mk("STATIC", "Go away automatically after", 0, 10, 446, 170, 16);
      c_autoidle_ = mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 180, 442, 50, 22, ID_AUTOIDLE, WS_EX_CLIENTEDGE);
      mk("STATIC", "seconds of no activity (0 = never).", 0, 238, 446, 320, 16);
      mk("STATIC", "Description tag while away", 0, 10, 476, 150, 16);
      c_awaytag_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 165, 472, 395, 22, ID_AWAYTAG, WS_EX_CLIENTEDGE);
      mk("STATIC", "Whisper reply while away", 0, 10, 506, 150, 16);
      c_awaymsg_ = mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 165, 502, 395, 22, ID_AWAYMSG, WS_EX_CLIENTEDGE);
      c_report_ = mk("BUTTON", "Say how long I was away when I come back", BS_AUTOCHECKBOX | WS_TABSTOP, 10, 534, 320, 20, ID_REPORT);
      mk("BUTTON", "Apply away settings", BS_PUSHBUTTON | WS_TABSTOP, 400, 530, 160, 26, ID_APPLYAWAY);
      mk("STATIC", "Tag and reply can use %d %h %m %s (time away), %player and %idlemsg; an empty reply turns replying off. "
                   "Commands: @afk [reason], @aff [time], @afflock, @affunlock, @idle.", 0, 10, 562, 550, 30);
      mk("BUTTON", "Close", BS_PUSHBUTTON | WS_TABSTOP, 480, 580, 80, 26, ID_CLOSE);
    }
    fill_all();
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }
  static std::string rule_label(const autoresp::Rule& r) {
    return std::string(r.enabled ? "[on]  " : "[off] ") + autoresp::scope_name(r.scope) + (r.say_back ? " (room)" : "") + ":  " + r.pattern + "   ->   " + r.reply;
  }
  void fill_all() {
    SendMessageA(c_master_, BM_SETCHECK, set_.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextA(c_cool_, std::to_string(set_.cooldown_sec).c_str());
    SetWindowTextA(c_permin_, std::to_string(set_.global_per_minute).c_str());
    SetWindowTextA(c_autoidle_, std::to_string(idle_set_.auto_idle_sec).c_str());
    SetWindowTextA(c_awaytag_, idle_set_.away_tag.c_str());
    SetWindowTextA(c_awaymsg_, idle_set_.away_msg.c_str());
    SendMessageA(c_report_, BM_SETCHECK, idle_set_.report_time_away ? BST_CHECKED : BST_UNCHECKED, 0);
    fill_list(-1);
  }
  void fill_list(int select) {
    SendMessageA(c_list_, LB_RESETCONTENT, 0, 0);
    for (const auto& r : set_.rules) SendMessageA(c_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rule_label(r).c_str()));
    if (select >= 0 && select < static_cast<int>(set_.rules.size())) SendMessageA(c_list_, LB_SETCURSEL, static_cast<WPARAM>(select), 0);
    load_fields();
  }
  int selected() const {
    const int i = static_cast<int>(SendMessageA(c_list_, LB_GETCURSEL, 0, 0));
    return i >= 0 && i < static_cast<int>(set_.rules.size()) ? i : -1;
  }
  void load_fields() {
    const int i = selected();
    const autoresp::Rule r = i >= 0 ? set_.rules[static_cast<std::size_t>(i)] : autoresp::Rule{};
    SendMessageA(c_scope_, CB_SETCURSEL, static_cast<WPARAM>(r.scope), 0);
    SetWindowTextA(c_pattern_, r.pattern.c_str());
    SetWindowTextA(c_reply_, r.reply.c_str());
    SendMessageA(c_sayback_, BM_SETCHECK, r.say_back ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageA(c_ruleon_, BM_SETCHECK, r.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  }
  bool read_fields(autoresp::Rule& r) {
    r.pattern = std::string(furn::text::trim(wtext(c_pattern_)));
    r.reply = std::string(furn::text::trim(wtext(c_reply_)));
    if (r.pattern.empty() || r.reply.empty()) { MessageBoxA(win_, "A rule needs a pattern and a reply.", "Auto-Responder", MB_OK | MB_ICONINFORMATION); return false; }
    if (r.pattern.find('|') != std::string::npos || r.reply.find('|') != std::string::npos) {
      MessageBoxA(win_, "Patterns and replies can't contain the | character.", "Auto-Responder", MB_OK | MB_ICONINFORMATION);
      return false;
    }
    const int sc = static_cast<int>(SendMessageA(c_scope_, CB_GETCURSEL, 0, 0));
    r.scope = static_cast<autoresp::Scope>(sc >= 0 && sc < 4 ? sc : 0);
    r.say_back = SendMessageA(c_sayback_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    r.enabled = SendMessageA(c_ruleon_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    return true;
  }
  void add_rule() {
    autoresp::Rule r;
    if (!read_fields(r)) return;
    set_.rules.push_back(r);
    save();
    fill_list(static_cast<int>(set_.rules.size()) - 1);
  }
  void update_rule() {
    const int i = selected();
    if (i < 0) { MessageBoxA(win_, "Pick a rule in the list first (or use Add as new rule).", "Auto-Responder", MB_OK | MB_ICONINFORMATION); return; }
    autoresp::Rule r;
    if (!read_fields(r)) return;
    set_.rules[static_cast<std::size_t>(i)] = r;
    save();
    fill_list(i);
  }
  void delete_rule() {
    const int i = selected();
    if (i < 0) return;
    set_.rules.erase(set_.rules.begin() + i);
    save();
    fill_list(std::min(i, static_cast<int>(set_.rules.size()) - 1));
  }
  void move_rule(int d) {
    const int i = selected(), j = i + d;
    if (i < 0 || j < 0 || j >= static_cast<int>(set_.rules.size())) return;
    std::swap(set_.rules[static_cast<std::size_t>(i)], set_.rules[static_cast<std::size_t>(j)]);
    save();
    fill_list(j);
  }
  void apply_limits() {
    set_.cooldown_sec = std::max(0, std::atoi(wtext(c_cool_).c_str()));
    set_.global_per_minute = std::max(1, std::atoi(wtext(c_permin_).c_str()));
    save();
    fill_all();
  }

  void apply_away() {
    idle_set_.auto_idle_sec = std::max<std::int64_t>(0, std::atoll(wtext(c_autoidle_).c_str()));
    idle_set_.away_tag = wtext(c_awaytag_);
    idle_set_.away_msg = wtext(c_awaymsg_);
    idle_set_.report_time_away = SendMessageA(c_report_, BM_GETCHECK, 0, 0) == BST_CHECKED;
    save_idle_options();
    save_idle_profile();
    fill_all();
  }

  // ---- Idle Hands (away status), merged in from the old Idle Hands module ------------------------------------
  struct IdleSink final : idlehands::Sink {
    explicit IdleSink(AutoResponder* owner) : o(owner) {}
    AutoResponder* o;
    void speak(const std::string& m) override { o->Module::speak(m); }
    void send_line(const std::string& l) override { o->send_to_server(l); }
    void run_command(const std::string& c) override { o->Module::run_command(c); }
    void set_desctag(const std::string& t) override { o->desctag_set(o->tag_id_, t); }
  };
  void load_idle() {
    // Settings made in the old Idle Hands module (data\idlehands) are carried over once.
    std::error_code ec;
    const fs::path old = dir_.parent_path() / "idlehands";
    if (!fs::exists(dir_ / "idle_options.ini", ec) && fs::exists(old / "options.ini", ec)) {
      fs::create_directories(dir_, ec);
      fs::copy_file(old / "options.ini", dir_ / "idle_options.ini", fs::copy_options::skip_existing, ec);
      if (fs::exists(old / "profiles", ec))
        fs::copy(old / "profiles", dir_ / "profiles", fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
    }
    idle_set_.parse_options(slurp(dir_ / "idle_options.ini"));
    load_idle_profile();
  }
  void save_idle_options() { spit(dir_ / "idle_options.ini", idle_set_.serialize_options()); }
  void save_idle_profile() {
    if (!idle_profile_.empty()) spit(dir_ / "profiles" / (idle_profile_ + ".ini"), idle_set_.serialize_profile());
  }
  void load_idle_profile() {
    const std::string key = idlehands::short_name(player_name());
    if (key.empty() || key == idle_profile_) return;
    idle_profile_ = key;
    idle_set_.away_tag = idlehands::kDefaultAwayTag;
    idle_set_.away_msg = idlehands::kDefaultAwayMsg;
    idle_set_.parse_profile(slurp(dir_ / "profiles" / (key + ".ini")));
    if (win_ && IsWindow(win_) && IsWindowVisible(win_)) fill_all();
  }
  static std::string join_words(const std::vector<std::string>& a, std::size_t from) {
    std::string r;
    for (std::size_t i = from; i < a.size(); ++i) r += (i > from ? " " : "") + a[i];
    return r;
  }
  void idle_status() {
    std::ostringstream o;
    o << "<b>Away status</b>: " << (idle_.away() ? "away" : "present") << (idle_.locked() ? " (locked)" : "") << "\n"
      << "Auto-idle: " << (idle_set_.auto_idle_sec ? std::to_string(idle_set_.auto_idle_sec) + " seconds" : "off")
      << " | Tag: " << idle_set_.away_tag << " | Reply: " << idle_set_.away_msg << "\n"
      << "Commands: @afk [reason], @aff [time], @afflock, @affunlock, @idle auto SECONDS|tag|msg|report|black ...";
    explain(o.str());
  }
  void idle_command(const std::vector<std::string>& a) {
    if (a.size() < 2) return idle_status();
    const std::string& sub = a[1];
    if (sub == "auto") {
      idle_set_.auto_idle_sec = idlehands::to_seconds(std::vector<std::string>(a.begin() + 2, a.end()));
      save_idle_options();
      speak(idle_set_.auto_idle_sec ? "Auto-idle after " + std::to_string(idle_set_.auto_idle_sec) + " seconds of no activity." : "Auto-idle off.");
    } else if (sub == "tag") {
      idle_set_.away_tag = join_words(a, 2);
      save_idle_profile();
      speak("Away tag set.");
    } else if (sub == "msg") {
      idle_set_.away_msg = join_words(a, 2);
      save_idle_profile();
      speak(idle_set_.away_msg.empty() ? "Auto-reply off." : "Auto-reply set.");
    } else if (sub == "report") {
      idle_set_.report_time_away = a.size() > 2 && (a[2] == "on" || a[2] == "true");
      save_idle_options();
      speak(idle_set_.report_time_away ? "Will report time away." : "Won't report time away.");
    } else if (sub == "black" && a.size() >= 3) {
      auto& bl = idle_set_.blacklist;
      if (a[2] == "add" && a.size() > 3) bl.push_back(join_words(a, 3));
      else if (a[2] == "del" && a.size() > 3) {
        const auto k = idlehands::short_name(join_words(a, 3));
        bl.erase(std::remove_if(bl.begin(), bl.end(), [&](const std::string& x) { return idlehands::short_name(x) == k; }), bl.end());
      } else if (a[2] == "invert") idle_set_.blacklist_invert = !idle_set_.blacklist_invert;
      std::string list;
      for (const auto& x : bl) list += (list.empty() ? "" : ", ") + x;
      save_idle_options();
      speak(std::string(idle_set_.blacklist_invert ? "Reply ONLY to: " : "Never reply to: ") + (list.empty() ? "(nobody)" : list));
    } else {
      idle_status();
    }
  }

  void status() {
    std::ostringstream o;
    o << "Auto-Responder is " << (set_.enabled ? "ON" : "off") << " with " << set_.rules.size() << " rule(s); replied "
      << core_.replied() << " time(s) this session.\n"
      << "Right-click the Auto-Responder icon (or @ar window) for its settings window.\n"
      << "Away status: @afk [reason], @aff [time], @afflock, @affunlock, @idle (see @idle).\n"
      << "@ar on|off, @ar list, @ar add <whisper|say|emote|any> <pattern> <reply>, @ar del N, @ar cooldown <sec>";
    explain(o.str());
  }
  void load() {
    const auto o = slurp(dir_ / "options.ini");
    std::istringstream is(o);
    for (std::string l; std::getline(is, l);) {
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const auto k = l.substr(0, eq), v = l.substr(eq + 1);
      if (k == "enabled") set_.enabled = v == "1";
      else if (k == "cooldown") set_.cooldown_sec = std::atoll(v.c_str());
      else if (k == "per_minute") set_.global_per_minute = std::atoi(v.c_str());
    }
    autoresp::parse_rules(set_, slurp(dir_ / "rules.txt"));
  }
  void save() {
    spit(dir_ / "options.ini", "enabled=" + std::string(set_.enabled ? "1" : "0") + "\ncooldown=" + std::to_string(set_.cooldown_sec) +
                                   "\nper_minute=" + std::to_string(set_.global_per_minute) + "\n");
    spit(dir_ / "rules.txt", autoresp::serialize_rules(set_));
  }
  void log(const std::string& s) { spit(dir_ / "log.txt", s + "\n", true); }

  fs::path dir_;
  autoresp::Settings set_;
  autoresp::Core core_;
  idlehands::Settings idle_set_;
  IdleSink idle_sink_{this};
  idlehands::IdleCore idle_;
  int tag_id_ = -1;
  std::string idle_profile_;
  HWND win_ = nullptr, c_master_ = nullptr, c_list_ = nullptr, c_scope_ = nullptr, c_pattern_ = nullptr, c_reply_ = nullptr, c_sayback_ = nullptr,
       c_ruleon_ = nullptr, c_cool_ = nullptr, c_permin_ = nullptr, c_autoidle_ = nullptr, c_awaytag_ = nullptr, c_awaymsg_ = nullptr, c_report_ = nullptr;
};

namespace {
LRESULT CALLBACK ar_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return g_ar ? g_ar->window_proc(h, m, w, l) : DefWindowProcA(h, m, w, l); }
}  // namespace

FURN_DEFINE_MODULE(AutoResponder, "Auto-Responder", "1.1", "Furnarchy 4 (with Furnarchy 2 Idle Hands)", "Replies to whispers and chat that match your rules; away status with an auto-reply and a description tag")
