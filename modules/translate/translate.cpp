// Translator: shows a translation under chat in other languages, and sends what you type translated.
// Uses DeepL or Google Cloud Translation with your own API key (kept encrypted for your Windows account).
// Commands: translate | tr [on|off|to LANG|show LANG TEXT|say LANG TEXT|wh LANG NAME TEXT|status|help]
#include <windows.h>
#include <commctrl.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "../chatlog/chatlog_logic.hpp"
#include "../common/net.hpp"
#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "furn/wire.hpp"
#include "translate_logic.hpp"

namespace fs = std::filesystem;
using namespace translate;

namespace {
enum { ID_SERVICE = 200, ID_KEY, ID_FREE, ID_TARGET, ID_INCOMING, ID_WHISPERS, ID_SKIP, ID_SAVE, ID_TEST, ID_STATUS };
const char kClass[] = "FurnarchyTranslatorWindow";
const char kMask[] = "********";
LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);

enum class Kind { Incoming, Show, Say, Whisper, Test };
struct Job {
  Kind kind = Kind::Show;
  std::string text;    // UTF-8
  std::string target;  // language code
  std::string who;     // speaker (incoming) or whisper target (wire name)
  bool whisper = false;
  Service svc = Service::DeepL;
  std::string key;
  bool free = true;
};
struct Done {
  Job job;
  Result res;
};
}  // namespace

class Translator;
static Translator* g_mod = nullptr;

class Translator final : public furn::Module {
 public:
  explicit Translator(const FurnHost& h) : Module(h) { g_mod = this; }
  ~Translator() override {
    {
      std::lock_guard<std::mutex> l(mu_);
      stop_ = true;
    }
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    g_mod = nullptr;
  }

  void on_start() override {
    register_command("translate");
    register_command("tr");
    dir_ = fs::path(data_dir()) / "translate";
    std::error_code ec;
    fs::create_directories(dir_, ec);
    load();
    worker_ = std::thread([this] { run(); });
  }
  void on_stop() override { if (win_ && IsWindow(win_)) DestroyWindow(win_); }
  void on_enable(bool e) override {
    enabled_ = e;
    // Whispers used to be translated by default. Anyone who still has that saved is told once per start what is happening.
    if (e && incoming_ && whispers_ && !key_.empty() && !whisper_notice_) {
      whisper_notice_ = true;
      speak("Translator: whispers sent to you are also being sent to " + std::string(svc_ == Service::DeepL ? "DeepL" : "Google") +
            " for translation. To stop, open <b>@tr</b> and untick <b>Include whispers</b>.");
    }
  }
  void on_configure() override { open_window(); }

  void on_tick(unsigned) override {
    std::deque<Done> done;
    {
      std::lock_guard<std::mutex> l(mu_);
      done.swap(done_);
    }
    for (auto& d : done) finish(d);
    if (!status_text_.empty() && win_ && IsWindow(win_)) { SetDlgItemTextA(win_, ID_STATUS, status_text_.c_str()); status_text_.clear(); }
  }

  void on_inbound(const FurnLine& line) override {
    if (!enabled_ || !incoming_ || line.origin != FURN_ORIGIN_WIRE || !line.text || line.revision != FURN_REV_DRAFT) return;
    if (key_.empty() || line.text[0] != '(') return;
    const auto e = chatlog::classify(line.text, player_name());
    if (!e || (e->kind != chatlog::Kind::Say && e->kind != chatlog::Kind::Whisper && e->kind != chatlog::Kind::Emote)) return;
    if (e->kind == chatlog::Kind::Whisper && !whispers_) return;
    if (e->who.rfind("You", 0) == 0 && (e->who == "You" || e->who.rfind("You ->", 0) == 0)) return;
    if (!player_name().empty() && furn::text::iequals(e->who, player_name())) return;
    if (!worth_translating(e->text)) return;
    Job j;
    j.kind = Kind::Incoming;
    j.text = e->text;
    j.who = e->who;
    j.whisper = e->kind == chatlog::Kind::Whisper;
    j.target = target_;
    submit(std::move(j));
  }

  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty() || (a[0] != "translate" && a[0] != "tr")) return false;
    const std::string sub = a.size() > 1 ? std::string(a[1]) : "";
    const auto rest = [&](std::size_t from) {
      std::string s;
      for (std::size_t i = from; i < a.size(); ++i) s += (s.empty() ? "" : " ") + std::string(a[i]);
      return s;
    };
    if (sub.empty()) { open_window(); return true; }
    if (sub == "help") { help(); return true; }
    if (sub == "on" || sub == "off") {
      if (sub == "on" && key_.empty()) { speak("Translator: add your API key first (type <b>@tr</b> to open the window).", true); return true; }
      incoming_ = sub == "on";
      save();
      speak(std::string("Translator: incoming chat translation <b>") + (incoming_ ? "on" : "off") + "</b>, into " + lang_label(target_) + ".");
      return true;
    }
    if (sub == "status") {
      explain(std::string("Translator: ") + (incoming_ ? "translating incoming chat" : "incoming translation off") + " into " + lang_label(target_) + ", service " +
              (svc_ == Service::DeepL ? (free_ ? "DeepL (free)" : "DeepL (pro)") : "Google") + ", key " + (key_.empty() ? "<b>not set</b>" : "saved") + ".");
      return true;
    }
    if (sub == "to" && a.size() > 2) {
      const std::string c = normalize_lang(a[2]);
      if (c.empty()) { speak("Translator: unknown language. Try en, de, fr, es, ja ... (see <b>@tr help</b>).", true); return true; }
      target_ = c;
      save();
      speak("Translator: translating into " + lang_label(target_) + ".");
      return true;
    }
    if (key_.empty()) { speak("Translator: add your API key first (type <b>@tr</b> to open the window).", true); return true; }
    Job j;
    if (sub == "show" && a.size() > 3) {
      j.kind = Kind::Show;
      j.target = normalize_lang(a[2]);
      j.text = rest(3);
    } else if (sub == "say" && a.size() > 3) {
      j.kind = Kind::Say;
      j.target = normalize_lang(a[2]);
      j.text = rest(3);
    } else if ((sub == "wh" || sub == "whisper") && a.size() > 4) {
      j.kind = Kind::Whisper;
      j.target = normalize_lang(a[2]);
      j.who = std::string(a[3]);
      j.text = rest(4);
    } else {
      help();
      return true;
    }
    if (j.target.empty()) { speak("Translator: unknown language code.", true); return true; }
    // Typed text arrives as Latin-1 from the chat box; make it UTF-8 for the service.
    j.text = chatlog::to_utf8(j.text);
    submit(std::move(j));
    return true;
  }

  // window callbacks
  void on_command_id(int id) {
    if (id == ID_SAVE || id == ID_TEST) {
      read_window();
      save();
      if (id == ID_TEST) {
        if (key_.empty()) { SetDlgItemTextA(win_, ID_STATUS, "Enter your API key first."); return; }
        Job j;
        j.kind = Kind::Test;
        j.text = "Hello, how are you today?";
        j.target = target_ == "en" ? "de" : target_;
        SetDlgItemTextA(win_, ID_STATUS, "Testing...");
        submit(std::move(j));
      } else {
        SetDlgItemTextA(win_, ID_STATUS, "Saved.");
      }
    }
  }
  void window_closed() { win_ = nullptr; }

 private:
  static HINSTANCE instance() {
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&wnd_proc), &inst);
    return inst;
  }

  void help() {
    explain("<b>Translator</b> translates chat with DeepL or Google using your own API key. Type @tr to open the settings window.");
    explain("tr on|off - translate chat from other players into your language (shown under their line, only when it is another language)");
    explain("tr to LANG - the language to translate into (en, de, fr, es, it, pt, nl, pl, ru, ja, zh, ko, sv, da, fi, nb, tr, uk, cs, el, hu, id)");
    explain("tr show LANG TEXT - show a translation of TEXT only to you");
    explain("tr say LANG TEXT - translate TEXT and say it out loud (characters Furcadia cannot show become ?)");
    explain("tr wh LANG NAME TEXT - translate and whisper it (use | for spaces in NAME)");
  }

  void submit(Job j) {
    j.svc = svc_;
    j.key = key_;
    j.free = free_;
    std::lock_guard<std::mutex> l(mu_);
    if (jobs_.size() >= 8) {  // never let a flood of chat build a backlog: drop the oldest automatic one
      for (auto it = jobs_.begin(); it != jobs_.end(); ++it)
        if (it->kind == Kind::Incoming) { jobs_.erase(it); break; }
    }
    jobs_.push_back(std::move(j));
    cv_.notify_one();
  }

  void run() {
    for (;;) {
      Job j;
      {
        std::unique_lock<std::mutex> l(mu_);
        cv_.wait(l, [&] { return stop_ || !jobs_.empty(); });
        if (stop_) return;
        j = std::move(jobs_.front());
        jobs_.pop_front();
      }
      Result r;
      const std::string ck = std::string(j.svc == Service::DeepL ? "d|" : "g|") + j.target + "|" + j.text;
      {
        std::lock_guard<std::mutex> l(mu_);
        const auto it = cache_.find(ck);
        if (it != cache_.end()) r = it->second;
      }
      if (!r.ok) {
        const Request q = build_request(j.svc, j.key, j.free, j.text, j.target);
        const auto h = furnnet::http_request("POST", q.host, q.path, q.headers, q.body);
        r = parse_response(j.svc, h.status, h.body);
        if (r.ok) {
          std::lock_guard<std::mutex> l(mu_);
          if (cache_.size() > 300) cache_.clear();
          cache_[ck] = r;
        }
      }
      std::lock_guard<std::mutex> l(mu_);
      done_.push_back({std::move(j), std::move(r)});
    }
  }

  // Runs on the module's timer thread.
  void finish(Done& d) {
    const Job& j = d.job;
    const Result& r = d.res;
    if (!r.ok) {
      if (j.kind == Kind::Test) status_text_ = "Failed: " + r.error;
      const auto now = GetTickCount();
      if (j.kind != Kind::Incoming || now - last_error_ > 30000) {
        last_error_ = now;
        speak("Translator: " + furn::text::escape_markup(r.error) + ".", true);
      }
      return;
    }
    switch (j.kind) {
      case Kind::Test:
        status_text_ = "Works: \"" + j.text + "\" -> \"" + r.text + "\"";
        break;
      case Kind::Incoming: {
        if (skip_same_ && (r.detected == j.target || r.text == j.text)) return;
        speak("<i>[" + (r.detected.empty() ? std::string("tr") : r.detected + " > " + j.target) + "] " + to_chat_markup(j.who) + ": " + to_chat_markup(r.text) + "</i>");
        break;
      }
      case Kind::Show:
        speak("<i>[" + j.target + "] " + to_chat_markup(r.text) + "</i>");
        break;
      case Kind::Say:
        send_to_server("\"" + to_latin1(r.text));
        break;
      case Kind::Whisper:
        send_to_server(furn::wire::encode_whisper(j.who, to_latin1(r.text)));
        break;
    }
  }

  void open_window() {
    if (win_ && IsWindow(win_)) { ShowWindow(win_, SW_SHOW); SetForegroundWindow(win_); fill_window(); return; }
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    HINSTANCE inst = instance();
    WNDCLASSA wc{};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClass;
    RegisterClassA(&wc);
    RECT want{0, 0, 470, 262};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&want, style, FALSE);
    win_ = CreateWindowExA(WS_EX_TOOLWINDOW, kClass, "Translator", style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left, want.bottom - want.top,
                           static_cast<HWND>(client_window()), nullptr, inst, nullptr);
    if (win_) furn::ui::skin(win_, data_dir());
    if (!win_) { speak("Could not open the Translator window.", true); return; }
    inst_ = inst;
    label("Service", 12, 16, 60);
    HWND sv = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 80, 12, 140, 120, ID_SERVICE);
    SendMessageA(sv, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("DeepL"));
    SendMessageA(sv, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Google Translate"));
    mk("BUTTON", "DeepL Free key (ends in :fx)", BS_AUTOCHECKBOX | WS_TABSTOP, 232, 14, 230, 20, ID_FREE);
    label("API key", 12, 48, 60);
    mk("EDIT", "", ES_AUTOHSCROLL | ES_PASSWORD | WS_TABSTOP, 80, 44, 376, 22, ID_KEY, WS_EX_CLIENTEDGE);
    label("Translate into", 12, 80, 80);
    HWND tg = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 100, 76, 160, 240, ID_TARGET);
    for (const auto& l : kLangs) {
      const std::string s = std::string(l.name) + " (" + l.code + ")";
      SendMessageA(tg, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
    }
    mk("BUTTON", "Translate chat from other players", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 110, 300, 20, ID_INCOMING);
    mk("BUTTON", "Include whispers", BS_AUTOCHECKBOX | WS_TABSTOP, 32, 134, 200, 20, ID_WHISPERS);
    mk("BUTTON", "Hide translations that match my language", BS_AUTOCHECKBOX | WS_TABSTOP, 32, 158, 300, 20, ID_SKIP);
    mk("BUTTON", "Save", BS_PUSHBUTTON | WS_TABSTOP, 12, 190, 90, 26, ID_SAVE);
    mk("BUTTON", "Save and test", BS_PUSHBUTTON | WS_TABSTOP, 110, 190, 110, 26, ID_TEST);
    mk("STATIC", "", SS_LEFT, 12, 224, 446, 32, ID_STATUS);
    fill_window();
    ShowWindow(win_, SW_SHOW);
    SetForegroundWindow(win_);
  }
  HWND mk(const char* cls, const char* text, DWORD style, int x, int y, int w, int h, int id, DWORD ex = 0) {
    HWND c = CreateWindowExA(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, win_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst_, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  }
  HWND label(const char* t, int x, int y, int w) { return mk("STATIC", t, SS_LEFT, x, y + 2, w, 16, 0); }
  void check(int id, bool on) const { SendDlgItemMessageA(win_, id, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); }
  bool checked(int id) const { return SendDlgItemMessageA(win_, id, BM_GETCHECK, 0, 0) == BST_CHECKED; }
  void fill_window() {
    SendDlgItemMessageA(win_, ID_SERVICE, CB_SETCURSEL, svc_ == Service::DeepL ? 0 : 1, 0);
    check(ID_FREE, free_);
    SetDlgItemTextA(win_, ID_KEY, key_.empty() ? "" : kMask);
    int idx = 0;
    for (std::size_t i = 0; i < std::size(kLangs); ++i) if (target_ == kLangs[i].code) idx = static_cast<int>(i);
    SendDlgItemMessageA(win_, ID_TARGET, CB_SETCURSEL, static_cast<WPARAM>(idx), 0);
    check(ID_INCOMING, incoming_);
    check(ID_WHISPERS, whispers_);
    check(ID_SKIP, skip_same_);
  }
  void read_window() {
    svc_ = SendDlgItemMessageA(win_, ID_SERVICE, CB_GETCURSEL, 0, 0) == 1 ? Service::Google : Service::DeepL;
    free_ = checked(ID_FREE);
    char b[512] = {};
    GetDlgItemTextA(win_, ID_KEY, b, sizeof b);
    std::string k = b;
    while (!k.empty() && (k.back() == ' ' || k.back() == '\r')) k.pop_back();
    k.erase(0, k.find_first_not_of(' ') == std::string::npos ? k.size() : k.find_first_not_of(' '));
    if (k != kMask) key_ = k;  // the mask means "unchanged"
    if (svc_ == Service::DeepL && key_.size() > 3 && key_.compare(key_.size() - 3, 3, ":fx") == 0) free_ = true;
    const LRESULT i = SendDlgItemMessageA(win_, ID_TARGET, CB_GETCURSEL, 0, 0);
    if (i >= 0 && static_cast<std::size_t>(i) < std::size(kLangs)) target_ = kLangs[i].code;
    incoming_ = checked(ID_INCOMING);
    const bool want_whispers = checked(ID_WHISPERS);
    if (want_whispers && !whispers_ &&
        MessageBoxA(win_, "Whispers are private messages. If you include them, the text of every whisper you receive is sent to the translation service (DeepL or Google), "
                          "which may keep it.\n\nSend whispers for translation?", "Translator - private messages", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
      whispers_ = false;
    else
      whispers_ = want_whispers;
    skip_same_ = checked(ID_SKIP);
    fill_window();
  }

  void load() {
    bool resave = false;  // the key was stored by an older build: write it again in the current format
    std::ifstream s(dir_ / "settings.ini");
    for (std::string l; std::getline(s, l);) {
      while (!l.empty() && l.back() == '\r') l.pop_back();
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const auto k = l.substr(0, eq), v = l.substr(eq + 1);
      if (k == "service") svc_ = v == "google" ? Service::Google : Service::DeepL;
      else if (k == "free") free_ = v != "0";
      else if (k == "key") { bool old = false; key_ = furnnet::unprotect_hex(v, &old); resave = resave || (old && !key_.empty()); }
      else if (k == "target") { const auto c = normalize_lang(v); if (!c.empty()) target_ = c; }
      else if (k == "incoming") incoming_ = v == "1";
      else if (k == "whispers") whispers_ = v != "0";
      else if (k == "skipsame") skip_same_ = v != "0";
    }
    s.close();
    if (resave) save();
  }
  void save() {
    std::ofstream f(dir_ / "settings.ini", std::ios::trunc);
    f << "service=" << (svc_ == Service::DeepL ? "deepl" : "google") << "\nfree=" << free_ << "\nkey=" << furnnet::protect_hex(key_, L"Furnarchy Translator")
      << "\ntarget=" << target_ << "\nincoming=" << incoming_ << "\nwhispers=" << whispers_ << "\nskipsame=" << skip_same_ << "\n";
  }

  bool whisper_notice_ = false;
  fs::path dir_;
  HINSTANCE inst_ = nullptr;
  HWND win_ = nullptr;
  bool enabled_ = false, incoming_ = false, whispers_ = false, skip_same_ = true, free_ = true;
  Service svc_ = Service::DeepL;
  std::string key_, target_ = "en", status_text_;
  DWORD last_error_ = 0;
  std::thread worker_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<Job> jobs_;
  std::deque<Done> done_;
  std::map<std::string, Result> cache_;
  bool stop_ = false;
};

namespace {
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_mod) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: if (HIWORD(w) == BN_CLICKED) g_mod->on_command_id(LOWORD(w)); return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_mod->window_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
}  // namespace

FURN_DEFINE_MODULE(Translator, "Translator", "1.0.0", "Furnarchy 4", "Translates chat with DeepL or Google using your own API key")
