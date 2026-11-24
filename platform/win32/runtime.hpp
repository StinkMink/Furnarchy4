#pragma once
// The in-process Furnarchy runtime: owns the pipelines, proxy, modules and hooks, and wires
// them to the Windows layer. Everything runs on the client's UI thread.
#include <windows.h>

#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "client_hooks.hpp"
#include "map_hide.hpp"
#include "render_toggle.hpp"
#include "script_engine.hpp"
#ifndef FURN_NO_CURSES
#include "curses_window.hpp"
#endif
#include "furn/character.hpp"
#include "furn/client_profile.hpp"
#include "furn/command_dispatcher.hpp"
#include "furn/desc_tags.hpp"
#include "furn/module_api.h"
#include "furn/module_registry.hpp"
#include "furn/net_proxy.hpp"
#include "furn/pipeline.hpp"
#include "furn/world.hpp"
#include "tray.hpp"

namespace furn::win {

class SkinWindow;

class Runtime {
 public:
  static Runtime& instance();
  ~Runtime();

  /// Initialises everything. Safe to call once, from the client's main thread.
  bool start(HMODULE self);

  // ---- services used by modules and commands --------------------------------------------
  void speak(const std::string& markup, bool is_error = false);
  void run_command(const std::string& command_line, bool noecho);
  void send_to_server(const std::string& line);
  void send_to_client(const std::string& line);
  [[nodiscard]] Line* current_line();
  [[nodiscard]] const ClientProfile& profile() const noexcept { return profile_; }
  [[nodiscard]] bool hooks_ok() const noexcept { return hooks_.chatbox_hooked(); }
  [[nodiscard]] const std::filesystem::path& root() const noexcept { return root_; }
  [[nodiscard]] ModuleRegistry& modules() noexcept { return *modules_; }
  [[nodiscard]] ScriptEngine* scripts() noexcept { return scripts_.get(); }

  // ---- description tags, identity, idle ----------------------------------------------------
  int desctag_register();
  void desctag_strip(int id, const std::string& prefix, const std::string& suffix);
  void desctag_set(int id, const std::string& text);
  void desc_set_base(const std::string& text);
  void desc_long_set(const std::string& text);
  void desctag_unregister(int id);
  [[nodiscard]] const std::string& player_name() const noexcept { return player_name_; }
  [[nodiscard]] std::uint32_t idle_ms() const;

  // ---- used by the skin (icon bar) ---------------------------------------------------------
  bool toggle_module(const std::string& folder);
  /// Makes the client notice lines we just injected (used after tray clicks, which never touch the client window).
  void nudge_client();
  /// Puts text into the chat input box (not sent). 1 = inserted, 0 = clipboard instead, -1 = failed.
  int insert_input(const std::string& text);
  void configure_module(const std::string& folder);
  /// Mouse wheel over the skin (called from the input hook). True if consumed.
  bool skin_wheel(int delta, POINT screen_pt);

  // ---- world, sound, fast tick, key capture ----------------------------------------------
  [[nodiscard]] const World& world() const noexcept { return world_; }
  [[nodiscard]] const std::string& self_description() const noexcept { return self_desc_; }
  [[nodiscard]] const std::string& self_colors() const noexcept { return self_colors_; }
  int play_sound(const std::string& sound_or_wav);
  void fast_tick(int on);
  void key_capture(int on);
  /// Input hook: a key message while capture is on. True if the message must be swallowed.
  bool on_key_message(UINT msg, WPARAM wp);
  [[nodiscard]] bool key_capturing() const noexcept { return key_capture_ > 0; }
  void on_fast_timer();

  void on_timer();
  /// Called by the chat-box hook: may modify or swallow `line`.
  const char* on_chatbox(const char* line);
  void on_player_menu(const char* name);

 private:
  Runtime() = default;
  void register_builtin_commands();
  void load_modules();
  bool run_command_chain(const std::string& command_line);
  void save_enabled();
  void after_injection();
  std::unique_ptr<ModuleInstance> create_module(const ModuleManifest& m, std::string& error);

  HMODULE self_ = nullptr;
  std::filesystem::path root_;
  Pipeline inbound_, outbound_;
  std::unique_ptr<NetProxy> proxy_;
  CommandDispatcher commands_;
  std::unique_ptr<ModuleRegistry> modules_;
  std::unique_ptr<ScriptEngine> scripts_;
  ClientProfile profile_;
  RenderToggle render_toggle_;
  MapHide map_hide_;
  ClientHooks hooks_;
  std::string prefix_ = "@";
  std::string chatbox_scratch_;
  bool in_chatbox_hook_ = false;
  DWORD last_tick_ = 0;
  bool started_ = false;
  character::LoginHandshake login_;
#ifndef FURN_NO_CURSES
  std::unique_ptr<CursesWindow> curses_;
#endif
  bool curses_requested_ = false;
  furn::win::TrayMinimizer tray_;
  DWORD speak_at_ = 0;
  bool speak_logged_ = true;
  int nudge_ticks_ = 0;       // timer ticks left to re-wake the client after a speak()
  bool tray_wanted_ = false;  // minimize_to_tray in launch.ini
  void load_command_line_character();
  void open_curses();
  void set_launch_flag(const std::string& key, bool on);
  DescTags desctags_;
  std::string player_name_;
  std::unique_ptr<SkinWindow> skin_;
  HHOOK input_hook_ = nullptr;
  World world_;
  std::string self_desc_, self_colors_;
  bool strict_modules_ = false;           // launch.ini strict_modules=1: only verified or approved modules load
  std::set<std::string> module_warned_;
  std::string login_secret_;  // the real password while scripts and modules see a masked line
  void note_self_info(const std::string& line, Line* cur);
  void request_self_look(std::uint32_t dt);
  int look_tries_ = 0, look_wait_ms_ = 0, look_pending_ms_ = 0;
  int fast_tick_ = 0, key_capture_ = 0;
  unsigned swallow_vk_ = 0;
  UINT_PTR fast_timer_ = 0;
  DWORD last_fast_ = 0;

  friend class NativeModule;
  std::vector<std::string> pending_speech_;  // speech queued while the chat object does not exist yet
};

}  // namespace furn::win
