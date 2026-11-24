#include "runtime.hpp"
#include "furn/module_verify.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <set>
#include <mmsystem.h>
#include <sstream>

#include <shellapi.h>
#include <aclapi.h>
#include <sddl.h>

#include "furn/character.hpp"
#include "furn/ini.hpp"
#include "furn/text.hpp"
#include "furn/wire.hpp"
#include "http_log.hpp"
#include "iat.hpp"
#include "player_menu.hpp"
#include "skin_window.hpp"
#include "socket_hooks.hpp"
#include "win_util.hpp"

namespace furn::win {

namespace {
constexpr UINT kTimerMs = 160;
const char* kVersion = "4.0.0";

volatile DWORD g_last_input = 0;

// The client's own message loop can turn Ctrl+V (and friends) into one of its accelerator commands before the text box in a
// module window ever sees the key, so pasting only worked from the right-click menu. For an edit box that belongs to one of our
// windows (not the client's own window) the shortcut is done here, before the loop sees it.
bool edit_shortcut(MSG* m) {
  if (m->message != WM_KEYDOWN || !m->hwnd || !(GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)) return false;
  UINT cmd = 0;
  switch (m->wParam) {
    case 'V': cmd = WM_PASTE; break;
    case 'C': cmd = WM_COPY; break;
    case 'X': cmd = WM_CUT; break;
    case 'Z': cmd = EM_UNDO; break;
    case 'A': cmd = EM_SETSEL; break;
    default: return false;
  }
  char cls[32] = {};
  GetClassNameA(m->hwnd, cls, sizeof cls);
  if (lstrcmpiA(cls, "Edit") != 0 && _strnicmp(cls, "RichEdit", 8) != 0) return false;
  const HWND root = GetAncestor(m->hwnd, GA_ROOT);
  if (!root || root == GetAncestor(socket_hooks().client_window(), GA_ROOT)) return false;  // the client's own boxes already work
  if (cmd == EM_SETSEL) SendMessageA(m->hwnd, EM_SETSEL, 0, -1);
  else SendMessageA(m->hwnd, cmd, 0, 0);
  return true;
}

// Observes (never consumes) key presses and mouse clicks on the UI thread.
LRESULT CALLBACK input_hook_proc(int code, WPARAM wp, LPARAM lp) {
  if (code >= 0 && wp == PM_REMOVE) {
    auto* km = reinterpret_cast<MSG*>(lp);
    if (edit_shortcut(km)) {
      km->message = WM_NULL;
      return CallNextHookEx(nullptr, code, wp, lp);
    }
    if ((km->message == WM_KEYDOWN || km->message == WM_KEYUP || km->message == WM_CHAR) &&
        Runtime::instance().key_capturing() && Runtime::instance().on_key_message(km->message, km->wParam)) {
      km->message = WM_NULL;
      return CallNextHookEx(nullptr, code, wp, lp);
    }
    switch (reinterpret_cast<const MSG*>(lp)->message) {
      case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_CHAR:
      case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
        g_last_input = GetTickCount();
        break;
      case WM_MOUSEWHEEL: {
        g_last_input = GetTickCount();
        auto* msg = reinterpret_cast<MSG*>(lp);
        const POINT pt{static_cast<short>(LOWORD(msg->lParam)), static_cast<short>(HIWORD(msg->lParam))};
        if (Runtime::instance().skin_wheel(static_cast<short>(HIWORD(msg->wParam)), pt)) msg->message = WM_NULL;
        break;
      }
      default: break;
    }
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

void CALLBACK timer_proc(HWND, UINT, UINT_PTR, DWORD) { Runtime::instance().on_timer(); }
void CALLBACK fast_proc(HWND, UINT, UINT_PTR, DWORD) { Runtime::instance().on_fast_timer(); }

bool fill_avatar(const Avatar& a, FurnAvatar* o) {
  if (!o) return false;
  o->uid = a.uid;
  o->x = a.x;
  o->y = a.y;
  o->frame = a.frame;
  std::snprintf(o->name, sizeof o->name, "%s", a.name.c_str());
  return true;
}

// ---- C host table (context-free, so it talks to the singleton) ------------------------------
FurnHost make_host() {
  FurnHost h{};
  h.struct_size = sizeof h;
  h.api_version = FURN_MODULE_API_VERSION;
  h.speak = [](const char* t, int err) { Runtime::instance().speak(t ? t : "", err != 0); };
  h.run_command = [](const char* c, int noecho) { Runtime::instance().run_command(c ? c : "", noecho != 0); };
  h.send_to_server = [](const char* l) { if (l) Runtime::instance().send_to_server(l); };
  h.send_to_client = [](const char* l) { if (l) Runtime::instance().send_to_client(l); };
  h.revise_line = [](const char* t) {
    if (auto* l = Runtime::instance().current_line(); l && t) {
      l->text = t;
      static int logged = 0;
      if (logged < 8) { ++logged; log(std::string("line revised by a module: ") + t); }
    }
  };
  h.hide_line = [](std::uint32_t f) { if (auto* l = Runtime::instance().current_line()) l->hidden |= static_cast<Hide>(f); };
  h.hidden_flags = []() -> std::uint32_t {
    auto* l = Runtime::instance().current_line();
    return l ? static_cast<std::uint32_t>(l->hidden) : 0u;
  };
  h.connection_level = []() { return socket_hooks().connected() ? static_cast<int>(FURN_CONN_CONNECTED) : 0; };
  h.data_dir = []() -> const char* {
    static std::string s;
    s = narrow((Runtime::instance().root() / L"data").native());
    return s.c_str();
  };
  h.client_crc = []() -> std::uint32_t { return Runtime::instance().profile().crc32; };
  h.client_hooks_ok = []() { return Runtime::instance().hooks_ok() ? 1 : 0; };
  h.register_command = [](const char*) {};  // routing is by on_command() returning nonzero
  h.desctag_register = []() { return Runtime::instance().desctag_register(); };
  h.desc_set_base = [](const char* t) { Runtime::instance().desc_set_base(t ? t : ""); };
  h.desc_long_set = [](const char* t) { Runtime::instance().desc_long_set(t ? t : ""); };
  h.desctag_set = [](int id, const char* t) { Runtime::instance().desctag_set(id, t ? t : ""); };
  h.desctag_unregister = [](int id) { Runtime::instance().desctag_unregister(id); };
  h.player_name = []() -> const char* { return Runtime::instance().player_name().c_str(); };
  h.idle_ms = []() -> std::uint32_t { return Runtime::instance().idle_ms(); };
  h.play_sound = [](const char* s) { return Runtime::instance().play_sound(s ? s : ""); };
  h.fast_tick = [](int on) { Runtime::instance().fast_tick(on); };
  h.key_capture = [](int on) { Runtime::instance().key_capture(on); };
  h.world_camera = [](int* x, int* y) -> int {
    const auto c = Runtime::instance().world().camera();
    if (!c) return 0;
    if (x) *x = c->first;
    if (y) *y = c->second;
    return 1;
  };
  h.world_self = [](FurnAvatar* o) -> int {
    const auto& rt = Runtime::instance();
    const Avatar* a = rt.player_name().empty() ? nullptr : rt.world().find_name(rt.player_name(), false);
    return a && fill_avatar(*a, o);
  };
  h.world_find = [](const char* n, int prefix, FurnAvatar* o) -> int {
    const Avatar* a = n ? Runtime::instance().world().find_name(n, prefix != 0) : nullptr;
    return a && fill_avatar(*a, o);
  };
  h.world_list = [](int i, FurnAvatar* o) -> int {
    const auto all = Runtime::instance().world().avatars();
    return i >= 0 && static_cast<std::size_t>(i) < all.size() && fill_avatar(all[static_cast<std::size_t>(i)], o);
  };
  h.world_create_line = [](std::uint32_t uid) -> const char* {
    static std::string s;
    s = Runtime::instance().world().create_line(uid);
    return s.empty() ? nullptr : s.c_str();
  };
  h.self_description = []() -> const char* { return Runtime::instance().self_description().c_str(); };
  h.self_colors = []() -> const char* { return Runtime::instance().self_colors().c_str(); };
  h.desctag_strip = [](int id, const char* p, const char* sfx) { Runtime::instance().desctag_strip(id, p ? p : "", sfx ? sfx : ""); };
  h.insert_input = [](const char* t) { return Runtime::instance().insert_input(t ? t : ""); };
  h.menu_add = [](const char* l) { return PlayerMenuExt::instance().add(l ? l : ""); };
  h.menu_remove = [](int id) { PlayerMenuExt::instance().remove(id); };
  h.menu_check = [](int id, int on) { PlayerMenuExt::instance().check(id, on != 0); };
  h.script_state = []() -> const char* {
    static std::string r;
    auto* e = Runtime::instance().scripts();
    r = e ? e->state() : "";
    return r.c_str();
  };
  h.script_run = [](const char* n, const char* a) -> int {
    auto* e = Runtime::instance().scripts();
    return e && n ? e->script_run(n, a ? a : "") : 0;
  };
  h.script_kill = [](const char* n) -> int {
    auto* e = Runtime::instance().scripts();
    return e && n ? e->script_kill(n) : 0;
  };
  h.script_autorun = [](const char* n, int on) {
    if (auto* e = Runtime::instance().scripts(); e && n) e->script_autorun(n, on != 0);
  };
  h.script_dir = []() -> const char* {
    static std::string r;
    auto* e = Runtime::instance().scripts();
    r = e ? e->scripts_path() : "";
    return r.c_str();
  };
  h.client_window = []() -> void* {
    const HWND w = socket_hooks().client_window();
    return w && IsWindow(w) ? static_cast<void*>(GetAncestor(w, GA_ROOT)) : nullptr;
  };
  return h;
}
}  // namespace

// ---- adapter: a loaded native module as a ModuleInstance ------------------------------------
class NativeModule final : public ModuleInstance {
 public:
  NativeModule(HMODULE lib, const FurnModuleVTable* vt, void* inst, std::string name, const std::filesystem::path& root)
      : lib_(lib), vt_(vt), inst_(inst), name_(std::move(name)) {
    event(FURN_EVENT_START, 0, narrow(root.native()).c_str());
  }
  ~NativeModule() override {
    event(FURN_EVENT_STOP, 0, nullptr);
    if (vt_->destroy) vt_->destroy(inst_);
    FreeLibrary(lib_);
  }
  void on_enable(bool on) override { event(on ? FURN_EVENT_ENABLE : FURN_EVENT_DISABLE, 0, nullptr); }
  void on_inbound(Line& l) override {
    if (!vt_->on_inbound) return;
    FurnLine fl{sizeof fl, l.text.c_str(), static_cast<std::uint32_t>(l.origin),
                static_cast<std::uint32_t>(l.revision), l.number};
    vt_->on_inbound(inst_, &fl);
  }
  void on_outbound(Line& l) override {
    if (!vt_->on_outbound) return;
    FurnLine fl{sizeof fl, l.text.c_str(), static_cast<std::uint32_t>(l.origin),
                static_cast<std::uint32_t>(l.revision), l.number};
    vt_->on_outbound(inst_, &fl);
  }
  bool on_command(const std::vector<std::string>& args) override {
    if (!vt_->on_command) return false;
    std::vector<const char*> argv;
    for (const auto& a : args) argv.push_back(a.c_str());
    return vt_->on_command(inst_, static_cast<int>(argv.size()), argv.data()) != 0;
  }
  void on_tick(std::uint32_t ms) override { event(FURN_EVENT_TICK, ms, nullptr); }
  bool on_chatbox(const char* text) override { return event(FURN_EVENT_CHATBOX, 0, text) != 0; }
  void on_player_menu(const char* name) override { event(FURN_EVENT_PLAYER_MENU, 0, name); }
  void on_menu_command(int id, const char* player) override { event(FURN_EVENT_MENU_COMMAND, static_cast<std::uintptr_t>(id), player); }
  void on_configure() override { event(FURN_EVENT_CONFIGURE, 0, nullptr); }
  void on_player_info() override { event(FURN_EVENT_PLAYER_INFO, 0, nullptr); }
  void on_connection(bool c) override { event(c ? FURN_EVENT_CONNECTED : FURN_EVENT_DISCONNECTED, 0, nullptr); }
  void on_logged_in() override { event(FURN_EVENT_LOGGED_IN, 0, nullptr); }
  void on_fast_tick(std::uint32_t ms) override { event(FURN_EVENT_FAST_TICK, ms, nullptr); }
  bool on_key(unsigned vk, bool shift) override {
    return event(FURN_EVENT_KEY, vk | (shift ? 0x10000u : 0u), nullptr) != 0;
  }

 private:
  intptr_t event(FurnEventType t, std::uintptr_t v, const char* text) {
    if (!vt_->on_event) return 0;
    FurnEvent e{sizeof e, t, v, text};
    return vt_->on_event(inst_, &e);
  }
  HMODULE lib_;
  const FurnModuleVTable* vt_;
  void* inst_;
  std::string name_;
};

Runtime& Runtime::instance() {
  // Deliberately leaked: the client may exit from any thread, and tearing the runtime down in
  // DLL_PROCESS_DETACH (loader lock held) can deadlock and leave Furcadia.exe running.
  static Runtime* r = new Runtime;
  return *r;
}

Runtime::~Runtime() {
  map_hide_.restore_all();
  if (scripts_) scripts_->stop();
}

int Runtime::desctag_register() { return desctags_.add(); }
void Runtime::desctag_strip(int id, const std::string& prefix, const std::string& suffix) { desctags_.set_strip(id, prefix, suffix); }
void Runtime::desctag_set(int id, const std::string& text) {
  if (const auto line = desctags_.set(id, text)) send_to_server(*line);
}
void Runtime::desc_set_base(const std::string& text) {
  if (const auto line = desctags_.apply_base(text)) { self_desc_ = desctags_.base(); send_to_server(*line); }
  else send_to_server("desc " + text);   // the description is not known yet: no tags to add
}
void Runtime::desc_long_set(const std::string& text) {
  desctags_.set_long(text);
  if (const auto line = desctags_.apply_long_now()) { self_desc_ = desctags_.base(); send_to_server(*line); }
}
void Runtime::desctag_unregister(int id) {
  if (const auto line = desctags_.remove(id)) send_to_server(*line);
}
std::uint32_t Runtime::idle_ms() const { return GetTickCount() - g_last_input; }

bool Runtime::toggle_module(const std::string& folder) {
  std::string e;
  bool ok;
  if (modules_->is_enabled(folder)) {
    ok = modules_->disable(folder);
  } else {
    ok = modules_->enable(folder, &e);
    if (!ok) speak("Could not enable " + text::escape_markup(folder) + ": " + text::escape_markup(e), true);
  }
  save_enabled();
  return ok;
}

int Runtime::play_sound(const std::string& s) {
  struct Beep { const char* name; UINT type; };
  static const Beep kBeeps[] = {{"asterisk", MB_ICONASTERISK}, {"beep", MB_OK}, {"exclamation", MB_ICONEXCLAMATION},
                                {"hand", MB_ICONHAND}, {"question", MB_ICONQUESTION}};
  if (text::iequals(s, "none") || s.empty()) return 0;
  for (const auto& b : kBeeps)
    if (text::iequals(s, b.name)) return MessageBeep(b.type) ? 0 : -1;
  const std::wstring w = widen(s);
  return PlaySoundW(w.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT) ? 0 : -1;
}

void Runtime::fast_tick(int on) {
  fast_tick_ = std::max(0, fast_tick_ + (on ? 1 : -1));
  if (fast_tick_ > 0 && !fast_timer_) {
    last_fast_ = GetTickCount();
    fast_timer_ = SetTimer(nullptr, 0, 30, fast_proc);
  } else if (fast_tick_ == 0 && fast_timer_) {
    KillTimer(nullptr, fast_timer_);
    fast_timer_ = 0;
  }
}
void Runtime::on_fast_timer() {
  if (!started_ || !modules_) return;
  const DWORD now = GetTickCount();
  const std::uint32_t dt = now - last_fast_;
  last_fast_ = now;
  modules_->fast_tick(dt);
}

void Runtime::key_capture(int on) { key_capture_ = std::max(0, key_capture_ + (on ? 1 : -1)); }

bool Runtime::on_key_message(UINT msg, WPARAM wp) {
  // Only keys a module actually used are kept from the client, so typing still works while capturing.
  if (msg == WM_KEYDOWN) {
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool used = (modules_ && modules_->dispatch_key(static_cast<unsigned>(wp), shift)) || (scripts_ && scripts_->key(static_cast<unsigned>(wp), shift));
    swallow_vk_ = used ? static_cast<unsigned>(wp) : 0;
    return used;
  }
  if (msg == WM_KEYUP) return swallow_vk_ != 0 && swallow_vk_ == static_cast<unsigned>(wp);
  return swallow_vk_ != 0;  // WM_CHAR produced by a key we took
}

bool Runtime::skin_wheel(int delta, POINT pt) { return skin_ && skin_->wheel(delta, pt); }

void Runtime::configure_module(const std::string& folder) {
  if (!modules_->configure(folder)) speak("Enable " + text::escape_markup(folder) + " first.", true);
}

namespace {
// Writes what crashed (code, address, owning module) to the log before the process dies.
LONG WINAPI crash_logger(EXCEPTION_POINTERS* ep) {
  const DWORD code = ep->ExceptionRecord->ExceptionCode;
  if (code == 0xC0000005 || code == 0xC0000094 || code == 0xC00000FD || code == 0xC000001D || code == 0xC0000409) {
    char buf[320];
    HMODULE mod = nullptr;
    char name[MAX_PATH] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCSTR>(ep->ExceptionRecord->ExceptionAddress), &mod);
    if (mod) GetModuleFileNameA(mod, name, MAX_PATH);
    const auto addr = reinterpret_cast<std::uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    std::snprintf(buf, sizeof buf, "CRASH: exception %08lx at %08lx in %s (+%lx), access type %lu address %08lx", code,
                  static_cast<unsigned long>(addr), name, static_cast<unsigned long>(addr - reinterpret_cast<std::uintptr_t>(mod)),
                  ep->ExceptionRecord->NumberParameters > 0 ? static_cast<unsigned long>(ep->ExceptionRecord->ExceptionInformation[0]) : 0UL,
                  ep->ExceptionRecord->NumberParameters > 1 ? static_cast<unsigned long>(ep->ExceptionRecord->ExceptionInformation[1]) : 0UL);
    log(buf);
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
}  // namespace

bool Runtime::start(HMODULE self) {
  if (started_) return true;
  started_ = true;
  self_ = self;
  root_ = module_dir(self);
  set_log_dir(root_);
  log(std::string("Furnarchy ") + kVersion + " starting");
  AddVectoredExceptionHandler(0, crash_logger);

  // Identify the client.
  const HMODULE exe = GetModuleHandleW(nullptr);
  const auto exe_path = module_dir(nullptr) / [] {
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return std::filesystem::path(std::wstring(buf, n)).filename();
  }();
  std::string err;
  const auto image = PeImage::load(exe_path, &err);
  if (!image) {
    log("cannot read client image: " + err);
    return false;
  }
  const auto prof = resolve_client_profile(*image, root_ / L"memlocs", &err);
  if (!prof) {
    log("unsupported client: " + err);
    MessageBoxA(nullptr, ("Furnarchy does not recognise this Furcadia client.\n\n" + err).c_str(), "Furnarchy", MB_ICONWARNING);
    return false;
  }
  profile_ = *prof;
  map_hide_.configure({profile_.map_floor_rows, profile_.map_wall_rows, profile_.map_cols, profile_.map_rows, profile_.map_floor_loaded, profile_.map_refresh_fn, profile_.map_object_rows, profile_.map_invalidate_fn, profile_.map_wall_rows2, profile_.map_object_rows2});
  log("client profile from " + profile_.source);
  for (const auto& n : profile_.notes)
    if (n.rfind("WARNING:", 0) == 0) log(n);  // a memloc file that points somewhere odd (it was edited, or it is for another client)

  modules_ = std::make_unique<ModuleRegistry>(
      [this](const ModuleManifest& m, std::string& e) { return create_module(m, e); });

  NetProxy::Hooks hooks;
  hooks.state_changed = [this](NetState s) {
    if (s == NetState::Connected) {
      log("connected");
      if (modules_) modules_->broadcast_connection(true);
    }
    if (s == NetState::Disconnected) {
      log("disconnected");
      desctags_.forget_base();
      look_tries_ = 0;
      look_wait_ms_ = 0;
      look_pending_ms_ = 0;
      player_name_.clear();
      world_.reset();
      if (modules_) modules_->broadcast_connection(false);
    }
  };
  hooks.wake_client = [] { socket_hooks().wake_client(); };
  hooks.warn = [this](std::string_view w) { speak(std::string(w), true); };
  proxy_ = std::make_unique<NetProxy>(inbound_, outbound_, hooks);

  // Commands arrive as outbound speech.
  outbound_.add(Stage::Filters, [this](Line& l) {
    if (l.origin != Origin::Wire) return;
    // Login handshake: make sure the server sees the chosen character (the INI given to the client, or picked in Curses).
    {
      const auto act = login_.on_client_line(l.text);
      if (!act.note.empty()) log(act.note);
      if (act.kind == character::LoginAction::Kind::Replace) l.text = act.text;
      else if (act.kind == character::LoginAction::Kind::Cancel) { l.cancel(); return; }
    }
    // The description the client sends at login (and whenever it changes), before anything rewrites it.
    if (const auto rewritten = desctags_.on_outbound(l.text)) {
      l.text = *rewritten;
      self_desc_ = desctags_.base();  // the long description when one replaced the client's, else what the client sent
    }
    if (const auto who = wire::parse_login_name(l.text)) {
      player_name_ = wire::display_name(*who);
      log("login as " + player_name_);
      modules_->broadcast_player_info();
      modules_->broadcast_logged_in();
    }
    // Scripts and modules see "connect NAME ********"; the real password is put back as the line leaves (see set_finisher below).
    if (const auto masked = wire::mask_login_password(l.text, login_secret_)) l.text = *masked;
    static int sampled = 0;
    if (sampled < 25 && !l.text.empty()) {  // first bytes + length only: never log content (passwords)
      ++sampled;
      char b[64];
      std::snprintf(b, sizeof b, "outbound #%d: first byte 0x%02X, length %zu", sampled,
                    static_cast<unsigned>(static_cast<unsigned char>(l.text[0])), l.text.size());
      log(b);
    }
    if (l.text.find(prefix_) != std::string::npos && l.text.find(prefix_) < 4) {
      // Diagnostic: show exactly what the client sent (printable ASCII, others as \xNN).
      std::string shown;
      for (const char c0 : l.text.substr(0, 80)) {
        const auto ch = static_cast<unsigned char>(c0);
        if (ch >= 32 && ch < 127) shown += static_cast<char>(ch);
        else { char b[8]; std::snprintf(b, sizeof b, "\\x%02X", ch); shown += b; }
      }
      log("outbound line with command prefix: [" + shown + "]");
    }
    const auto sc = CommandDispatcher::classify_wire_line(l.text, prefix_);
    using K = CommandDispatcher::SpeechClass::Kind;
    if (sc.kind == K::Command) {
      l.cancel();
      if (!run_command_chain(sc.payload))
        speak("Unknown command: " + text::escape_markup(sc.payload), true);
    } else if (sc.kind == K::EscapedSpeech) {
      l.text = sc.payload;
    }
  });
  // Remember what the server says about the dream (camera, avatars) before anyone rewrites it.
  inbound_.add(Stage::Filters, [this](Line& l) {
    if (l.origin != Origin::Wire) return;
    if (World::is_map_change(l.text)) world_.reset();  // the old map's avatars are gone
    world_.feed(l.text);
    if (look_pending_ms_ > 0 && l.text.compare(0, 10, "((You see ") == 0 && !player_name_.empty()) l.hidden |= Hide::Client;
    if (look_pending_ms_ > 0 && (l.text.find("<desc") != std::string::npos || l.text.compare(0, 6, "((You ") == 0)) {
      std::string shown;
      for (const char c0 : l.text.substr(0, 48)) {
        const auto ch = static_cast<unsigned char>(c0);
        if (ch >= 32 && ch < 127) shown += static_cast<char>(ch);
        else { char b[8]; std::snprintf(b, sizeof b, "\\x%02X", ch); shown += b; }
      }
      log("self look: reply candidate (length " + std::to_string(l.text.size()) + ") starts [" + shown + "]");
    }
    note_self_info(l.text, &l);
    // Diagnostics for "where do dreams come from": server control lines about maps/downloads are logged whole
    // (printable characters only, cut at 300). Chat lines (those starting with '(') are never logged.
    if (!l.text.empty() && l.text[0] == ']' && l.text.size() > 1) {
      auto low = l.text;
      for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      const char k = l.text[1];
      static int budget = 80;
      if (budget > 0 && (k == 'q' || k == 'c' || low.find("http") != std::string::npos || low.find(".map") != std::string::npos || low.find("dream") != std::string::npos)) {
        --budget;
        std::string shown;
        for (const char c0 : l.text.substr(0, 300)) {
          const auto ch = static_cast<unsigned char>(c0);
          if (ch >= 32 && ch < 127) shown += static_cast<char>(ch);
          else { char b[8]; std::snprintf(b, sizeof b, "\\x%02X", ch); shown += b; }
        }
        log("dream line: [" + shown + "]" + (l.text.size() > 300 ? " (cut; length " + std::to_string(l.text.size()) + ")" : ""));
      }
    }
    // Diagnostics: the first time each kind of line is seen, log its first byte and length (never the content).
    static std::set<char> seen;
    if (!l.text.empty() && l.text[0] != '(' && seen.size() < 60 && seen.insert(l.text[0]).second) {
      char b[96];
      std::snprintf(b, sizeof b, "inbound kind '%c' (0x%02X) first seen, length %zu", l.text[0],
                    static_cast<unsigned>(static_cast<unsigned char>(l.text[0])), l.text.size());
      log(b);
    }
  });
  // Modules stage fan-out.
  inbound_.add(Stage::Scripts, [this](Line& l) { if (scripts_) scripts_->line(l, true); });
  outbound_.set_finisher([this](std::string& t) {
    if (!login_secret_.empty() && t.rfind("connect ", 0) == 0) t = wire::unmask_login_password(t, login_secret_);
  });
  outbound_.add(Stage::Scripts, [this](Line& l) { if (scripts_) scripts_->line(l, false); });
  inbound_.add(Stage::Modules, [this](Line& l) { modules_->dispatch_inbound(l); });
  outbound_.add(Stage::Modules, [this](Line& l) { modules_->dispatch_outbound(l); });

  register_builtin_commands();
  load_command_line_character();

  if (!socket_hooks().install(exe, *proxy_)) speak("Network hooks failed; Furnarchy is inactive.", true);
  HttpLog::install(exe);  // diagnostics only: logs where dream files and portraits are fetched from

  ClientHookCallbacks cb;
  cb.chatbox = [this](const char* l) { return on_chatbox(l); };
  cb.player_menu = [this](const char* n) { on_player_menu(n); };
  std::string report;
  if (auto ini = IniFile::load(root_ / L"launch.ini"))
    {
      if (const auto v = ini->get("allow_pipes")) hooks_.set_allow_pipes(*v == "1");
      if (const auto v = ini->get("minimize_to_tray")) tray_.set_enabled(*v == "1");
      if (const auto v = ini->get("strict_modules")) strict_modules_ = *v == "1";
    }
  hooks_.install(profile_, cb, &report);
  if (hooks_.menu_hooked()) {
    const bool ok = PlayerMenuExt::instance().install(exe, [this](int id, const std::string& who) { modules_->dispatch_menu_command(id, who.c_str()); });
    report += ok ? "PlayerMenu: popup extension hooked\n" : "PlayerMenu: TrackPopupMenu import not found; menu extension off\n";
  }
  log("client hooks:\n" + report);

  g_last_input = GetTickCount();
  input_hook_ = SetWindowsHookExW(WH_GETMESSAGE, input_hook_proc, self_, GetCurrentThreadId());
  if (!input_hook_) log("input hook failed: " + std::to_string(GetLastError()));

  load_modules();
  scripts_ = make_script_engine(make_host(), root_);
  scripts_->start();
  skin_ = std::make_unique<SkinWindow>(*this);
  last_tick_ = GetTickCount();
  SetTimer(nullptr, 0, kTimerMs, timer_proc);
  return true;
}

void Runtime::load_command_line_character() {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::vector<std::string> args;
  for (int i = 1; argv && i < argc; ++i) args.push_back(narrow(argv[i]));
  if (argv) LocalFree(argv);
  log("client command line has " + std::to_string(args.size()) + " argument(s)");
  const auto ini = character::find_ini_argument(args);
  if (!ini) return;
  const auto c = character::load(*ini);
  if (!c) { log("character INI argument could not be read"); return; }
  log("character INI given: name '" + c->display_name() + "', " + std::to_string(c->desc.size()) + " desc chars, colours " +
      (character::colors_valid(c->colors) ? "valid" : "INVALID") + ", password length " + std::to_string(c->password.size()));
  login_.set_target(*c, /*enforce=*/false);  // the client reads the INI itself
}

void Runtime::open_curses() {
#ifdef FURN_NO_CURSES
  speak("This build was made without the Curses character screen.", true);
#else
  if (!curses_) {
    character::LoginHandshake* login = &login_;
    CursesCallbacks cb;
    cb.play = [this, login](const character::Character& c) {
      login->set_target(c);
      log("Curses: chose '" + c.display_name() + "'");
      speak("Curses: playing as <b>" + text::escape_markup(c.display_name()) + "</b>. Press Connect in Furcadia (any name and password).");
      if (curses_) curses_->close();
    };
    cb.create = [this] { speak("Character creation starts from curses.exe (it launches Furcadia with -create).", true); };
    cb.closed = [] {};
    curses_ = std::make_unique<CursesWindow>(self_, cb, root_ / L"curses.ini", false);
    curses_->set_furcadia_dir(module_dir(nullptr));
  }
  if (!curses_->hwnd()) curses_->open(nullptr);
  else SetForegroundWindow(curses_->hwnd());
#endif
}

// Sets key=0/1 in launch.ini, keeping every other line.
void Runtime::set_launch_flag(const std::string& key, bool on) {
  const auto path = root_ / L"launch.ini";
  std::vector<std::string> lines;
  {
    std::ifstream in(path);
    for (std::string l; std::getline(in, l);) lines.push_back(l);
  }
  bool done = false;
  for (auto& l : lines)
    if (l.rfind(key + "=", 0) == 0) { l = key + "=" + (on ? "1" : "0"); done = true; }
  if (!done) lines.push_back(key + "=" + (on ? "1" : "0"));
  std::ofstream out(path, std::ios::trunc);
  for (const auto& l : lines) out << l << "\n";
}

namespace {
/// Restricts a folder (and what it holds) to the current Windows user and the system, or gives the folder its normal inherited permissions back.
std::string secure_folder(const std::filesystem::path& dir, bool on) {
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (on) {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return "could not read the current user (error " + std::to_string(GetLastError()) + ")";
    DWORD need = 0;
    GetTokenInformation(tok, TokenUser, nullptr, 0, &need);
    std::vector<char> buf(need ? need : 1);
    const bool got = GetTokenInformation(tok, TokenUser, buf.data(), need, &need) != 0;
    CloseHandle(tok);
    if (!got) return "could not read the current user";
    PSID user = reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid;
    PSID system = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-5-18", &system)) return "could not build the permission list";
    EXPLICIT_ACCESSW ea[2]{};
    const PSID sids[2] = {user, system};
    for (int i = 0; i < 2; ++i) {
      ea[i].grfAccessPermissions = GENERIC_ALL;
      ea[i].grfAccessMode = SET_ACCESS;
      ea[i].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
      ea[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
      ea[i].Trustee.TrusteeType = i == 0 ? TRUSTEE_IS_USER : TRUSTEE_IS_WELL_KNOWN_GROUP;
      ea[i].Trustee.ptstrName = reinterpret_cast<LPWSTR>(sids[i]);
    }
    PACL acl = nullptr;
    const DWORD r1 = SetEntriesInAclW(2, ea, nullptr, &acl);
    LocalFree(system);
    if (r1 != ERROR_SUCCESS) return "could not build the permission list (error " + std::to_string(r1) + ")";
    std::wstring w = dir.native();
    const DWORD r2 = SetNamedSecurityInfoW(w.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, acl, nullptr);
    LocalFree(acl);
    return r2 == ERROR_SUCCESS ? std::string() : "Windows refused to change the permissions (error " + std::to_string(r2) + ")";
  }
  alignas(8) char abuf[64];
  auto* empty = reinterpret_cast<PACL>(abuf);
  if (!InitializeAcl(empty, sizeof abuf, ACL_REVISION)) return "could not build the permission list";
  std::wstring w = dir.native();
  const DWORD r = SetNamedSecurityInfoW(w.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, empty, nullptr);
  return r == ERROR_SUCCESS ? std::string() : "Windows refused to change the permissions (error " + std::to_string(r) + ")";
}
}  // namespace

void Runtime::register_builtin_commands() {
  commands_.add("curses", [this](const CommandDispatcher::Args&) {
    curses_requested_ = true;  // opened from the timer so the window lives on the client's UI thread
    return true;
  });
  // Floors, walls and items (the object layer) are hidden by blanking the client's tile data (see map_hide.cpp).
  auto layer_cmd = [this](const std::string& which, const std::string& state) {
    std::string why;
    const bool show = state == "on";
    const bool ok = which == "floors" ? map_hide_.set_floors(show, &why)
                  : which == "walls"  ? map_hide_.set_walls(show, &why)
                                      : map_hide_.set_objects(show, &why);
    if (!ok) { speak("[f] Couldn't change the " + which + ": " + why, true); return; }
    if (HWND w = socket_hooks().client_window()) InvalidateRect(w, nullptr, FALSE);
    speak("[f] The " + which + " are now <b>" + (show ? "shown" : "hidden") + "</b>. (<b>@" + (which == "floors" ? "floors" : which == "walls" ? "walls" : "items") + " on</b> brings them back.)");
  };
  auto hidden_now = [this](const std::string& which) {
    return which == "floors" ? map_hide_.floors_hidden() : which == "walls" ? map_hide_.walls_hidden() : map_hide_.objects_hidden();
  };
  for (const char* nm : {"floors", "walls", "items"}) {
    commands_.add(nm, [this, nm, layer_cmd, hidden_now](const CommandDispatcher::Args& a) {
      const std::string which = std::string(nm) == "items" ? "items" : nm;
      const std::string key = which == "items" ? "objects" : which;
      std::string state = a.size() > 1 ? std::string(a[1]) : std::string();
      if (state.empty()) state = hidden_now(key) ? "on" : "off";  // no argument: flip it
      if (state != "on" && state != "off") { speak("[f] <b>" + std::string(nm) + "</b> on|off - show or hide the dream's " + which + " (no argument flips it).", true); return true; }
      layer_cmd(key, state);
      return true;
    });
  }
  // @all on|off: floors, walls and items together (no argument flips: shows all if anything is hidden)
  auto all_cmd = [this](const std::string& state) {
    std::string why, bad;
    const bool show = state == "on";
    if (!map_hide_.set_floors(show, &why)) bad = why;
    if (!map_hide_.set_walls(show, &why) && bad.empty()) bad = why;
    if (!map_hide_.set_objects(show, &why) && bad.empty()) bad = why;
    if (HWND w = socket_hooks().client_window()) InvalidateRect(w, nullptr, FALSE);
    if (!bad.empty()) { speak("[f] Couldn't change everything: " + bad, true); return; }
    speak(std::string("[f] Floors, walls and items are now <b>") + (show ? "shown" : "hidden") + "</b>. (<b>@all on</b> brings them all back.)");
  };
  // @httplog [secrets|headers|bodies on|off]: opt-in switches for what the web log may contain (all off by default)
  commands_.add("httplog", [this](const CommandDispatcher::Args& a) {
    if (a.size() >= 3) {
      const std::string what = a[1], st = a[2];
      const bool on = st == "on";
      if (on && what != "secrets" && what != "headers" && what != "bodies") { speak("[f] httplog: secrets, headers or bodies, then on or off.", true); return true; }
      if (on && !(a.size() >= 4 && a[3] == "confirm")) {
        speak("[f] <b>@httplog " + text::escape_markup(what) + " on</b> can put passwords, session keys or private text in furnarchy.log. If you are sure, type <b>@httplog " + text::escape_markup(what) + " on confirm</b>. Turn it off again before sharing the log.", true);
        return true;
      }
      if (what == "secrets") HttpLog::set_log_secrets(on);
      else if (what == "headers") HttpLog::set_log_headers(on);
      else if (what == "bodies") HttpLog::set_log_bodies(on);
      else { speak("[f] httplog: secrets, headers or bodies, then on or off.", true); return true; }
      speak("[f] Web log <b>" + what + "</b>: <b>" + (on ? "on" : "off") + "</b>." + (on ? " furnarchy.log may now contain credentials - don't share it." : ""));
      return true;
    }
    auto st = [](bool b) { return b ? "on" : "off"; };
    speak(std::string("[f] <b>httplog</b> secrets|headers|bodies on confirm|off - what the web log may contain. Now: secrets <b>") + st(HttpLog::log_secrets()) +
          "</b> (token/key-like values in addresses), headers <b>" + st(HttpLog::log_headers()) + "</b> (all request headers incl. Authorization/Cookie, and response cookies), bodies <b>" +
          st(HttpLog::log_bodies()) + "</b> (request bodies).");
    return true;
  });
  commands_.add("all", [this, all_cmd](const CommandDispatcher::Args& a) {
    std::string state = a.size() > 1 ? std::string(a[1]) : std::string();
    if (state.empty()) state = (map_hide_.floors_hidden() || map_hide_.walls_hidden() || map_hide_.objects_hidden()) ? "on" : "off";
    if (state != "on" && state != "off") { speak("[f] <b>all</b> on|off - show or hide the dream's floors, walls and items together (no argument flips them).", true); return true; }
    all_cmd(state);
    return true;
  });
  commands_.add("render", [this, layer_cmd, hidden_now, all_cmd](const CommandDispatcher::Args& a) {
    // @render floors|walls|items|avatars on|off
    struct Layer { const char* name; std::uint32_t addr; };
    const Layer layers[] = {{"avatars", profile_.render_avatar_call}};
    if (a.size() < 3) {
      speak("[f] <b>render</b> floors|walls|items|all on|off - hide or show that layer of the dream. Also available as <b>@floors</b>, <b>@walls</b>, <b>@items</b> and <b>@all</b>.");
      speak("[f] (avatars can't be switched in this client build yet.)");
      std::string h;
      for (const char* k : {"floors", "walls", "objects"}) if (hidden_now(k)) h += std::string(" ") + (std::string(k) == "objects" ? "items" : k);
      if (!h.empty()) speak("[f] Hidden right now:" + h);
      return true;
    }
    std::string which = std::string(a[1]);
    const std::string state = std::string(a[2]);
    if (which == "all") { if (state != "on" && state != "off") { speak("[f] Say <b>on</b> or <b>off</b>.", true); return true; } all_cmd(state); return true; }
    if (which == "items" || which == "objects") which = "objects";
    if (state != "on" && state != "off") { speak("[f] Say <b>on</b> or <b>off</b>.", true); return true; }
    if (which == "floors" || which == "walls" || which == "objects") { layer_cmd(which, state); return true; }
    for (const auto& l : layers) {
      if (which != l.name) continue;
      if (!l.addr) { speak(std::string("[f] This client build has no address for the ") + l.name + " layer yet (RENDER_*_CALL in its memloc file), so it can't be switched.", true); return true; }
      std::string why;
      if (!render_toggle_.set(l.addr, state == "on", &why)) { speak("[f] Couldn't change " + which + ": " + why, true); return true; }
      if (HWND w = socket_hooks().client_window()) InvalidateRect(w, nullptr, FALSE);
      speak("[f] Drawing of " + which + " is now <b>" + state + "</b>.");
      return true;
    }
    speak("[f] Layers: floors, walls, items, avatars.", true);
    return true;
  });
  commands_.add("tray", [this](const CommandDispatcher::Args& a) {
    const std::string arg = a.size() > 1 ? std::string(a[1]) : std::string();
    if (arg == "help") {
      speak("[f] <b>tray</b> - minimize the Furcadia window to the system tray (notification area).");
      speak("[f] tray on / tray off - make the minimize button send the window to the tray (remembered in launch.ini)");
      speak("[f] tray now - hide the window to the tray right now");
      speak("[f] Click the tray icon to bring it back; right-click it for Restore / Close Furcadia.");
      return true;
    }
    if (speak_at_ && !speak_logged_ && !proxy_->has_pending_inbound()) {
    static int shown = 0;
    if (shown < 10) { ++shown; log("speak: client took the line after " + std::to_string(GetTickCount() - speak_at_) + " ms"); }
    speak_logged_ = true;
  }
  if (nudge_ticks_ > 0) {
    --nudge_ticks_;
    if (socket_hooks().connected()) nudge_client();
  }
  if (!tray_.attached()) { speak("The client window isn't ready yet; try again in a moment.", true); return true; }
    if (arg == "now") { tray_.minimize_now(); return true; }
    const bool on = arg == "on" ? true : arg == "off" ? false : !tray_.enabled();
    tray_.set_enabled(on);
    set_launch_flag("minimize_to_tray", on);
    speak(on ? "Minimize-to-tray is <b>on</b>: the minimize button sends Furcadia to the system tray. (<b>@tray now</b> hides it immediately.)"
             : "Minimize-to-tray is <b>off</b>: the minimize button works as usual.");
    return true;
  });
  commands_.add("furn", [this](const CommandDispatcher::Args&) {
    speak(std::string("<b>Furnarchy ") + kVersion + "</b> client " + [&] {
      char b[16];
      std::snprintf(b, sizeof b, "%08X", static_cast<unsigned>(profile_.crc32));
      return std::string(b);
    }() + " (" + profile_.source + "), chat hook " + (hooks_ok() ? "on" : "OFF"));
    return true;
  });
  commands_.add("modls", [this](const CommandDispatcher::Args&) {
    for (const auto& m : modules_->manifests()) {
      const auto chk = verify_module(m.root, m.dll, root_ / L"trusted_modules.txt");
      speak(std::string(modules_->is_enabled(m.folder) ? "[on]  " : "[off] ") + text::escape_markup(m.name) +
            " (" + text::escape_markup(m.folder) + ")" + (chk.trust == ModuleTrust::Verified ? "" : std::string(" - ") + describe(chk.trust)));
    }
    return true;
  });
  commands_.add("modtrust", [this](const CommandDispatcher::Args& a) {
    if (a.size() < 2) { speak("usage: modtrust <module folder>  (approves that module's current file; see strict_modules in launch.ini)", true); return true; }
    for (const auto& m : modules_->manifests())
      if (m.folder == a[1]) {
        if (trust_module(m.root, m.dll, root_ / L"trusted_modules.txt")) speak("Approved the current file of " + text::escape_markup(m.name) + ". If you change it later, approve it again.");
        else speak("Could not read " + text::escape_markup(m.dll) + " or save trusted_modules.txt.", true);
        return true;
      }
    speak("No such module: " + text::escape_markup(a[1]), true);
    return true;
  });
  commands_.add("secure-data", [this](const CommandDispatcher::Args& a) {
    const bool off = a.size() > 1 && a[1] == "off";
    if (a.size() < 2 || (!off && a[1] != "on")) {
      speak("usage: secure-data on|off  (on: only your Windows account and the system can open the data folder, where modules keep settings and saved tokens; off: normal permissions again)", true);
      return true;
    }
    const std::string e = secure_folder(root_ / L"data", !off);
    if (e.empty()) speak(off ? "The data folder has its normal permissions again." : "The data folder can now only be opened by your Windows account and the system. If you run Furnarchy from another Windows account later, use <b>@secure-data off</b> first.");
    else speak("Could not change the data folder: " + text::escape_markup(e), true);
    return true;
  });
  commands_.add("modon", [this](const CommandDispatcher::Args& a) {
    if (a.size() < 2) { speak("usage: modon <module>", true); return true; }
    std::string e;
    if (modules_->enable(a[1], &e)) { speak("Enabled " + text::escape_markup(a[1])); save_enabled(); }
    else speak("Could not enable " + text::escape_markup(a[1]) + ": " + text::escape_markup(e), true);
    return true;
  });
  commands_.add("modoff", [this](const CommandDispatcher::Args& a) {
    if (a.size() < 2) { speak("usage: modoff <module>", true); return true; }
    if (modules_->disable(a[1])) { speak("Disabled " + text::escape_markup(a[1])); save_enabled(); }
    else speak("Module not enabled: " + text::escape_markup(a[1]), true);
    return true;
  });
}

void Runtime::load_modules() {
  std::vector<std::string> errors;
  const auto n = modules_->discover(root_ / L"modules", &errors);
  log("modules discovered: " + std::to_string(n));
  for (const auto& e : errors) log("module: " + e);
  std::ifstream in(root_ / L"enabled_modules.txt");
  for (std::string line; std::getline(in, line);) {
    line = std::string(text::trim(line));
    if (line.empty()) continue;
    // Modules renamed or merged since an older build keep their enabled state.
    static const std::pair<const char*, const char*> renamed[] = {{"winampeeny", "amp"}, {"rolltroll", "diceoffate"},
                                                                   {"markdownchat", "chatty"}, {"notifier", "chatty"}, {"mapview", "furetro"}, {"idlehands", "autoresponder"}};
    for (const auto& r : renamed)
      if (line == r.first) line = r.second;
    std::string e;
    if (!modules_->enable(line, &e)) log("cannot enable " + line + ": " + e);
  }
}

void Runtime::save_enabled() {
  std::ofstream out(root_ / L"enabled_modules.txt", std::ios::trunc);
  for (const auto& f : modules_->enabled_folders()) out << f << '\n';
}

std::unique_ptr<ModuleInstance> Runtime::create_module(const ModuleManifest& m, std::string& error) {
  if (m.adapter != Adapter::Native) {
    error = "legacy f2 modules are not supported by this runtime yet (see docs/ROADMAP.md)";
    return nullptr;
  }
  const auto dll = m.root / widen(m.dll);
  {
    // Compare the module's files with the checksums that came with the release (warn only, unless launch.ini says strict_modules=1).
    const auto chk = verify_module(m.root, m.dll, root_ / L"trusted_modules.txt");
    if (chk.trust == ModuleTrust::Modified || chk.trust == ModuleTrust::Unlisted) {
      log("module " + m.folder + ": " + describe(chk.trust) + " (" + chk.file + ")");
      if (strict_modules_) {
        error = std::string("refused by strict_modules=1: ") + describe(chk.trust) + (chk.trust == ModuleTrust::Unlisted ? "; approve it with @modtrust " + m.folder : "");
        return nullptr;
      }
      if (module_warned_.insert(m.folder).second) {
        speak(chk.trust == ModuleTrust::Modified
                  ? "<b>Warning:</b> the module <b>" + text::escape_markup(m.name) + "</b> does not match the checksums that came with this release (" + text::escape_markup(chk.file) +
                        "). It may have been changed by something other than a Furnarchy update. It was loaded anyway; strict_modules=1 in launch.ini refuses modules like this."
                  : "Note: the module <b>" + text::escape_markup(m.name) + "</b> is not from a release (no checksum on file). If you installed or built it yourself, <b>@modtrust " +
                        text::escape_markup(m.folder) + "</b> approves this exact file; strict_modules=1 in launch.ini loads only approved modules.",
              chk.trust == ModuleTrust::Modified);
      }
    }
  }
  const HMODULE lib = LoadLibraryW(dll.c_str());
  if (!lib) {
    error = "LoadLibrary failed (" + std::to_string(GetLastError()) + ") for " + narrow(dll.native());
    return nullptr;
  }
  auto entry = reinterpret_cast<FurnModuleEntryFn>(GetProcAddress(lib, "furn_module_entry"));
  FurnModuleInfo info{};
  const FurnModuleVTable* vt = entry ? entry(FURN_MODULE_API_VERSION, &info) : nullptr;
  if (!vt || vt->struct_size < sizeof(void*) * 2 || !vt->create) {
    FreeLibrary(lib);
    error = "not a Furnarchy 4 module (no compatible furn_module_entry)";
    return nullptr;
  }
  static const FurnHost host = make_host();
  void* inst = vt->create(&host);
  if (!inst) {
    FreeLibrary(lib);
    error = "module refused to start";
    return nullptr;
  }
  return std::make_unique<NativeModule>(lib, vt, inst, m.name, m.root);
}

bool Runtime::run_command_chain(const std::string& c) {
  if (commands_.dispatch(c)) return true;
  const auto argv = text::split_args(c);
  if (modules_->dispatch_command(argv)) return true;
  if (scripts_) {
    std::vector<std::string_view> v(argv.begin(), argv.end());
    return scripts_->command(v);
  }
  return false;
}

void Runtime::speak(const std::string& markup, bool is_error) {
  if (is_error) log("error shown: " + markup);
  std::string one_line = markup;
  for (char& c : one_line)
    if (c == '\r' || c == '\n') c = ' ';
  if (socket_hooks().connected()) {
    // Preferred route: deliver it as a server chat line ("(" + text). The client then handles it
    // through its normal network code, which also refreshes the chat view. Writing into the chat
    // box directly (sysmsg helper) from here left the line invisible until the next real update.
    send_to_client("(" + one_line);
    nudge_client();      // make the client read and repaint now, not on its next mouse move / network event
    nudge_ticks_ = 3;
    speak_at_ = GetTickCount();
    speak_logged_ = false;    // and again from the timer, in case the first wake landed while the client was mid-send
    return;
  }
  // Not connected (title screen, module start-up): add it through the client's helper from the timer.
  pending_speech_.push_back(one_line);
}

void Runtime::run_command(const std::string& c, bool noecho) {
  (void)noecho;
  run_command_chain(c);
}

void Runtime::send_to_server(const std::string& line) {
  proxy_->inject_outbound_line(line);
  after_injection();
}
void Runtime::send_to_client(const std::string& line) {
  static int logged = 0;
  if (!line.empty() && line[0] == '@' && logged < 12) {
    ++logged;
    const auto cam = world_.camera();
    log("module injected camera line (" + std::to_string(line.size()) + " bytes); server camera " +
        (cam ? std::to_string(cam->first) + "," + std::to_string(cam->second) : std::string("unknown")) + "; avatars tracked " +
        std::to_string(world_.avatars().size()));
  }
  proxy_->inject_inbound_line(line);
  after_injection();
}
// Finds the client's chat input box: a visible, editable edit control; the lowest one wins (the chat log sits above it).
namespace {
struct InputSearch {
  HWND best = nullptr;
  LONG bottom = -1;
  int seen = 0;
};
BOOL CALLBACK find_input_cb(HWND h, LPARAM lp) {
  auto* s = reinterpret_cast<InputSearch*>(lp);
  char cls[80] = {};
  GetClassNameA(h, cls, sizeof cls);
  std::string c = cls;
  for (auto& ch : c) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  const bool edit = c.find("edit") != std::string::npos;
  const LONG style = GetWindowLongA(h, GWL_STYLE);
  RECT r{};
  GetWindowRect(h, &r);
  if (s->seen++ < 40)
    log("input box search: child class '" + std::string(cls) + "' style " + std::to_string(style) + " rect " + std::to_string(r.left) + "," +
        std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom) + (IsWindowVisible(h) ? " visible" : " hidden"));
  if (!edit || !IsWindowVisible(h) || (style & ES_READONLY)) return TRUE;
  if (r.bottom > s->bottom) { s->bottom = r.bottom; s->best = h; }
  return TRUE;
}
}  // namespace

int Runtime::insert_input(const std::string& text) {
  const HWND w = socket_hooks().client_window();
  if (!w || !IsWindow(w)) return -1;
  const HWND top = GetAncestor(w, GA_ROOT);
  InputSearch found;
  static bool logged = false;
  if (logged) found.seen = 1000;  // only list the children the first time
  logged = true;
  EnumChildWindows(top, find_input_cb, reinterpret_cast<LPARAM>(&found));
  if (found.best) {
    SetForegroundWindow(top);
    SetFocus(found.best);
    const int len = GetWindowTextLengthA(found.best);
    SendMessageA(found.best, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
    SendMessageA(found.best, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(text.c_str()));
    return 1;
  }
  // No standard edit control: the client draws its own input box. Send the text as typed characters to whichever
  // window has the keyboard focus in the client's UI thread (falling back to the client window itself).
  {
    SetForegroundWindow(top);
    const DWORD tid = GetWindowThreadProcessId(w, nullptr);
    GUITHREADINFO gi{};
    gi.cbSize = sizeof gi;
    HWND target = w;
    if (GetGUIThreadInfo(tid, &gi) && gi.hwndFocus) target = gi.hwndFocus;
    char cls[80] = {};
    GetClassNameA(target, cls, sizeof cls);
    log(std::string("insert_input: no edit control; typing into window class '") + cls + "'");
    if (IsWindowUnicode(target) || true) {
      int n = 0;
      for (const char c : text) {
        const auto ch = static_cast<unsigned char>(c);
        if (ch < 32) continue;
        PostMessageA(target, WM_CHAR, static_cast<WPARAM>(ch), 1);
        ++n;
      }
      if (n > 0) return 1;
    }
  }
  // Last resort: put the text on the clipboard so it can be pasted with Ctrl+V.
  if (!OpenClipboard(top)) return -1;
  EmptyClipboard();
  if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1)) {
    std::memcpy(GlobalLock(mem), text.c_str(), text.size() + 1);
    GlobalUnlock(mem);
    if (!SetClipboardData(CF_TEXT, mem)) GlobalFree(mem);
  }
  CloseClipboard();
  log("insert_input: chat input box not found; text copied to the clipboard");
  return 0;
}

void Runtime::nudge_client() {
  after_injection();
  const HWND w = socket_hooks().client_window();
  if (!w || !IsWindow(w)) return;
  const HWND top = GetAncestor(w, GA_ROOT);
  POINT pt{};
  GetCursorPos(&pt);
  ScreenToClient(w, &pt);
  // The client only refreshes its chat view when it sees input, and a mouse move to the *same* spot is ignored,
  // so wiggle by a pixel and come back, at the window and at whichever child has the focus.
  HWND targets[2] = {w, nullptr};
  GUITHREADINFO gi{};
  gi.cbSize = sizeof gi;
  if (GetGUIThreadInfo(GetWindowThreadProcessId(w, nullptr), &gi)) targets[1] = gi.hwndFocus;
  for (HWND t : targets) {
    if (!t || !IsWindow(t)) continue;
    POINT p = pt;
    if (t != w) { p = {0, 0}; GetCursorPos(&p); ScreenToClient(t, &p); }
    PostMessageW(t, WM_MOUSEMOVE, 0, MAKELPARAM(p.x + 1, p.y));
    PostMessageW(t, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
  }
  RedrawWindow(top ? top : w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}
void Runtime::after_injection() {
  proxy_->pump();
  socket_hooks().flush();
  if (proxy_->has_pending_inbound()) socket_hooks().wake_client();
}
// Colour codes arrive as "]}<colors><gsd>"; looking at yourself answers
// "(<desc shortname='name' />&gt; <description>" (markup escaped as entities).
void Runtime::note_self_info(const std::string& t, Line* cur) {
  // "]B<id> <name>" is the server telling us who we are. Account logins do not put the character's name on the connect line,
  // so this is the reliable source ("Honey|Dipper" on the wire).
  if (t.size() > 3 && t[0] == ']' && t[1] == 'B') {
    const auto sp = t.find(' ');
    if (sp != std::string::npos && sp + 1 < t.size()) {
      const std::string who = wire::display_name(t.substr(sp + 1));
      if (who != player_name_) {
        player_name_ = who;
        log("server says we are " + player_name_);
        if (modules_) modules_->broadcast_player_info();
      }
    }
    return;
  }
  if (t.size() > 2 && t[0] == ']' && t[1] == '}') { self_colors_ = t.substr(2); return; }
  static const std::string tag = "(<desc shortname='";
  const auto at = t.find(tag);
  if (at == std::string::npos || at > 3 || player_name_.empty()) return;
  const auto end = t.find("' />", at + tag.size());
  if (end == std::string::npos) return;
  const auto squash = [](const std::string& in) {
    std::string o;
    for (const char c : in) if (c != ' ' && c != '|') o += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    return o;
  };
  if (squash(t.substr(at + tag.size(), end - at - tag.size())) != squash(player_name_)) return;
  std::string text = t.substr(end + 4);
  if (text.compare(0, 4, "&gt;") == 0) text.erase(0, 4);
  while (!text.empty() && text.front() == ' ') text.erase(0, 1);
  for (const auto& [from, to] : {std::pair<std::string, std::string>{"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&amp;", "&"}}) {
    for (std::size_t pos = 0; (pos = text.find(from, pos)) != std::string::npos; pos += to.size()) text.replace(pos, from.size(), to);
  }
  if (text.empty()) return;
  if (look_pending_ms_ > 0) {  // we asked for it: keep it off the chat screen
    look_pending_ms_ = 0;
    if (cur) cur->hidden |= Hide::Client;
    if (const auto line = desctags_.learn_base(text)) send_to_server(*line);
    self_desc_ = desctags_.base().empty() ? text : desctags_.base();
    return;
  }
  self_desc_ = desctags_.strip_all(text);  // without any tag a module appended
}

// Account logins keep the description on the server and the client never sends it, so description tags would
// have nothing to append to. Look at yourself once to read it ("l %name" answers with your description).
void Runtime::request_self_look(std::uint32_t dt) {
  if (look_pending_ms_ > 0) look_pending_ms_ = look_pending_ms_ > static_cast<int>(dt) ? look_pending_ms_ - static_cast<int>(dt) : 0;
  const bool want = desctags_.has_tags() && !desctags_.has_base();
  if (!want || look_tries_ >= 5) return;
  if (!proxy_ || proxy_->state() != NetState::Connected) return;
  if (player_name_.empty()) {
    static bool said = false;
    if (!said) { said = true; log("self look: waiting, the character name is not known yet (no connect line seen)"); }
    return;
  }
  if (look_pending_ms_ > 0) return;
  // Wait until we are in the dream; after a couple of tries go ahead anyway (the avatar list may spell the name differently).
  if (look_tries_ < 2 && !world_.find_name(player_name_, false)) return;
  look_wait_ms_ -= static_cast<int>(dt);
  if (look_wait_ms_ > 0) return;
  look_wait_ms_ = 5000;
  ++look_tries_;
  look_pending_ms_ = 4000;
  // Attempts alternate between the typed form ("look Honey Dipper") and the short-name form ("l %honeydipper").
  std::string line;
  if (look_tries_ % 2 == 1) {
    line = "\"look " + player_name_;
  } else {
    std::string n;
    for (const char c : player_name_) if (c != ' ' && c != '|') n += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    line = "\"l %" + n;
  }
  log("self look #" + std::to_string(look_tries_) + ": asking the server for the description (form " + std::string(look_tries_ % 2 == 1 ? "look" : "l %") + ", name length " +
      std::to_string(player_name_.size()) + ")");
  send_to_server(line);
}

Line* Runtime::current_line() {
  if (auto* l = inbound_.current()) return l;
  return outbound_.current();
}

void Runtime::on_timer() {
  if (!started_) return;
  if (curses_requested_) { curses_requested_ = false; open_curses(); }
  if (!tray_.attached()) {
    const HWND cw = socket_hooks().client_window();
    if (cw && IsWindow(cw)) tray_.attach(GetAncestor(cw, GA_ROOT));
  }
  const DWORD now = GetTickCount();
  const std::uint32_t dt = now - last_tick_;
  last_tick_ = now;
  request_self_look(dt);
  if (!pending_speech_.empty()) {
    auto q = std::move(pending_speech_);
    pending_speech_.clear();
    std::size_t shown = 0;
    for (const auto& s : q) {
      if (hooks_.push_sysmsg(s.c_str())) ++shown;
      else pending_speech_.push_back(s);  // chat object not ready yet: retry next tick
    }
    if (shown) {
      if (const HWND wnd = socket_hooks().client_window())
        RedrawWindow(wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
  }
  proxy_->pump();
  socket_hooks().flush();
  if (proxy_->has_pending_inbound()) socket_hooks().wake_client();
  modules_->tick(dt);
  if (scripts_) scripts_->tick(dt);
  map_hide_.tick();
  if (skin_) skin_->on_timer();
}

const char* Runtime::on_chatbox(const char* line) {
  if (in_chatbox_hook_) return line;  // lines we generate while handling one
  in_chatbox_hook_ = true;
  const char* result = line;
  if (!std::strcmp(line, "Retrying...") || modules_->dispatch_chatbox(line)) result = nullptr;
  in_chatbox_hook_ = false;
  return result;
}

void Runtime::on_player_menu(const char* name) {
  PlayerMenuExt::instance().arm(name ? name : "");
  modules_->dispatch_player_menu(name);
}

}  // namespace furn::win
