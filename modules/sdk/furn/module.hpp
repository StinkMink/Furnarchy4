#pragma once
// C++20 convenience layer over the stable C ABI (furn/module_api.h).
//
//   class Hello : public furn::Module {
//    public:
//     explicit Hello(const FurnHost& h) : Module(h) {}
//     void on_start() override { speak("hello!"); }
//   };
//   FURN_DEFINE_MODULE(Hello, "Hello", "1.0", "you", "Says hello")
//
// Exceptions never cross the ABI: every callback is wrapped in try/catch.
#include <cstddef>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "furn/module_api.h"
#ifdef _WIN32
#include "furn/ui_theme.hpp"
#endif

namespace furn {

class Module {
 public:
  explicit Module(const FurnHost& host) {
    // Copy only what the host actually provides; newer fields stay null with an older host.
    std::memset(&host_, 0, sizeof host_);
    std::memcpy(&host_, &host, host.struct_size < sizeof host_ ? host.struct_size : sizeof host_);
  }
  virtual ~Module() = default;
  Module(const Module&) = delete;
  Module& operator=(const Module&) = delete;

  // ---- override what you need -------------------------------------------------------
  /// Called by the thunk before on_start(). Not for modules.
  void set_root(const char* root) { root_ = root ? root : ""; }
  virtual void on_start() {}
  virtual void on_stop() {}
  virtual void on_enable(bool /*enabled*/) {}
  virtual void on_tick(unsigned /*ms*/) {}
  virtual void on_connected() {}
  virtual void on_disconnected() {}
  virtual void on_logged_in() {}
  /// Return true to keep the line out of the chat box.
  virtual bool on_chatbox(std::string_view /*line*/) { return false; }
  virtual void on_inbound(const FurnLine& /*line*/) {}
  virtual void on_outbound(const FurnLine& /*line*/) {}
  /// argv[0] is the command name. Return true if handled.
  virtual bool on_command(const std::vector<std::string_view>& /*argv*/) { return false; }
  virtual void on_event(const FurnEvent& /*ev*/) {}
  virtual void on_configure() {}
  virtual void on_player_info() {}
  /// Only while some module asked for fast_tick(true).
  virtual void on_fast_tick(unsigned /*ms*/) {}
  /// Only while key_capture(true). `shift` = Shift is held. Return true if you used the key.
  virtual bool on_key(unsigned /*vk*/, bool /*shift*/) { return false; }
  /// A player-menu item added with menu_add() was chosen for `player`.
  virtual void on_menu_command(int /*id*/, std::string_view /*player*/) {}
  /// The player right-click menu is opening for `player`.
  virtual void on_player_menu(std::string_view /*player*/) {}

  /// Does this module answer this command? (true for modules that never declared any)
  [[nodiscard]] bool owns_command(std::string_view name) const {
    if (commands_.empty()) return true;  // legacy module that never declared commands
    std::string n(name);
    for (auto& c : n) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return commands_.count(n) > 0;
  }

 protected:
  void speak(const std::string& text, bool is_error = false) const { host_.speak(text.c_str(), is_error); }
  /// Chat-box explanation text: every line starts with "[f] " so it stands out. Embedded newlines start new marked lines;
  /// a line the client wraps keeps its single mark.
  void explain(const std::string& text) const {
    std::size_t from = 0;
    for (;;) {
      const auto nl = text.find('\n', from);
      const std::string line = text.substr(from, nl == std::string::npos ? std::string::npos : nl - from);
      if (!line.empty()) speak("[f] " + line);
      if (nl == std::string::npos) break;
      from = nl + 1;
    }
  }
  /// Inserts text into the game's chat input box (it is NOT sent). 1 = inserted, 0 = copied to the clipboard instead, -1 = failed.
  int insert_input(const std::string& text) const { return host_.insert_input ? host_.insert_input(text.c_str()) : -1; }
  [[nodiscard]] void* client_window() const { return host_.client_window ? host_.client_window() : nullptr; }
  void run_command(const std::string& cmd, bool noecho = false) const { host_.run_command(cmd.c_str(), noecho); }
  void send_to_server(const std::string& line) const { host_.send_to_server(line.c_str()); }
  void send_to_client(const std::string& line) const { host_.send_to_client(line.c_str()); }
  void revise_line(const std::string& text) const { host_.revise_line(text.c_str()); }
  void hide_line(std::uint32_t flags = FURN_HIDE_ALL) const { host_.hide_line(flags); }
  [[nodiscard]] int connection_level() const { return host_.connection_level(); }
  [[nodiscard]] std::string data_dir() const { return host_.data_dir(); }
  /// Declares a command this module answers. Once a module has declared any, the host only passes it those commands.
  // ---- scripts (the engine lives in the proxy core) ----
  [[nodiscard]] std::string script_state() const { return host_.script_state ? host_.script_state() : ""; }
  int script_run(const std::string& name, const std::string& args = "") const { return host_.script_run ? host_.script_run(name.c_str(), args.c_str()) : 0; }
  int script_kill(const std::string& name_or_id) const { return host_.script_kill ? host_.script_kill(name_or_id.c_str()) : 0; }
  void script_autorun(const std::string& name, bool on) const { if (host_.script_autorun) host_.script_autorun(name.c_str(), on ? 1 : 0); }
  [[nodiscard]] std::string script_dir() const { return host_.script_dir ? host_.script_dir() : ""; }
  void register_command(const char* name) const {
    std::string n = name ? name : "";
    for (auto& c : n) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    commands_.insert(n);
    host_.register_command(name);
  }

  /// Description tags (no-ops / -1 with an old host).
  /// Sends `text` as your description now with all description tags appended; see FurnHost::desc_set_base.
  void desc_set_base(const std::string& text) const { if (host_.desc_set_base) host_.desc_set_base(text.c_str()); }
  /// The long description that replaces the client's short login one ("" clears it); see FurnHost::desc_long_set.
  void desc_long_set(const std::string& text) const { if (host_.desc_long_set) host_.desc_long_set(text.c_str()); }
  int desctag_register() const { return host_.desctag_register ? host_.desctag_register() : -1; }
  void desctag_set(int id, const std::string& text) const { if (host_.desctag_set && id >= 0) host_.desctag_set(id, text.c_str()); }
  void desctag_strip(int id, const std::string& prefix, const std::string& suffix) const { if (host_.desctag_strip && id >= 0) host_.desctag_strip(id, prefix.c_str(), suffix.c_str()); }
  void desctag_unregister(int id) const { if (host_.desctag_unregister && id >= 0) host_.desctag_unregister(id); }
  [[nodiscard]] std::string player_name() const { return host_.player_name ? host_.player_name() : ""; }
  [[nodiscard]] std::uint32_t idle_ms() const { return host_.idle_ms ? host_.idle_ms() : 0; }
  /// 0 = played. Names: Asterisk, Beep, Exclamation, Hand, Question; or the path of a .wav file.
  int play_sound(const std::string& s) const { return host_.play_sound ? host_.play_sound(s.c_str()) : -1; }
  void fast_tick(bool on) const { if (host_.fast_tick) host_.fast_tick(on ? 1 : 0); }
  void key_capture(bool on) const { if (host_.key_capture) host_.key_capture(on ? 1 : 0); }
  [[nodiscard]] bool world_camera(int& x, int& y) const { return host_.world_camera && host_.world_camera(&x, &y); }
  [[nodiscard]] bool world_self(FurnAvatar& a) const { a.struct_size = sizeof a; return host_.world_self && host_.world_self(&a); }
  [[nodiscard]] bool world_find(const std::string& name, bool prefix, FurnAvatar& a) const {
    a.struct_size = sizeof a;
    return host_.world_find && host_.world_find(name.c_str(), prefix ? 1 : 0, &a);
  }
  [[nodiscard]] std::vector<FurnAvatar> world_avatars() const {
    std::vector<FurnAvatar> v;
    if (!host_.world_list) return v;
    FurnAvatar a{};
    for (int i = 0;; ++i) {
      a.struct_size = sizeof a;
      if (!host_.world_list(i, &a)) break;
      v.push_back(a);
    }
    return v;
  }
  /// The local player's description / colour code as the client sent or received them ("" if not known yet).
  [[nodiscard]] std::string self_description() const { return host_.self_description ? host_.self_description() : ""; }
  [[nodiscard]] std::string self_colors() const { return host_.self_colors ? host_.self_colors() : ""; }
  [[nodiscard]] std::string world_create_line(std::uint32_t uid) const {
    const char* l = host_.world_create_line ? host_.world_create_line(uid) : nullptr;
    return l ? l : "";
  }
  /// The module's own folder (where module.ini and shipped data files live), UTF-8.
  /// 0 when the client's menu can't be extended (old host, or the hook isn't active).
  int menu_add(const std::string& label) const { return host_.menu_add ? host_.menu_add(label.c_str()) : 0; }
  void menu_remove(int id) const { if (host_.menu_remove && id > 0) host_.menu_remove(id); }
  void menu_check(int id, bool on) const { if (host_.menu_check && id > 0) host_.menu_check(id, on ? 1 : 0); }
  [[nodiscard]] const std::string& module_root() const noexcept { return root_; }
  [[nodiscard]] const FurnHost& host() const noexcept { return host_; }

 private:
  std::string root_;
  mutable std::set<std::string> commands_;
  FurnHost host_;  // copied (zero-extended if the host is older)
};

namespace detail {
template <typename T>
struct Thunks {
  static void* create(const FurnHost* host) noexcept {
    try {
      return new T(*host);
    } catch (...) {
      return nullptr;
    }
  }
  static void destroy(void* p) noexcept {
    try {
      delete static_cast<T*>(p);
    } catch (...) {
    }
  }
  static intptr_t on_event(void* p, const FurnEvent* ev) noexcept {
    auto* m = static_cast<Module*>(static_cast<T*>(p));
    try {
      switch (ev->type) {
        case FURN_EVENT_START: m->set_root(ev->text); m->on_start(); break;
        case FURN_EVENT_STOP: m->on_stop(); break;
        case FURN_EVENT_ENABLE: m->on_enable(true); break;
        case FURN_EVENT_DISABLE:
#ifdef _WIN32
          furn::ui::close_all();  // turning a module off closes its open windows
#endif
          m->on_enable(false);
          break;
        case FURN_EVENT_TICK: m->on_tick(static_cast<unsigned>(ev->value)); break;
        case FURN_EVENT_CONNECTED: m->on_connected(); break;
        case FURN_EVENT_DISCONNECTED: m->on_disconnected(); break;
        case FURN_EVENT_LOGGED_IN: m->on_logged_in(); break;
        case FURN_EVENT_CONFIGURE: m->on_configure(); break;
        case FURN_EVENT_PLAYER_INFO: m->on_player_info(); break;
        case FURN_EVENT_FAST_TICK: m->on_fast_tick(static_cast<unsigned>(ev->value)); break;
        case FURN_EVENT_KEY: return m->on_key(static_cast<unsigned>(ev->value & 0xFFFF), (ev->value >> 16) != 0) ? 1 : 0;
        case FURN_EVENT_MENU_COMMAND: m->on_menu_command(static_cast<int>(ev->value), ev->text ? ev->text : ""); break;
        case FURN_EVENT_PLAYER_MENU: m->on_player_menu(ev->text ? ev->text : ""); break;
        case FURN_EVENT_CHATBOX: return m->on_chatbox(ev->text ? ev->text : "") ? 1 : 0;
        default: m->on_event(*ev); break;
      }
    } catch (...) {
    }
    return 0;
  }
  static void on_inbound(void* p, const FurnLine* l) noexcept {
    try { static_cast<Module*>(static_cast<T*>(p))->on_inbound(*l); } catch (...) {}
  }
  static void on_outbound(void* p, const FurnLine* l) noexcept {
    try { static_cast<Module*>(static_cast<T*>(p))->on_outbound(*l); } catch (...) {}
  }
  static int on_command(void* p, int argc, const char* const* argv) noexcept {
    try {
      std::vector<std::string_view> v;
      for (int i = 0; i < argc; ++i) v.emplace_back(argv[i]);
      Module* m = static_cast<Module*>(static_cast<T*>(p));
      if (v.empty() || !m->owns_command(v[0])) return 0;  // modules only answer their own commands
      return m->on_command(v) ? 1 : 0;
    } catch (...) {
      return 0;
    }
  }
};
}  // namespace detail

template <typename T>
[[nodiscard]] const FurnModuleVTable* module_vtable() noexcept {
  static const FurnModuleVTable vt = {sizeof(FurnModuleVTable),   &detail::Thunks<T>::create,
                                      &detail::Thunks<T>::destroy, &detail::Thunks<T>::on_event,
                                      &detail::Thunks<T>::on_inbound, &detail::Thunks<T>::on_outbound,
                                      &detail::Thunks<T>::on_command};
  return &vt;
}

}  // namespace furn

#define FURN_DEFINE_MODULE(Type, NAME, VERSION, AUTHOR, DESC)                                         \
  extern "C" FURN_EXPORT const FurnModuleVTable* furn_module_entry(uint32_t host_api, FurnModuleInfo* info) { \
    if (host_api < FURN_MODULE_API_VERSION || !info) return nullptr;                                  \
    info->struct_size = sizeof(FurnModuleInfo);                                                       \
    info->name = NAME; info->version = VERSION; info->author = AUTHOR; info->description = DESC;      \
    return ::furn::module_vtable<Type>();                                                             \
  }
