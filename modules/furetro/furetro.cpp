// Furetro module: a small topmost window over the game that plays games - Snake, Tetris, Galaga, Missile Command, Doom,
// Wolfenstein 3D and any libretro core. Drag it by its top strip to move it, drag the lower-right corner to
// resize it. Commands: map [on|off|settings|size W H|opacity 30-100|game snake|tetris|galaga|missile|doom|wolf|retro|off|play|pause|new|scores]
// Games start paused; avatar movement is locked while one is being played, and the best five scores per game are kept.
#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "furn/module.hpp"
#include "furn/text.hpp"
#include "furn/world.hpp"
#include "game_skin.hpp"
#include "wolf.hpp"
#include "retro_browser.hpp"
#include "retro_cheats.hpp"
#include "retro_options.hpp"
#include "games.hpp"
#include "furn/ui_theme.hpp"
namespace games = mapview::games;
#include "doom.hpp"
namespace doom = mapview::doom;

namespace fs = std::filesystem;


namespace {
enum : int { S_SHOW = 501, S_W, S_H, S_OPAC, S_APPLY, S_CLOSE, S_GAME = 540, S_PLAY, S_NEW, S_SCORES, S_DIWAD = 552, S_DIWADB, S_DFILE, S_DFILEB, S_DSENS, S_DFPS, S_DWASD, S_WGAME = 560, S_WDIR, S_WDIRB, S_WWASD, S_RPICK = 575, S_RCUR, S_RCORES, S_RCORESB, S_RMUTE, S_RSYS, S_RSYSB, S_ROPT, S_RCTL, S_RCHEAT, S_VOL, S_VOLL, S_GEAR };
}
class MapOverlay;
static MapOverlay* g_mo = nullptr;
static LRESULT CALLBACK settings_proc(HWND, UINT, WPARAM, LPARAM);
namespace {
constexpr const char* kClass = "Furnarchy4MapOverlay";
LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
HINSTANCE this_instance() {
  HMODULE m = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCSTR>(&wnd_proc), &m);
  return m;
}
}  // namespace

class MapOverlay final : public furn::Module {
 public:
  explicit MapOverlay(const FurnHost& h) : Module(h) { g_mo = this; }
  ~MapOverlay() override { if (focus_hook_) UnhookWinEvent(focus_hook_); g_mo = nullptr; }

  void on_start() override {
    dir_ = fs::path(data_dir());
    register_command("furetro");
    register_command("map");  // the old name keeps working
    furn::ui::set_dir(data_dir());
    load_options();
    retro_ensure_folders();  // first run: create the cores, roms, BIOS and save folders and use them as the defaults
    { std::error_code ec; fs::create_directories(fs::path(module_dir()) / "doom", ec); fs::create_directories(wolf_data_dir(), ec); }  // where the Doom and Wolfenstein game files go
    load_scores();
  }
  void on_stop() override {
    pause_game();
    doom_.stop();
    retro_.stop();
    retro_browser_.close();
    retro_opts_win_.close();
    retro_ctl_win_.close();
    retro_cheats_win_.close();
    save_options();
    if (win_ && IsWindow(win_)) DestroyWindow(win_);
    win_ = nullptr;
  }
  void on_enable(bool e) override {
    enabled_ = e;
    if (!e) { pause_game(); hide(); }
    else raise_pending_ = true;  // turned on: the game window comes up above Furcadia
  }
  /// Raises the Furcadia window above the game window (typing in Furcadia: the game's keys are released while Furcadia is the upper one).
  void raise_client() {
    const HWND root = GetAncestor(static_cast<HWND>(client_window()), GA_ROOT);
    if (!root || !IsWindow(root) || IsIconic(root)) return;
    SetWindowPos(root, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  /// Raises the game window above the Furcadia window.
  void raise_game() {
    if (win_ && IsWindow(win_) && IsWindowVisible(win_)) SetWindowPos(win_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  /// True while the game window is the upper one: only then do the game's keys belong to the game. When Furcadia is raised over it
  /// (a click on Furcadia, Escape, Scroll Lock) every key types in Furcadia as usual.
  [[nodiscard]] bool game_front() const {
    const HWND root = GetAncestor(static_cast<HWND>(client_window()), GA_ROOT);
    return win_ && root && IsWindowVisible(win_) && z_above(win_, root);
  }
  void on_disconnected() override { pause_game(); hide(); }
  void on_tick(unsigned) override {
    if (!enabled_) return;
    update_window();
  }
  // ---- games ----
  // While a game is being played the avatar must not move: game keys are used, every other movement key is swallowed,
  // and any move the client still sends is dropped.
  bool on_key(unsigned vk, bool) override {
    if (enabled_ && (vk == VK_ESCAPE || vk == VK_SCROLL)) raise_client();  // Escape or Scroll Lock: Furcadia comes up over the game window (the key still does its usual job)
    if (!playing() || !game_front()) return false;
    if (game_ == 7) return mapview::retro::is_locked_key(vk, retro_prefs_.binds);  // the Libretro keys (arrows, Z X A S Q W E R, Enter, Backspace, F5/F8)
    if (game_ == 6) return mapview::wolf::is_locked_key(vk);  // Wolfenstein gets every key it can use; the game itself handles Esc (its menu)
    if (game_ == 5) {
      if (vk == VK_ESCAPE) { doom_.tap(doom::kEsc); return true; }  // Doom's menu: pauses the game, and the mouse is given back while it is open
      return doom::is_locked_key(vk);
    }
    const bool locked = (vk >= 0x60 && vk <= 0x69) || (vk >= 0x21 && vk <= 0x28) || vk == 0x0C || vk == 0x2D;
    if (!locked) return false;
    int k = -1;  // the Num key the press stands for (also what Num lock off produces)
    switch (vk) {
      case VK_NUMPAD4: case VK_LEFT: k = 4; break;
      case VK_NUMPAD6: case VK_RIGHT: k = 6; break;
      case VK_NUMPAD8: case VK_UP: k = 8; break;
      case VK_NUMPAD5: case VK_CLEAR: case VK_DOWN: k = 5; break;
      case VK_NUMPAD0: case VK_INSERT: k = 0; break;
      default: break;
    }
    if (k >= 0) game_key(k);
    return true;
  }
  void on_outbound(const FurnLine& line) override {
    if (!playing() || !line.text || line.origin != FURN_ORIGIN_WIRE) return;
    const std::string_view t = line.text;
    if (t.size() >= 2 && t.size() <= 4 && t[0] == 'm' && t.find_first_of("0123456789") != std::string_view::npos) hide_line();
  }
  [[nodiscard]] bool doom_playing() const { return game_ == 5 && playing(); }
  /// Scroll Lock (pressed once) is the way out of a game that has the mouse: it pauses and hands the mouse back.
  bool scroll_edge() {
    const bool d = (GetAsyncKeyState(VK_SCROLL) & 0x8000) != 0;
    const bool e = d && !scroll_prev_;
    scroll_prev_ = d;
    return e;
  }
  /// The part of the overlay the mouse may be locked into: the game picture without the drag strip, the size grip and a margin along the edges,
  /// so the title strip and the borders can always be reached (and the cursor never snaps away from them).
  [[nodiscard]] RECT grab_rect() const {
    RECT r{};
    if (win_) GetWindowRect(win_, &r);
    r.left += 8; r.right -= 8; r.top += 28; r.bottom -= 8;
    if (r.right <= r.left + 20 || r.bottom <= r.top + 20) { if (win_) GetWindowRect(win_, &r); }
    return r;
  }
  [[nodiscard]] bool in_game_area(POINT p) const {
    RECT r = grab_rect();
    return PtInRect(&r, p) != 0;
  }
  [[nodiscard]] bool cursor_over_overlay() const {
    RECT r;
    POINT p{};
    return win_ && GetWindowRect(win_, &r) && GetCursorPos(&p) && PtInRect(&r, p);
  }
  /// A click on the overlay: starts or pauses the small games. Doom and Wolfenstein only get "armed" by it (it takes the mouse); their
  /// clicks never pause, so shooting can't freeze the game - Scroll Lock, right-click or the Play button pause those.
  void overlay_click() {
    if (game_ == 5 || game_ == 6) {
      POINT p{};
      GetCursorPos(&p);
      if (moving_ || !in_game_area(p)) return;  // a click on the strip or a border (or the end of a drag) must not start or grab the game
      if (!playing()) { toggle_pause(); grab_armed_ = true; }
      else if (!grab_armed_) grab_armed_ = true;
      mlog(std::string("overlay_click: armed, playing=") + (playing() ? "1" : "0"));
      return;
    }
    if (!doom_grab_active()) toggle_pause();
  }
  /// Small capped diagnostic log (furetro.log next to the module) so a mouse problem can be traced.
  void mlog(const std::string& m) {
    static int lines = 0;
    if (lines++ > 400) return;
    std::ofstream f(fs::path(module_dir()) / "furetro.log", std::ios::app);
    f << GetTickCount() << " " << m << "\n";
  }
  /// Arms the mouse grab from the real button state, not only from window messages (which a topmost no-activate popup does not always get):
  /// a left click on the overlay's game area while a game that uses the mouse is running.
  void poll_arm() {
    const bool d = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool edge = d && !lbutton_prev_;
    lbutton_prev_ = d;
    if (!edge || grab_armed_ || moving_ || !cursor_over_overlay()) return;
    POINT p{};
    GetCursorPos(&p);
    if (!in_game_area(p)) return;  // the drag strip, the size grip and the borders are not clicks on the game
    grab_armed_ = true;
    mlog("armed by polled click");
  }
  void show_cursor_state(bool hidden) {
    if (hidden == cursor_hidden_) return;
    cursor_hidden_ = hidden;
    ShowCursor(hidden ? FALSE : TRUE);
  }
  [[nodiscard]] bool hide_cursor() const { return (game_ == 5 || game_ == 6) && playing() && grab_armed_; }
  /// Gives the mouse back (used before the settings window opens).
  void release_grab_for_ui() {
    if (game_ == 5 && doom_grabbed_) doom_autopause();
    else if (game_ == 6 && wolf_grabbed_) wolf_autopause();
  }
  [[nodiscard]] bool doom_grab_active() const { return doom_grabbed_ || wolf_grabbed_; }
  [[nodiscard]] bool playing() const { return game_ != 0 && !paused_ && !over_; }
  void set_playing_capture() {
    const bool want = playing();
    if (want != capturing_) { capturing_ = want; key_capture(want); }
  }
  void pause_game() { paused_ = true; set_playing_capture(); if (game_ == 5) doom_halt(); if (game_ == 6) wolf_halt(); if (game_ == 7) retro_.halt(); refresh_game_ui(); }
  [[nodiscard]] fs::path skins_root() const { return fs::path(module_dir()) / "skins"; }
  void load_skin() {
    if (game_ >= 1 && game_ <= 4) skin_.load(skins_root() / kKeys[game_]);
    else skin_.clear();
  }
  bool skin_command(const std::vector<std::string_view>& a) {
    const std::string what = a.size() > 2 ? furn::text::to_lower(a[2]) : "";
    if (what == "export") {
      int scale = 8;
      bool overwrite = false;
      for (std::size_t i = 3; i < a.size(); ++i) {
        const std::string t = furn::text::to_lower(a[i]);
        if (t == "overwrite") overwrite = true;
        else if (!t.empty() && t.find_first_not_of("0123456789") == std::string::npos) scale = std::clamp(std::atoi(t.c_str()), 1, 16);
      }
      const int n = mapview::skin::SkinSet::export_defaults(skins_root(), scale, overwrite);
      explain("Wrote " + std::to_string(n) + " template sprites at " + std::to_string(scale) + "x size to " + skins_root().string() + (overwrite ? " (existing files replaced)" : " (existing files are kept; add 'overwrite' to replace them)") + ". Edit them (or add your own with the same names: .tga with alpha, or .bmp with magenta as see-through), then @furetro skin reload.");
    } else if (what == "reload") {
      load_skin();
      explain("Game skin reloaded: " + std::to_string(skin_.count()) + " sprite(s) for this game.");
    } else {
      explain("@furetro skin export [1-16, default 8] [overwrite] | reload   - Game sprites live in " + skins_root().string() + "\\<game>\\<sprite>.tga|bmp (games: snake, tetris, galaga, missile). Any sprite you leave out keeps the built-in look.");
      explain("snake: head body food background | tetris: block1-block7 ghost background | galaga: ship enemy1 enemy2 enemy3 enemy_dive shot enemy_shot life background | missile: city battery ground crosshair blast background");
    }
    return true;
  }
  void set_game(int g) {  // 0 off, 1 snake, 2 tetris
    if (g == game_) return;
    if (game_ == 5) { doom_.stop(); doom_grab_mouse(false); }
    if (game_ == 6) { wolf_.stop(); wolf_grab_mouse(false); }
    if (game_ == 7) retro_.stop();
    game_ = g;
    load_skin();
    paused_ = true; over_ = false; acc_ms_ = 0;
    if (g == 1) snake_.reset();
    if (g == 2) tetris_.reset();
    if (g == 3) galaga_.reset();
    if (g == 4) missile_.reset();
    if (game_ != 5 || g != 5) { /* leaving Doom ends it */ }
    set_playing_capture();
    if (g) show_ = true;
    stop_or_start_timer();
    apply_alpha();
    if (win_) InvalidateRect(win_, nullptr, FALSE);
    refresh_game_ui();
  }
  void new_game() {
    if (!game_) return;
    reset_current();
    paused_ = true; over_ = false; acc_ms_ = 0;
    set_playing_capture();
    if (win_) InvalidateRect(win_, nullptr, FALSE);
    refresh_game_ui();
  }
  // ---- Doom ----
  // The engine (doomcore.dll, PureDOOM) runs inside this module. While playing it owns the mouse (hidden, held in the overlay);
  // Esc pauses it (or backs out of Doom's menu) and gives the mouse back.
  std::string module_dir() const {
    char b[MAX_PATH] = {};
    GetModuleFileNameA(this_instance(), b, MAX_PATH);
    return fs::path(b).parent_path().string();
  }
  [[nodiscard]] std::string doom_controls() const {
    return doom_wasd_
        ? "Doom controls (WASD): W/S walk forward/back, A/D strafe, Left/Right arrows turn, mouse looks and left-click fires, Ctrl fire, Space use, Shift run, 1-7 weapons, Tab map, F1-F10 as usual. Esc opens the menu (pauses and frees the mouse); click the overlay to freeze the game."
        : "Doom controls: Up/Down arrows move, Left/Right arrows turn, mouse looks and left-click fires, Ctrl fire, Space use, Shift run, comma/period strafe, 1-7 weapons, Tab map, F1-F10 as usual. Esc opens the menu (pauses and frees the mouse); click the overlay to freeze the game.";
  }
  /// Folders searched for Doom games: the module's own doom folder (made on first run) and the folder of the chosen IWAD.
  [[nodiscard]] std::vector<std::string> doom_dirs() const {
    std::vector<std::string> d{(fs::path(module_dir()) / "doom").string()};
    if (!doom_iwad_.empty()) { const auto parent = fs::path(doom_iwad_).parent_path(); if (!parent.empty()) d.push_back(parent.string()); }
    return d;
  }
  [[nodiscard]] std::string doom_list_text() const {
    const auto found = doom::scan_iwads(doom_dirs());
    if (found.empty()) return "No Doom games found. Put doom.wad, doom2.wad, tnt.wad, plutonia.wad, freedoom1.wad or freedoom2.wad (or the shareware doom1.wad) in " + (fs::path(module_dir()) / "doom").string() + ", or point at one: @furetro doom iwad C:\\path\\doom2.wad";
    std::string t = "Doom games found:";
    for (const auto& f : found) t += "\n  " + f.title + "  -  " + f.path;
    return t + "\nChoose one with @furetro doom iwad doom2 (a name from the list) or a full path.";
  }
  void doom_start() {
    std::error_code ec;
    std::string iwad = doom::resolve_iwad(doom_iwad_, doom_dirs());
    if (iwad.empty() && doom_iwad_.empty()) {  // nothing chosen: use the best game found in the doom folder
      const auto found = doom::scan_iwads(doom_dirs());
      if (!found.empty()) iwad = found.front().path;
    }
    if (iwad.empty()) {
      paused_ = true;
      explain(doom_iwad_.empty() ? doom_list_text() : "Doom game not found: " + doom_iwad_ + "\n" + doom_list_text());
      return;
    }
    std::vector<std::string> wads;
    for (std::string w : doom::split_wads(doom_file_)) {
      if (!fs::is_regular_file(w, ec)) { const auto in_doom = fs::path(module_dir()) / "doom" / w; if (fs::is_regular_file(in_doom, ec)) w = in_doom.string(); }
      if (!fs::is_regular_file(w, ec)) { paused_ = true; explain("The extra WAD was not found: " + w); return; }
      wads.push_back(w);
    }
    const auto save = (dir_ / "doom");
    fs::create_directories(save, ec);
    std::string err;
    if (!doom_.start(module_dir(), iwad, doom::join_wads(wads, '|'), save.string(), err)) { paused_ = true; explain("Doom: " + err); return; }
    doom_mouse_ready_ = false;
    const std::string title = doom::iwad_title(iwad);
    explain("Doom loaded" + (title.empty() ? std::string() : " (" + title + (wads.empty() ? std::string() : " + " + std::to_string(wads.size()) + " map pack" + (wads.size() > 1 ? "s" : "")) + ")") + ". " + doom_controls());
  }
  void doom_grab_mouse(bool on) {
    if (on == doom_grabbed_) return;
    doom_grabbed_ = on;
    doom_mouse_ready_ = false;
    mlog(std::string("doom grab ") + (on ? "on" : "off"));
    if (on && win_) {
      RECT r = grab_rect();
      ClipCursor(&r);
      show_cursor_state(true);
    } else { ClipCursor(nullptr); show_cursor_state(false); }
  }
  /// Freezes the game and gives the mouse back (also called when the overlay is switched off or the module stops).
  void doom_halt() {
    grab_armed_ = false;
    doom_.release_all();
    doom_.audio_off();
    doom_grab_mouse(false);
  }
  void doom_sync_pause() {
    if (paused_) { doom_halt(); return; }
    if (!doom_.loaded() || !doom_.running()) { doom_.stop(); doom_start(); if (paused_) return; }
    doom_.resync_buttons();
    doom_.resync_time();
    doom_grab_mouse(true);
  }
  void doom_autopause() {
    paused_ = true;
    set_playing_capture();
    doom_halt();
    refresh_game_ui();
    if (win_) InvalidateRect(win_, nullptr, FALSE);
  }
  void doom_tick() {
    if (!doom_.loaded()) return;
    if (playing()) {
      // alt-tabbing or clicking another window pauses, so keys and the mouse are never taken from other programs
      HWND fg = GetForegroundWindow();
      HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
      HWND mine = static_cast<HWND>(client_window());
      if ((root && root != GetAncestor(mine, GA_ROOT) && root != win_ && root != set_) || scroll_edge()) { doom_autopause(); return; }
      doom_.set_wasd(doom_wasd_);
      doom_.sync(true);
      apply_volume();
      doom_.set_audio(true);
      doom_.pump_audio();
      poll_arm();
      doom_grab_mouse(!doom_.menu_active() && root != set_ && grab_armed_ && !moving_);  // Doom's menu has no use for the mouse: it is given back while the menu is open
      if (win_ && doom_grabbed_) {
        RECT r = grab_rect();
        const POINT c{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
        POINT now{};
        GetCursorPos(&now);
        if (doom_mouse_ready_) doom_.mouse((now.x - c.x) * doom_sens_, 0);
        SetCursorPos(c.x, c.y);
        doom_mouse_ready_ = true;
      }
      if (!doom_.update()) {
        const std::string m = doom_.message();
        doom_.stop();
        paused_ = true;
        set_playing_capture();
        doom_halt();
        refresh_game_ui();
        explain("Doom ended." + (m.empty() ? std::string() : " (" + m.substr(m.size() > 160 ? m.size() - 160 : 0) + ")") + " Press Play to start again.");
        if (win_) InvalidateRect(win_, nullptr, FALSE);
        return;
      }
    }
    const DWORD now = GetTickCount();
    if (win_ && now - doom_last_draw_ >= static_cast<DWORD>(1000 / std::max(1, doom_fps_))) { doom_last_draw_ = now; InvalidateRect(win_, nullptr, FALSE); }
  }
  // ---- Wolfenstein 3D ----
  // The engine (wolfcore.dll, Wolf4SDL) runs on its own thread with no window; its picture is shown here and the keyboard and mouse
  // are handed to it. You supply the game files (the shareware episode's are free).
  [[nodiscard]] std::string wolf_data_dir() const { return wolf_dir_.empty() ? (fs::path(module_dir()) / "wolf").string() : wolf_dir_; }
  [[nodiscard]] std::string wolf_controls() const {
    return wolf_wasd_
        ? "Wolfenstein controls (WASD): W/S walk, A/D strafe, Q/E or the mouse turn, left-click or Ctrl fires, Space opens doors, Shift runs, 1-4 weapons, Esc opens the menu (frees the mouse); Scroll Lock or right-click pauses and frees the mouse."
        : "Wolfenstein controls: arrow keys walk and turn, Alt+Left/Right strafe, mouse turns and left-click fires, Ctrl fires, Space opens doors, Shift runs, 1-4 weapons, Esc opens the menu (frees the mouse); Scroll Lock or right-click pauses and frees the mouse.";
  }
  [[nodiscard]] std::string wolf_list_text() const {
    const auto have = mapview::wolf::installed_games(wolf_data_dir());
    if (have.empty()) return "No Wolfenstein 3D or Spear of Destiny files found in " + wolf_data_dir() + ". Put the game's data files there (VSWAP, MAPHEAD, GAMEMAPS, VGAGRAPH, VGAHEAD, VGADICT, AUDIOHED, AUDIOT with the extension .WL6, .WL1, .WL3, .SOD, .SDM, .SD2 or .SD3) or point to another folder: @furetro wolf dir C:\\path\\to\\files. The shareware episode's files are free; the games are not included.";
    std::string t = "Wolfenstein games found in " + wolf_data_dir() + ":";
    for (const auto* g : have) t += std::string("\n  ") + g->id + "  -  " + g->title;
    return t + "\nChoose one with @furetro wolf game NAME (or auto).";
  }
  void wolf_start() {
    const std::string d = wolf_data_dir();
    const auto have = mapview::wolf::installed_games(d);
    const mapview::wolf::Game* pick = nullptr;
    if (!wolf_game_.empty()) {
      pick = mapview::wolf::find_game(wolf_game_);
      if (!pick || !mapview::wolf::has_game_files(d, *pick)) { paused_ = true; explain("The chosen game (" + wolf_game_ + ") has no files in " + d + ".\n" + wolf_list_text()); return; }
    } else if (!have.empty()) pick = have.front();
    if (!pick) { paused_ = true; explain(wolf_list_text()); return; }
    std::string err;
    if (!wolf_.start(module_dir(), d, pick->game, pick->mission, err)) { paused_ = true; explain("Wolfenstein 3D: " + err); return; }
    wolf_mouse_ready_ = false;
    explain(std::string(pick->title) + " loaded. " + wolf_controls());
  }
  void wolf_grab_mouse(bool on) {
    if (on == wolf_grabbed_) return;
    wolf_grabbed_ = on;
    wolf_mouse_ready_ = false;
    mlog(std::string("wolf grab ") + (on ? "on" : "off"));
    if (on && win_) {
      RECT r = grab_rect();
      ClipCursor(&r);
      show_cursor_state(true);
    } else { ClipCursor(nullptr); show_cursor_state(false); }
  }
  void wolf_halt() {
    grab_armed_ = false;
    wolf_.release_all();
    wolf_.set_paused(true);
    wolf_grab_mouse(false);
  }
  void wolf_sync_pause() {
    if (paused_) { wolf_halt(); return; }
    if (!wolf_.running()) { wolf_.stop(); wolf_start(); if (paused_) return; }
    wolf_.set_paused(false);
  }
  void wolf_autopause() {
    paused_ = true;
    set_playing_capture();
    wolf_halt();
    refresh_game_ui();
    if (win_) InvalidateRect(win_, nullptr, FALSE);
  }
  void wolf_tick() {
    if (!wolf_.loaded()) return;
    if (playing()) {
      HWND fg = GetForegroundWindow();
      HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
      HWND mine = static_cast<HWND>(client_window());
      if ((root && root != GetAncestor(mine, GA_ROOT) && root != win_ && root != set_) || scroll_edge()) { wolf_autopause(); return; }
      wolf_.sync(true, wolf_wasd_);
      poll_arm();
      if (!wolf_.wants_mouse() && grab_armed_ && !wolf_logged_menu_) { wolf_logged_menu_ = true; mlog("wolf: game does not want the mouse (menu/pause)"); }
      if (wolf_.wants_mouse()) wolf_logged_menu_ = false;
      wolf_grab_mouse(wolf_.wants_mouse() && root != set_ && grab_armed_ && !moving_);  // the menu, pauses and the intermissions have no use for the mouse
      if (win_ && wolf_grabbed_) {
        RECT r = grab_rect();
        const POINT c{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
        POINT now{};
        GetCursorPos(&now);
        if (wolf_mouse_ready_) {
          const int v = (now.x - c.x) * wolf_sens_ + wolf_rem_x_;
          wolf_rem_x_ = v % 8;
          wolf_.mouse(v / 8, 0);
        }
        SetCursorPos(c.x, c.y);
        wolf_mouse_ready_ = true;
      }
      if (wolf_.ended()) {
        const std::string m = wolf_.message();
        wolf_.stop();
        paused_ = true;
        set_playing_capture();
        wolf_halt();
        refresh_game_ui();
        explain("Wolfenstein 3D ended." + (m.empty() ? std::string() : " (" + m.substr(0, 160) + ")") + " Press Play to start again.");
        if (win_) InvalidateRect(win_, nullptr, FALSE);
        return;
      }
    }
    const DWORD now = GetTickCount();
    if (win_ && now - wolf_last_draw_ >= 28) { wolf_last_draw_ = now; InvalidateRect(win_, nullptr, FALSE); }
  }
  // ---- Libretro ----
  // Any libretro core (32-bit *_libretro.dll, you supply them) plays any game it supports; the game picker is its own resizable window.
  [[nodiscard]] std::string retro_cores_dir() const { return retro_prefs_.cores_dir.empty() ? (fs::path(module_dir()) / "cores").string() : retro_prefs_.cores_dir; }
  [[nodiscard]] static std::string retro_controls() {
    return "Libretro controls: arrows = d-pad, Z/X = B/A, A/S = Y/X, Q/W = L/R, E/R = L2/R2, Enter = Start, Backspace = Select, F5 saves a state, F8 loads it, Scroll Lock pauses. An Xbox-style gamepad works too.";
  }
  [[nodiscard]] fs::path retro_base() const { return fs::path(module_dir()) / "retro"; }
  [[nodiscard]] std::string retro_system_dir() const { return retro_prefs_.system_dir.empty() ? (retro_base() / "system").string() : mapview::retro::system_root(retro_prefs_.system_dir); }
  [[nodiscard]] std::string retro_saves_dir() const { return (retro_base() / "saves").string(); }
  /// Where firmware may be lying around: the cores folder, the games folder, the game's own folder and its parent.
  [[nodiscard]] std::vector<std::string> retro_firmware_dirs() const {
    std::vector<std::string> d{retro_cores_dir(), retro_prefs_.roms_dir, mapview::retro::dir_of(retro_prefs_.rom), mapview::retro::dir_of(mapview::retro::dir_of(retro_prefs_.rom)), (fs::path(module_dir()) / "cores").string()};
    return d;
  }
  void retro_open_options() {
    retro_opts_win_.open(&retro_, [this] { if (!retro_prefs_.rom.empty()) retro_launch(retro_prefs_.rom); });
  }
  void retro_set_db_paths() {
    retro_prefs_.sections_file = (retro_base() / "sections.ini").string();
    retro_prefs_.thumbs_dir = (retro_base() / "thumbs").string();
    retro_prefs_.db_dir = (retro_base() / "db").string();
    retro_prefs_.names_file = (retro_base() / "names.cache").string();
  }
  /// The running (or last chosen) game as the cheat code needs to know it: console, database name, where cheats are kept.
  [[nodiscard]] mapview::retro::CheatGame retro_cheat_game(bool& online) {
    namespace mr = mapview::retro;
    retro_set_db_paths();
    mr::CheatGame g;
    g.rom = retro_prefs_.rom;
    mr::Sections set;
    { std::ifstream f(retro_prefs_.sections_file); set = mr::sections_parse(std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>())); }
    online = set.online;
    const std::string sys = mr::section_of(set, g.rom, mr::detect_game(g.rom).sys);
    if (const mr::SystemDb* d = mr::system_db(sys)) g.db = d->db;
    const auto names = mr::names_load(retro_prefs_.names_file);
    auto it = names.find(mr::names_key(g.rom));
    if (it != names.end()) g.clean = it->second;
    g.title = mr::pretty_title(mr::clean_title(g.clean.empty() ? mr::stem_of(g.rom) : g.clean));
    g.cheats_dir = (retro_base() / "cheats").string();
    g.system_dir = retro_system_dir();
    if (mr::is_ps2(g)) {  // PCSX2 names a game's cheat file after the CRC of its boot ELF
      const std::string data = mr::disc_data_file(g.rom);
      if (!data.empty()) { const auto b = mr::disc_boot(data, true); g.serial = b.serial; if (b.crc_ok) { char hx[16]; std::snprintf(hx, sizeof hx, "%08X", b.elf_crc); g.crc = hx; } }
      if (g.crc.empty()) {  // compressed image (.chd...): PCSX2 printed the CRC in retro.log the last time the game ran
        std::ifstream lg((fs::path(g.system_dir).parent_path() / "retro.log").string(), std::ios::binary);
        if (lg) {
          lg.seekg(0, std::ios::end);
          const std::streamoff sz = lg.tellg();
          lg.seekg(sz > (6 << 20) ? sz - (6 << 20) : 0);
          const std::string txt((std::istreambuf_iterator<char>(lg)), std::istreambuf_iterator<char>());
          std::string ser, crc;
          if (mr::ps2_ids_from_log(txt, g.rom, ser, crc)) { g.crc = crc; if (g.serial.empty()) g.serial = ser; g.ids_from_log = true; }
        }
      }
    }
    return g;
  }
  void retro_apply_cheats(const std::vector<mapview::retro::Cheat>& v) {
    bool online = true;
    if (mapview::retro::is_ps2(retro_cheat_game(online))) return;  // PlayStation 2 cheats are .pnach files that PCSX2 reads itself when the game starts
    std::vector<std::pair<std::string, bool>> codes;
    for (const auto& c : v) codes.emplace_back(c.code, c.enabled);
    retro_.set_cheats(codes);
  }
  void retro_open_cheats() {
    if (retro_prefs_.rom.empty()) { explain("Libretro: choose a game first (Choose game...), then open its cheats."); return; }
    bool online = true;
    const auto g = retro_cheat_game(online);
    retro_cheats_win_.open(g, online, [this](const std::vector<mapview::retro::Cheat>& v) { retro_apply_cheats(v); }, retro_cheat_dir_,
                           [this](const std::string& d) { retro_cheat_dir_ = d; save_options(); }, retro_pnach_dir_,
                           [this](const std::string& d) { retro_pnach_dir_ = d; save_options(); });
  }
  void retro_open_controls() {
    retro_ctl_win_.open(&retro_prefs_.binds, &retro_, [this] { retro_.set_binds(retro_prefs_.binds); save_options(); });
  }
  /// The hidden 64-bit helper (modules\furetro\furetro-helper64.exe), when installed, lets 64-bit libretro cores run.
  void retro_init_helper() {
    const std::string p = (fs::path(module_dir()) / "furetro-helper64.exe").string();
    std::error_code ec;
    const bool have = fs::exists(p, ec);
    mapview::retro::helper_path() = have ? p : std::string();
    mapview::retro::x64_cores_enabled() = have;
  }
  /// Every folder the Libretro game needs, created up front and used as the defaults, even when empty: cores, roms (games), BIOS/firmware, saves, options...
  void retro_ensure_folders() {
    std::error_code ec;
    if (retro_prefs_.cores_dir.empty()) retro_prefs_.cores_dir = retro_cores_dir();
    if (retro_prefs_.roms_dir.empty()) retro_prefs_.roms_dir = (fs::path(module_dir()) / "roms").string();
    fs::create_directories(retro_prefs_.cores_dir, ec);
    fs::create_directories(retro_prefs_.roms_dir, ec);
    fs::create_directories(retro_system_dir(), ec);
    for (const char* sub : {"saves", "options", "cheats", "thumbs", "db"}) fs::create_directories(retro_base() / sub, ec);
  }
  void retro_open_browser() {
    retro_init_helper();
    retro_ensure_folders();
    if (game_ == 7 && playing()) pause_game();
    retro_cores_.set_cache_file((retro_base() / "cores.cache").string());
    retro_set_db_paths();
    retro_prefs_.roots.clear();
    {
      fs::path d = fs::path(module_dir());
      for (int i = 0; i < 4 && !d.empty(); ++i, d = d.parent_path()) retro_prefs_.roots.push_back(d.string());
      for (const char* ev : {"USERPROFILE", "OneDrive"}) if (const char* v = std::getenv(ev)) for (const char* sub : {"Documents", "Downloads", "Desktop", ""}) retro_prefs_.roots.push_back((fs::path(v) / sub).string());
      for (const char* abs : {"C:\\RetroArch", "C:\\Emulators", "C:\\Games", "D:\\Games", "D:\\Emulators"}) retro_prefs_.roots.push_back(abs);
    }
    retro_browser_.open(nullptr, &retro_prefs_, &retro_cores_, [this] { save_options(); refresh_game_ui(); },
                        [this](const std::string& rom, const std::string&) { retro_launch(rom); });
  }
  void retro_launch(const std::string& rom) {
    retro_prefs_.rom = rom;
    if (game_ != 7) set_game(7);
    retro_.stop();
    paused_ = false; over_ = false;
    last_tick_ = GetTickCount();
    retro_sync_pause();
    set_playing_capture();
    save_options();
    refresh_game_ui();
    if (win_) InvalidateRect(win_, nullptr, FALSE);
  }
  void retro_start() {
    retro_init_helper();
    if (retro_prefs_.rom.empty()) { paused_ = true; explain("Libretro: no game chosen yet - opening the game picker."); retro_open_browser(); return; }
    if (retro_prefs_.cores_dir.empty()) retro_prefs_.cores_dir = retro_cores_dir();
    retro_cores_.set_cache_file((retro_base() / "cores.cache").string());
    retro_cores_.scan(retro_prefs_.cores_dir);
    const mapview::retro::CoreInfo* c = retro_cores_.pick(retro_prefs_.rom, retro_prefs_.core);
    if (!c) {
      paused_ = true;
      explain("Libretro: no core in " + retro_prefs_.cores_dir + " fits this game: " + retro_cores_.describe_none(retro_prefs_.rom) + ". Put a matching *_libretro.dll there (32-bit, or 64-bit with furetro-helper64.exe) (Choose game... shows what you have).");
      return;
    }
    std::string err;
    retro_.set_binds(retro_prefs_.binds);
    if (!retro_.start(c->file, retro_prefs_.rom, retro_system_dir(), retro_saves_dir(), (retro_base() / "options").string(), retro_firmware_dirs(), err)) { paused_ = true; explain("Libretro: " + err); retro_opts_win_.refresh(); return; }
    explain("Libretro: " + mapview::retro::pretty_title(mapview::retro::stem_of(retro_prefs_.rom)) + " is running on " + c->name + ". Saves go to " + retro_saves_dir() + " (@furetro retro saves checks them). " + retro_controls());
    apply_volume();
    retro_opts_win_.refresh();
    retro_ctl_win_.refresh();
    {  // cheats the user switched on for this game earlier
      bool online = true;
      const auto cg = retro_cheat_game(online);
      const auto cheats = mapview::retro::load_game_cheats(cg);
      int on = 0;
      for (const auto& c : cheats) if (c.enabled) ++on;
      if (on > 0 && mapview::retro::is_ps2(cg) && retro_.running()) {  // PCSX2: .pnach files, read by the core itself once its cheats option is on
        const auto opts = retro_.options();  // a copy: set_option replaces the list
        for (const auto& o : opts) {
          if (mapview::retro::lower(o.key).find("cheat") == std::string::npos || o.cur == "enabled" || o.cur == "true" || o.cur == "On" || o.cur == "on") continue;
          for (const char* want : {"enabled", "true", "On", "on"}) {
            if (std::find(o.values.begin(), o.values.end(), want) == o.values.end()) continue;
            retro_.set_option(o.key, want, true);
            retro_.reset();  // the core reads its cheat files when the game boots
            explain("Libretro: switched PCSX2's cheat option on and restarted the game so the " + std::to_string(on) + " .pnach cheat file(s) load.");
            break;
          }
          break;
        }
      } else if (on > 0 && retro_.running()) { retro_apply_cheats(cheats); explain("Libretro: " + std::to_string(on) + " cheat(s) switched on for this game (Cheats... changes them)."); }
    }
    if (const std::string note = retro_.take_note(); !note.empty()) explain("Libretro: " + note);
  }
  void retro_sync_pause() {
    if (paused_) { retro_.halt(); return; }
    if (!retro_.running()) { retro_.stop(); retro_start(); if (paused_) return; }
  }
  void retro_autopause() {
    paused_ = true;
    set_playing_capture();
    retro_.halt();
    refresh_game_ui();
    if (win_) InvalidateRect(win_, nullptr, FALSE);
  }
  void retro_tick(int dt) {
    if (retro_.running() && playing()) {
      HWND fg = GetForegroundWindow();
      HWND root = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
      HWND mine = static_cast<HWND>(client_window());
      if ((root && root != GetAncestor(mine, GA_ROOT) && root != win_ && root != set_) || scroll_edge()) { retro_autopause(); return; }
      const bool f5 = (GetAsyncKeyState(VK_F5) & 0x8000) != 0, f8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
      if (f5 && !retro_f5_) explain("Libretro: " + retro_.save_state());
      if (f8 && !retro_f8_) explain("Libretro: " + retro_.load_state());
      retro_f5_ = f5; retro_f8_ = f8;
      retro_.tick(dt, root != set_, retro_prefs_.mute);
      if (retro_.shutdown_requested()) { retro_.stop(); paused_ = true; set_playing_capture(); refresh_game_ui(); explain("Libretro: the game closed itself. Press Play to start it again."); }
      if (win_) InvalidateRect(win_, nullptr, FALSE);
    }
  }
  // Top-right frame counter: emulated frames per second for Libretro (with a ">>" while Turbo is held), repaint rate for the others.
  void draw_fps(HDC dc, int w) {
    const DWORD now = GetTickCount();
    if (!fps_stamp_) fps_stamp_ = now;
    ++fps_paints_;
    if (now - fps_stamp_ >= 500) { fps_paint_rate_ = fps_paints_ * 1000.0 / (now - fps_stamp_); fps_paints_ = 0; fps_stamp_ = now; }
    const bool lib = game_ == 7 && retro_.running();
    const double v = lib ? retro_.measured_fps() : fps_paint_rate_;
    char buf[32];
    std::snprintf(buf, sizeof buf, "%s%.0f FPS", lib && retro_.turbo() ? ">> " : "", v);
    HGDIOBJ of = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SIZE sz{};
    GetTextExtentPoint32A(dc, buf, static_cast<int>(std::strlen(buf)), &sz);
    RECT t{w - sz.cx - 8, 3, w - 3, 3 + sz.cy};
    SetTextColor(dc, RGB(0, 0, 0));
    RECT sh = t; OffsetRect(&sh, 1, 1);
    DrawTextA(dc, buf, -1, &sh, DT_RIGHT | DT_NOPREFIX | DT_SINGLELINE);
    SetTextColor(dc, RGB(255, 255, 80));
    DrawTextA(dc, buf, -1, &t, DT_RIGHT | DT_NOPREFIX | DT_SINGLELINE);
    SelectObject(dc, of);
  }
  void draw_retro(HDC dc, const RECT& r) {
    if (retro_.running() && retro_.draw(dc, r)) return;
    const char* msg = "Furetro: no game running\nPress Play, or Choose game... in the settings\n(@furetro retro)";
    RECT t = r;
    DrawTextA(dc, msg, -1, &t, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
  }
  bool retro_command(const std::vector<std::string_view>& a) {
    // @furetro retro [pick|rom PATH|roms PATH|cores PATH|mute on|off|reset|stop]   (also @furetro game retro)
    const std::size_t at = a.size() > 1 && furn::text::to_lower(a[1]) == "game" ? 2 : 1;
    const std::string what = a.size() > at + 1 ? furn::text::to_lower(a[at + 1]) : "";
    std::string val;
    for (std::size_t i = at + 2; i < a.size(); ++i) { if (!val.empty()) val += ' '; val += std::string(a[i]); }
    if (what.empty() || what == "on") {
      set_game(7);
      explain("Libretro: paused. Press Play (or click the overlay) to start, or @furetro retro pick to choose a game. " + retro_controls());
      explain("  cores: " + retro_cores_dir() + "   games: " + (retro_prefs_.roms_dir.empty() ? std::string("(not chosen)") : retro_prefs_.roms_dir) + "   current: " + (retro_prefs_.rom.empty() ? std::string("(none)") : retro_prefs_.rom));
      return true;
    }
    if (what == "pick" || what == "games" || what == "browse") { if (game_ != 7) set_game(7); retro_open_browser(); return true; }
    if (what == "rom" && !val.empty()) { retro_launch(val); return true; }
    if (what == "roms" && !val.empty()) { retro_prefs_.roms_dir = val; save_options(); explain("Libretro games folder: " + val); return true; }
    if (what == "cores" && !val.empty()) { retro_prefs_.cores_dir = val; save_options(); refresh_game_ui(); explain("Libretro cores folder: " + val); return true; }
    if (what == "mute") { retro_prefs_.mute = val == "on" || val == "1" || val == "yes"; save_options(); refresh_game_ui(); explain(retro_prefs_.mute ? "Libretro sound muted." : "Libretro sound on."); return true; }
    if (what == "options" || what == "option") { retro_open_options(); return true; }
    if (what == "controls" || what == "keys" || what == "remap") { retro_open_controls(); return true; }
    if (what == "cheats" || what == "cheat") { retro_open_cheats(); return true; }
    if (what == "system" && !val.empty()) { retro_prefs_.system_dir = val; save_options(); refresh_game_ui(); explain("Libretro BIOS/firmware folder: " + val + " (cores look for firmware here; known firmware files found in your cores and games folders are copied into it when a game starts)."); return true; }
    if (what == "saves" || what == "save") {
      const std::string r = retro_.running() ? retro_.save_now() : std::string("no game is running");
      explain("Libretro saves folder: " + retro_saves_dir() + "\nWrite now: " + r + "\nFiles for this game:\n" + (retro_.running() ? retro_.save_listing() : std::string("  (start the game to check)\n")) + "Details of what the core was given and wrote: " + (retro_base() / "retro.log").string());
      return true;
    }
    if (what == "reset") { retro_.reset(); explain("Libretro: game reset."); return true; }
    if (what == "stop") { retro_.stop(); paused_ = true; set_playing_capture(); refresh_game_ui(); explain("Libretro stopped."); if (win_) InvalidateRect(win_, nullptr, FALSE); return true; }
    explain("@furetro retro [pick | options | controls | saves | rom PATH | roms PATH | cores PATH | system PATH | mute on|off | reset | stop]");
    return true;
  }
  void draw_wolf(HDC dc, const RECT& r) {
    if (wolf_.loaded() && wolf_.draw(dc, r)) return;
    const char* msg = "Wolfenstein 3D is not running\nPress Play (or click) to start\n@furetro wolf dir C:\\path (game files)";
    RECT t = r;
    DrawTextA(dc, msg, -1, &t, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
  }
  bool wolf_command(const std::vector<std::string_view>& a) {
    const std::string what = a.size() > 2 ? furn::text::to_lower(a[2]) : "";
    std::string val;
    for (std::size_t i = 3; i < a.size(); ++i) { if (i > 3) val += ' '; val += std::string(a[i]); }
    if (what == "list" || what == "games") { explain(wolf_list_text()); return true; }
    if (what == "game") {
      if (val.empty() || val == "auto") { wolf_game_.clear(); }
      else if (const auto* g = mapview::wolf::find_game(val)) wolf_game_ = g->id;
      else { explain("Unknown game: " + val + ". Choose auto, wl6, sod, sd2, sd3, sd1, wl3, wl1 or sdm (@furetro wolf list shows what is installed)."); return true; }
      save_options(); refresh_game_ui();
      explain(wolf_game_.empty() ? "Wolfenstein: the game is chosen automatically from the files in the folder." : std::string("Wolfenstein game: ") + mapview::wolf::find_game(wolf_game_)->title + ". It applies the next time it starts (New game).");
      return true;
    }
    if (what == "dir" && !val.empty()) { wolf_dir_ = val; save_options(); explain("Wolfenstein 3D game files folder: " + wolf_dir_ + " (applies the next time it starts)."); return true; }
    if (what == "mouse" || what == "sensitivity") { wolf_sens_ = std::clamp(std::atoi(val.c_str()), 1, 100); save_options(); explain("Wolfenstein mouse speed " + std::to_string(wolf_sens_) + " (1-100, default 8). Applies immediately."); return true; }
    if (what == "wasd") { wolf_wasd_ = val == "on" || val == "1" || val == "yes"; wolf_.release_all(); save_options(); explain(wolf_controls()); return true; }
    if (what == "stop") { wolf_.stop(); wolf_grab_mouse(false); paused_ = true; set_playing_capture(); refresh_game_ui(); explain("Wolfenstein 3D stopped."); if (win_) InvalidateRect(win_, nullptr, FALSE); return true; }
    if (what.empty() || what == "on") {
      set_game(6);
      explain("Wolfenstein 3D: paused. Click the overlay (or @furetro game play) to start. Game files: " + wolf_data_dir() + (wolf_game_.empty() ? "" : "   game: " + wolf_game_));
      return true;
    }
    explain("@furetro wolf dir PATH | mouse N | wasd on/off | stop   (starts with @furetro game wolf)");
    return true;
  }
  void draw_doom(HDC dc, const RECT& r) {
    if (doom_.loaded() && doom_.draw(dc, r)) return;
    const char* msg = "Doom is not running\nPress Play (or click) to start\n@furetro doom iwad / wad";
    RECT t = r;
    DrawTextA(dc, msg, -1, &t, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
  }
  void reset_current() {
    switch (game_) { case 1: snake_.reset(); break; case 2: tetris_.reset(); break; case 3: galaga_.reset(); break; case 4: missile_.reset(); break; case 5: doom_.stop(); doom_grab_mouse(false); break; case 6: wolf_.stop(); wolf_grab_mouse(false); break; case 7: retro_.stop(); break; default: break; }
  }
  void toggle_pause() {
    if (!game_) return;
    if (over_) { new_game(); paused_ = false; }
    else paused_ = !paused_;
    last_tick_ = GetTickCount();
    if (game_ == 5) doom_sync_pause();
    if (game_ == 6) wolf_sync_pause();
    if (game_ == 7) retro_sync_pause();
    set_playing_capture();
    if (win_) InvalidateRect(win_, nullptr, FALSE);
    refresh_game_ui();
  }
  void game_key(int k) {
    if (game_ == 1) {
      if (k == 4) snake_.turn(games::Dir::Left);
      else if (k == 6) snake_.turn(games::Dir::Right);
      else if (k == 8) snake_.turn(games::Dir::Up);
      else if (k == 5) snake_.turn(games::Dir::Down);
    } else if (game_ == 2) {
      if (k == 4) tetris_.left();
      else if (k == 6) tetris_.right();
      else if (k == 5) tetris_.soft_drop();
      else if (k == 8) tetris_.hard_drop();
      else if (k == 0) tetris_.rotate();
      if (tetris_.over()) end_game();
    } else if (game_ == 3) {
      if (k == 4) galaga_.move(-1);
      else if (k == 6) galaga_.move(1);
      else if (k == 5) galaga_.move(0);
      else if (k == 0 || k == 8) galaga_.fire();
    } else if (game_ == 4) {
      if (k == 4) missile_.cursor(-1, 0);
      else if (k == 6) missile_.cursor(1, 0);
      else if (k == 8) missile_.cursor(0, -1);
      else if (k == 5) missile_.cursor(0, 1);
      else if (k == 0) missile_.fire();
    }
    if (win_) InvalidateRect(win_, nullptr, FALSE);
  }
  /// While the Furcadia client has focus, the game window is kept directly above it (so it is seen over the client), and below nothing but our own windows.
  /// True when `a` is higher in the z-order than `b` (both top-level).
  static bool z_above(HWND a, HWND b) {
    for (HWND w = a; w; w = GetWindow(w, GW_HWNDNEXT)) if (w == b) return true;
    return false;
  }
  /// Furcadia gets focus from another program (an event, not a timer): the game window comes back up above it, once.
  void on_client_focus() {
    const HWND root = GetAncestor(static_cast<HWND>(client_window()), GA_ROOT);
    if (!win_ || !root || IsIconic(root)) return;
    const HWND fg = GetForegroundWindow();
    if (fg && GetAncestor(fg, GA_ROOT) == root) raise_game();
  }
  /// A click on a visible part of Furcadia while it already had focus: Furcadia comes up over the game window. (A click that is what
  /// gave Furcadia focus is not this; that one brings the game window back, see on_client_focus.)
  void poll_client_click() {
    const HWND root = GetAncestor(static_cast<HWND>(client_window()), GA_ROOT);
    const HWND fg = GetForegroundWindow();
    const bool fgc = root && fg && GetAncestor(fg, GA_ROOT) == root;
    const bool d = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    const bool edge = d && !click_prev_;
    click_prev_ = d;
    const bool was = fg_client_prev_;
    fg_client_prev_ = fgc;
    if (!edge || !was || !fgc || !win_ || !IsWindowVisible(win_)) return;
    POINT p{};
    GetCursorPos(&p);
    const HWND h = WindowFromPoint(p);
    if (h && GetAncestor(h, GA_ROOT) == root) raise_client();
  }
  bool click_prev_ = false, fg_client_prev_ = false, raise_pending_ = false;
  /// A click on the game window: Furcadia comes to the front, whatever was covering them both.
  void bring_forward() {
    const HWND root = GetAncestor(static_cast<HWND>(client_window()), GA_ROOT);
    if (!root || !IsWindow(root)) return;
    if (IsIconic(root)) ShowWindow(root, SW_RESTORE);
    SetForegroundWindow(root);  // allowed: this click is input to this process
    // do not depend on that having worked: bring Furcadia up, then the game window over it
    SetWindowPos(root, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (win_) SetWindowPos(win_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  int z_logged_ = 0;
  static void CALLBACK focus_event(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) { if (g_mo) g_mo->on_client_focus(); }
  HWINEVENTHOOK focus_hook_ = nullptr;
  void ensure_focus_hook() { if (!focus_hook_) focus_hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, focus_event, 0, 0, WINEVENT_OUTOFCONTEXT); }
  void game_tick() {
    poll_client_click();
    const DWORD now = GetTickCount();
    const int dt = static_cast<int>(std::min<DWORD>(now - last_tick_, 100));
    last_tick_ = now;
    if (game_ == 5) { doom_tick(); return; }
    if (game_ == 6) { wolf_tick(); return; }
    if (game_ == 7) { retro_tick(dt); return; }
    if (!playing()) return;
    acc_ms_ += dt;
    for (int i = 0; i < 5 && playing(); ++i) {
      const int iv = game_ == 1 ? snake_.interval_ms() : game_ == 2 ? tetris_.interval_ms() : 40;
      if (acc_ms_ < iv) break;
      acc_ms_ -= iv;
      if (game_ == 1) { if (!snake_.step()) end_game(); }
      else if (game_ == 2) { tetris_.tick(); if (tetris_.over()) end_game(); }
      else if (game_ == 3) { galaga_.step(); if (galaga_.over()) end_game(); }
      else { missile_.step(); if (missile_.over()) end_game(); }
    }
    if (win_) InvalidateRect(win_, nullptr, FALSE);
  }
  static constexpr const char* kKeys[8] = {"", "snake", "tetris", "galaga", "missile", "doom", "wolf", "retro"};
  static constexpr const char* kTitles[8] = {"", "Snake", "Tetris", "Galaga", "Missile Command", "Doom", "Wolfenstein 3D", "Libretro"};
  [[nodiscard]] const char* game_name() const { return kKeys[game_]; }
  [[nodiscard]] int game_score() const {
    switch (game_) { case 1: return snake_.score(); case 2: return tetris_.score(); case 3: return galaga_.score(); case 4: return missile_.score(); default: return 0; }
  }
  void end_game() {
    over_ = true;
    set_playing_capture();
    const int sc = game_score();
    const int rank = scores_.add(game_name(), sc);
    save_scores();
    explain(std::string(kTitles[game_]) + ": game over, score " + std::to_string(sc) +
            (rank == 1 ? " - a new high score!" : rank > 0 ? " - high score #" + std::to_string(rank) + "." : "."));
    refresh_game_ui();
  }
  void stop_or_start_timer() {
    if (!win_ || !IsWindow(win_)) return;
    if (game_ && !timer_on_) { SetTimer(win_, 77, 15, nullptr); timer_on_ = true; last_tick_ = GetTickCount(); }
    else if (!game_ && timer_on_) { KillTimer(win_, 77); timer_on_ = false; }
  }
  std::string scores_text() const {
    std::string o;
    for (int g = 1; g <= 4; ++g) {
      o += std::string(kTitles[g]) + " best:";
      const auto v = scores_.list(kKeys[g]);
      if (v.empty()) o += " -";
      for (int x : v) o += " " + std::to_string(x);
      if (g < 4) o += "\r\n";
    }
    return o;
  }
  fs::path scores_path() const { return dir_ / "highscores.ini"; }
  void load_scores() {
    std::ifstream f(scores_path(), std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    scores_.parse(ss.str());
  }
  void save_scores() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(scores_path(), std::ios::binary | std::ios::trunc);
    f << scores_.serialize();
  }
  void refresh_game_ui();
  void draw_game(HDC dc, int w, int ht);

  bool doom_command(const std::vector<std::string_view>& a) {
    // @furetro doom [iwad|wad PATH...]   (also @furetro game doom)
    std::size_t at = 1;
    if (a.size() > 1 && furn::text::to_lower(a[1]) == "game") at = 2;
    const std::string what = a.size() > at + 1 ? furn::text::to_lower(a[at + 1]) : "";
    std::string val;
    for (std::size_t i = at + 2; i < a.size(); ++i) { if (!val.empty()) val += ' '; val += std::string(a[i]); }
    if (what == "list" || what == "games") { explain(doom_list_text()); return true; }
    if (what == "iwad" || what == "game") {
      if (!val.empty() && doom::resolve_iwad(val, doom_dirs()).empty()) { explain("Doom game not found: " + val + "\n" + doom_list_text()); return true; }
      doom_iwad_ = val.empty() ? val : doom::resolve_iwad(val, doom_dirs());
    }
    else if (what == "wad" || what == "file" || what == "wads") doom_file_ = val;
    else if (what == "mouse" || what == "sensitivity") { doom_sens_ = std::clamp(std::atoi(val.c_str()), 1, 100); save_options(); explain("Doom mouse speed " + std::to_string(doom_sens_) + " (1-100, default 8). Applies immediately."); refresh_game_ui(); return true; }
    else if (what == "fps") { doom_fps_ = std::clamp(std::atoi(val.c_str()), 5, 120); save_options(); explain("Doom picture redraws at up to " + std::to_string(doom_fps_) + " frames per second (the game itself always runs at Doom's 35 ticks per second)."); refresh_game_ui(); return true; }
    else if (what == "wasd") { doom_wasd_ = val == "on" || val == "1" || val == "yes"; doom_.set_wasd(doom_wasd_); save_options(); explain(doom_controls()); refresh_game_ui(); return true; }
    else if (what.empty() || what == "on") {
      set_game(5);
      explain("Doom: paused. Click the overlay (or @furetro game play) to start. " + doom_controls());
      explain("  game: " + (doom_iwad_.empty() ? std::string("(automatic - the best game in the doom folder; @furetro doom list)") : doom_iwad_) + (doom_file_.empty() ? "" : "   extra wads: " + doom_file_));
      return true;
    } else { explain("@furetro doom list | iwad NAME-or-PATH (doom2, tnt, plutonia, freedoom1 ...) | wad PATH[;PATH...] (blank clears) | mouse 1-100 | fps 5-120 | wasd on|off"); return true; }
    save_options();
    explain("Doom " + what + (val.empty() ? " cleared." : " set to " + val) + " It takes effect the next time a game starts (New game).");
    return true;
  }
  bool on_command(const std::vector<std::string_view>& a) override {
    const std::string sub = a.size() > 1 ? furn::text::to_lower(a[1]) : "";
    if (sub == "skin") return skin_command(a);
    if (sub == "fps") {
      const std::string v = a.size() > 2 ? furn::text::to_lower(a[2]) : "";
      show_fps_ = v.empty() ? !show_fps_ : (v == "on" || v == "1" || v == "yes");
      save_options();
      explain(std::string("Frame counter ") + (show_fps_ ? "on" : "off") + " (top right of the game window).");
      if (win_) InvalidateRect(win_, nullptr, FALSE);
      return true;
    }
    if (sub == "game" || sub == "snake" || sub == "tetris" || sub == "galaga" || sub == "missile" || sub == "doom" || sub == "wolf" || sub == "retro" || sub == "libretro") {
      if (sub == "retro" || sub == "libretro") return retro_command(a);
      if (sub == "wolf") return wolf_command(a);
      if (sub == "doom") return doom_command(a);
      const std::string g = sub == "game" ? (a.size() > 2 ? furn::text::to_lower(a[2]) : "") : sub;
      if (g == "retro" || g == "libretro") return retro_command(a);
      if (g == "wolf" || g == "wolfenstein") return wolf_command(a);
      if (g == "doom") return doom_command(a);
      if (g == "snake") { set_game(1); explain("Snake: paused. Click the overlay (or @furetro game play) to start. Num 4/6/8/5 steer; avatar movement is locked while it runs."); }
      else if (g == "tetris") { set_game(2); explain("Tetris: paused. Click the overlay (or @furetro game play) to start. Num 4/6 move, 5 soft drop, 8 hard drop, 0 rotate; avatar movement is locked while it runs."); }
      else if (g == "galaga") { set_game(3); explain("Galaga: paused. Click the overlay (or @furetro game play) to start. Num 4/6 steer the ship (5 stops it), Num 0 or 8 fires; avatar movement is locked while it runs."); }
      else if (g == "missile" || g == "missilecommand") { set_game(4); explain("Missile Command: paused. Click the overlay (or @furetro game play) to start. Num 4/6/8/5 move the cursor, Num 0 fires from the nearest battery; avatar movement is locked while it runs."); }
      else if (g == "off" || g == "none") { set_game(0); explain("Game closed."); }
      else if (g == "play" || g == "resume") { if (game_) { if (paused_ || over_) toggle_pause(); } else explain("Pick a game first: @furetro game snake or @furetro game tetris."); }
      else if (g == "pause") { pause_game(); explain("Paused."); }
      else if (g == "new" || g == "restart") { new_game(); explain("New game, paused."); }
      else if (g == "scores") { std::string t = scores_text(); for (auto& c : t) if (c == '\r') c = ' '; explain(t); }
      else explain("@furetro game snake|tetris|galaga|missile|doom|wolf|retro|off|play|pause|new|scores");
      return true;
    }
    if (sub.empty()) { show_ = !show_; raise_pending_ = true; save_options(); refresh_game_ui(); explain(show_ ? "Overlay shown." : "Overlay hidden."); }
    else if (sub == "on") { show_ = true; raise_pending_ = true; save_options(); refresh_game_ui(); explain("Overlay shown."); }
    else if (sub == "off") { show_ = false; save_options(); refresh_game_ui(); explain("Overlay hidden."); }
    else if (sub == "size" && a.size() > 3) { w_ = std::clamp(std::atoi(std::string(a[2]).c_str()), 120, 1200); h_ = std::clamp(std::atoi(std::string(a[3]).c_str()), 90, 900); apply_size(); save_options(); explain("Overlay size set."); }
    else if (sub == "opacity" && a.size() > 2) { opacity_ = std::clamp(std::atoi(std::string(a[2]).c_str()), 30, 100); apply_alpha(); save_options(); explain("Opacity set (games are always solid; it applies when no game is selected)."); }
    else if (sub == "settings" || sub == "window" || sub == "config") { open_settings(); }
    else explain("@furetro [on|off|settings|size W H|opacity 30-100|game snake|tetris|galaga|missile|doom|wolf|retro|off|play|pause|new|scores]\nRight-click the overlay for its settings. Drag the overlay by its top strip to move it, drag its lower-right corner to resize.");
    return true;
  }
  void on_configure() override { open_settings(); }
  void open_settings();
  void settings_event(HWND h, UINT m, WPARAM w, LPARAM l);
  void apply_theme();
  bool themed_event(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT& out);

  // ---- called by the window procedure ----
  LRESULT hit_test(HWND h, LPARAM l) {
    POINT p{static_cast<short>(LOWORD(l)), static_cast<short>(HIWORD(l))};
    RECT r;
    GetWindowRect(h, &r);
    if (p.x > r.right - 14 && p.y > r.bottom - 14) return HTBOTTOMRIGHT;
    if (game_ && p.y > r.top + 16) return HTCLIENT;  // in a game only the top strip drags the window; clicks pause/play
    return HTCAPTION;
  }
  /// Dragging or resizing the overlay: the game lets go of the mouse for good (until the game area is clicked again).
  void begin_move() {
    moving_ = true;
    grab_armed_ = false;
    doom_grab_mouse(false);
    wolf_grab_mouse(false);
    ClipCursor(nullptr);
  }
  void on_moved(HWND h) {
    moving_ = false;
    grab_armed_ = false;
    RECT r;
    GetWindowRect(h, &r);
    x_ = r.left; y_ = r.top; w_ = r.right - r.left; h_ = r.bottom - r.top;
    sync_size_fields();
    save_options();
  }
  /// Keeps the Width / Height boxes in the settings window equal to the overlay's real size (it can be resized with the mouse).
  void sync_size_fields() {
    if (!set_ || !IsWindow(set_)) return;
    SetDlgItemTextA(set_, S_W, std::to_string(w_).c_str());
    SetDlgItemTextA(set_, S_H, std::to_string(h_).c_str());
  }
  void apply_volume() { doom_.set_volume(volume_); retro_.set_volume(volume_); }
  void on_resized(HWND h) {
    RECT r;
    GetWindowRect(h, &r);
    w_ = r.right - r.left; h_ = r.bottom - r.top;
    sync_size_fields();
  }
  void paint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT cr;
    GetClientRect(h, &cr);
    const int w = cr.right, ht = cr.bottom;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, w, ht);
    HGDIOBJ old = SelectObject(mem, bmp);
    HBRUSH bg = CreateSolidBrush(game_ ? RGB(0, 0, 0) : RGB(14, 18, 28));
    FillRect(mem, &cr, bg);
    DeleteObject(bg);
    if (game_) {
      draw_game(mem, w, ht);
      if (show_fps_) draw_fps(mem, w);
    } else {
      // no game selected: a hint, and the resize grip
      HGDIOBJ of = SelectObject(mem, GetStockObject(DEFAULT_GUI_FONT));
      SetBkMode(mem, TRANSPARENT);
      SetTextColor(mem, RGB(160, 172, 195));
      RECT t{8, 8, w - 8, ht - 8};
      DrawTextA(mem, "No game selected.\nRight-click for settings and pick a game (or @furetro game snake).", -1, &t, DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
      SelectObject(mem, of);
      HPEN gp = CreatePen(PS_SOLID, 1, RGB(120, 130, 150));
      HGDIOBJ og = SelectObject(mem, gp);
      for (int i = 4; i <= 12; i += 4) { MoveToEx(mem, w - i, ht - 2, nullptr); LineTo(mem, w - 2, ht - i); }
      SelectObject(mem, og);
      DeleteObject(gp);
    }
    BitBlt(dc, 0, 0, w, ht, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(h, &ps);
  }

 private:
  void hide() { if (win_ && IsWindow(win_) && IsWindowVisible(win_)) ShowWindow(win_, SW_HIDE); }
  void apply_alpha() { if (win_) SetLayeredWindowAttributes(win_, 0, static_cast<BYTE>(game_ ? 255 : opacity_ * 255 / 100), LWA_ALPHA); }  // a game is always solid
  void apply_size() { if (win_) SetWindowPos(win_, nullptr, 0, 0, w_, h_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }
  void update_window() {
    const HWND root = static_cast<HWND>(client_window());
    if (!show_ || !root || !IsWindow(root) || IsIconic(root) || !IsWindowVisible(root) || player_name().empty()) { hide(); return; }
    if (!win_ || !IsWindow(win_)) {
      HINSTANCE inst = this_instance();
      WNDCLASSA wc{};
      wc.lpfnWndProc = wnd_proc;
      wc.hInstance = inst;
      wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
      wc.lpszClassName = kClass;
      RegisterClassA(&wc);
      RECT rr;
      GetWindowRect(root, &rr);
      if (x_ == -32000) {  // first run: beside the Furcadia window (right of it, else left, else inside its corner)
        RECT wa{}; HMONITOR mon = MonitorFromWindow(root, MONITOR_DEFAULTTONEAREST); MONITORINFO mi{sizeof mi};
        if (GetMonitorInfoA(mon, &mi)) wa = mi.rcWork; else SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
        y_ = rr.top + 60;
        if (rr.right + 8 + w_ <= wa.right) x_ = rr.right + 8;
        else if (rr.left - 8 - w_ >= wa.left) x_ = rr.left - 8 - w_;
        else x_ = rr.right - w_ - 20;
      }
      win_ = CreateWindowExA(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, "Furetro", WS_POPUP, x_, y_, w_, h_, nullptr, nullptr, inst, nullptr);  // not topmost and not owned: the Furcadia window can be raised over it, and a click on this one raises it again
      if (!win_) return;
      timer_on_ = false;
      apply_alpha();
    }
    stop_or_start_timer();
    ensure_focus_hook();
    const bool was_visible = IsWindowVisible(win_) != 0;
    if (!was_visible) ShowWindow(win_, SW_SHOWNOACTIVATE);
    if (!was_visible || raise_pending_) { raise_game(); raise_pending_ = false; }  // shown or turned on: up above Furcadia, not buried under it
    InvalidateRect(win_, nullptr, FALSE);
  }

  void load_options() {
    std::ifstream f(dir_ / "options.ini");
    for (std::string l; std::getline(f, l);) {
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const auto k = l.substr(0, eq);
      const int v = std::atoi(l.c_str() + eq + 1);
      const std::string sv = l.substr(eq + 1);
      if (k == "show") show_ = v != 0;
      else if (k == "x") x_ = v; else if (k == "y") y_ = v;
      else if (k == "w") w_ = std::clamp(v, 120, 1200); else if (k == "h") h_ = std::clamp(v, 90, 900);
      else if (k == "opacity") opacity_ = std::clamp(v, 30, 100);
      else if (k == "volume") volume_ = std::clamp(v, 0, 100);
      else if (k == "show_fps") show_fps_ = v != 0;
      else if (k == "doom_iwad") doom_iwad_ = sv;
      else if (k == "doom_file") doom_file_ = sv;
      else if (k == "doom_mouse") doom_sens_ = std::clamp(v, 1, 100);
      else if (k == "doom_fps") doom_fps_ = std::clamp(v, 5, 120);
      else if (k == "doom_wasd") doom_wasd_ = v != 0;
      else if (k == "wolf_dir") wolf_dir_ = sv;
      else if (k == "wolf_game") wolf_game_ = sv;
      else if (k == "wolf_mouse") wolf_sens_ = std::clamp(v, 1, 100);
      else if (k == "wolf_wasd") wolf_wasd_ = v != 0;
      else if (k == "retro_roms") retro_prefs_.roms_dir = sv; else if (k == "retro_cores") retro_prefs_.cores_dir = sv; else if (k == "retro_cheatdir") retro_cheat_dir_ = sv; else if (k == "retro_pnachdir") retro_pnach_dir_ = sv;
      else if (k == "retro_system") retro_prefs_.system_dir = sv;
      else if (k.rfind("retro_bind", 0) == 0 && k.size() > 10) mapview::retro::bind_from_string(retro_prefs_.binds, std::atoi(k.c_str() + 10), sv);
      else if (k == "retro_core") retro_prefs_.core = sv; else if (k == "retro_rom") retro_prefs_.rom = sv;
      else if (k == "retro_tile") retro_prefs_.tile = std::clamp(v, 80, 320);
      else if (k == "retro_w") retro_prefs_.win_w = std::clamp(v, 480, 2400); else if (k == "retro_h") retro_prefs_.win_h = std::clamp(v, 360, 1600);
      else if (k == "retro_mute") retro_prefs_.mute = v != 0;
    }
  }
  void save_options() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "options.ini");
    f << "show=" << show_ << "\nx=" << x_ << "\ny=" << y_ << "\nw=" << w_ << "\nh=" << h_
       << "\nopacity=" << opacity_ << "\nvolume=" << volume_ << "\nshow_fps=" << (show_fps_ ? 1 : 0) << "\n";
    f << "doom_iwad=" << doom_iwad_ << "\ndoom_file=" << doom_file_ << "\ndoom_mouse=" << doom_sens_ << "\ndoom_fps=" << doom_fps_ << "\ndoom_wasd=" << doom_wasd_ << "\nwolf_dir=" << wolf_dir_ << "\nwolf_game=" << wolf_game_ << "\nwolf_mouse=" << wolf_sens_ << "\nwolf_wasd=" << wolf_wasd_ << "\nretro_roms=" << retro_prefs_.roms_dir << "\nretro_cheatdir=" << retro_cheat_dir_ << "\nretro_pnachdir=" << retro_pnach_dir_ << "\nretro_cores=" << retro_prefs_.cores_dir << "\nretro_system=" << retro_prefs_.system_dir << "\nretro_core=" << retro_prefs_.core << "\nretro_rom=" << retro_prefs_.rom << "\nretro_tile=" << retro_prefs_.tile << "\nretro_w=" << retro_prefs_.win_w << "\nretro_h=" << retro_prefs_.win_h << "\nretro_mute=" << retro_prefs_.mute << "\n";
    for (int i = 0; i < mapview::retro::kBindCount; ++i) f << "retro_bind" << i << "=" << mapview::retro::bind_to_string(retro_prefs_.binds, i) << "\n";
  }

  HWND set_ = nullptr;
  int info_h_ = 66, group_dy_ = 0, ui_game_ = -1;
  furn::ui::Theme th_ = furn::ui::derive(furn::ui::preset(0));
  HBRUSH br_bg_ = nullptr, br_panel_ = nullptr, br_fld_ = nullptr;
  HFONT title_font_ = nullptr;
  void theme_refresh_controls();
  std::vector<RECT> panels() const;
  void fit_settings_height();
  games::Snake snake_{GetTickCount()};
  games::Tetris tetris_{GetTickCount() * 2654435761u};
  games::Galaga galaga_{GetTickCount() * 40503u};
  games::MissileCmd missile_{GetTickCount() * 9973u};
  mapview::skin::SkinSet skin_;
  doom::Engine doom_;
  std::string doom_iwad_, doom_file_;
  mapview::wolf::Engine wolf_;
  mapview::retro::Core retro_;
  mapview::retro::Prefs retro_prefs_;
  mapview::retro::CoreList retro_cores_;
  mapview::retro::Browser retro_browser_;
  mapview::retro::OptionsWindow retro_opts_win_;
  mapview::retro::ControlsWindow retro_ctl_win_;
  mapview::retro::CheatsWindow retro_cheats_win_;
  std::vector<HWND> retro_ctrls_;
  bool retro_f5_ = false, retro_f8_ = false;
  std::string wolf_dir_, wolf_game_;
  int wolf_sens_ = 8, wolf_rem_x_ = 0;
  bool moving_ = false, scroll_prev_ = false, grab_armed_ = false, lbutton_prev_ = false, cursor_hidden_ = false, wolf_logged_menu_ = false;
  bool wolf_wasd_ = false, wolf_grabbed_ = false, wolf_mouse_ready_ = false;
  DWORD wolf_last_draw_ = 0;
  int doom_frame_ = 0, doom_sens_ = 8, doom_fps_ = 35;
  bool doom_wasd_ = false, updating_ui_ = false;
  std::vector<HWND> made_, doom_ctrls_, wolf_ctrls_;
  DWORD doom_last_draw_ = 0;
  bool doom_grabbed_ = false, doom_mouse_ready_ = false;
  games::HighScores scores_;
  int game_ = 0, acc_ms_ = 0;
  bool paused_ = true, over_ = false, capturing_ = false, timer_on_ = false;
  DWORD last_tick_ = 0;
  fs::path dir_;
  HWND win_ = nullptr;
  bool enabled_ = false, show_ = true;
  int x_ = -32000, y_ = 0, w_ = 240, h_ = 180, opacity_ = 85, volume_ = 100;
  bool show_fps_ = true;
  std::string retro_cheat_dir_, retro_pnach_dir_;
  DWORD fps_stamp_ = 0;
  int fps_paints_ = 0;
  double fps_paint_rate_ = 0;
};

namespace {
LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_PAINT: if (g_mo) { g_mo->paint(h); return 0; } break;
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: if (g_mo) return g_mo->hit_test(h, l); break;
    case WM_MOUSEACTIVATE: if (g_mo) g_mo->bring_forward(); return MA_NOACTIVATE;  // a click brings the game, with Furcadia, in front of whatever covered them
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_NCLBUTTONDOWN: case WM_NCRBUTTONDOWN:  // windows with WS_EX_NOACTIVATE may not get WM_MOUSEACTIVATE
      if (g_mo) g_mo->bring_forward();
      break;
    case WM_TIMER: if (g_mo && w == 77) g_mo->game_tick(); return 0;
    case WM_LBUTTONUP: if (g_mo) g_mo->overlay_click(); return 0;
    case WM_SETCURSOR: if (g_mo && g_mo->hide_cursor() && LOWORD(l) == HTCLIENT) { SetCursor(nullptr); return TRUE; } break;
    case WM_NCRBUTTONUP: case WM_RBUTTONUP: if (g_mo) { g_mo->release_grab_for_ui(); g_mo->open_settings(); } return 0;
    case WM_ENTERSIZEMOVE: if (g_mo) g_mo->begin_move(); break;
    case WM_EXITSIZEMOVE: if (g_mo) g_mo->on_moved(h); return 0;
    case WM_SIZE: if (g_mo) g_mo->on_resized(h); InvalidateRect(h, nullptr, FALSE); return 0;
    default: break;
  }
  return DefWindowProcA(h, m, w, l);
}
}  // namespace

FURN_DEFINE_MODULE(MapOverlay, "Furetro", "1.0", "Furnarchy 4", "Plays games in an overlay window: Snake, Tetris, Galaga, Missile Command, Doom, Wolfenstein 3D and libretro cores")

// ---- settings window (right-click the overlay, or the module's entry in the Furnarchy menu) ----

static LRESULT CALLBACK settings_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  LRESULT out = 0;
  if (g_mo && m == furn::ui::msg()) { g_mo->apply_theme(); return 0; }
  if (g_mo && m != WM_CREATE && g_mo->themed_event(h, m, w, l, out)) return out;
  if (g_mo) { g_mo->settings_event(h, m, w, l); }
  if (m == WM_CLOSE) { ShowWindow(h, SW_HIDE); return 0; }
  return DefWindowProcA(h, m, w, l);
}

void MapOverlay::open_settings() {
  if (set_ && IsWindow(set_)) { ShowWindow(set_, SW_SHOW); SetForegroundWindow(set_); return; }
  HINSTANCE inst = this_instance();
  WNDCLASSA wc{};
  wc.lpfnWndProc = settings_proc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  wc.lpszClassName = "Furnarchy4MapSettings";
  RegisterClassA(&wc);
  RECT rc{0, 0, 392, 640};
  AdjustWindowRectEx(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_TOOLWINDOW);
  set_ = CreateWindowExA(WS_EX_TOOLWINDOW, wc.lpszClassName, "Game overlay settings", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, 200, 150, rc.right - rc.left, rc.bottom - rc.top, static_cast<HWND>(client_window()), nullptr, inst, this);
  if (set_) ShowWindow(set_, SW_SHOW);
}

void MapOverlay::settings_event(HWND h, UINT m, WPARAM w, [[maybe_unused]] LPARAM l) {
  auto text_of = [&](int id) { char b[256] = {}; GetDlgItemTextA(h, id, b, sizeof b); return std::string(b); };
  auto read_edits = [&] {
    w_ = std::clamp(std::atoi(text_of(S_W).c_str()), 120, 1200);
    h_ = std::clamp(std::atoi(text_of(S_H).c_str()), 90, 900);
    opacity_ = std::clamp(std::atoi(text_of(S_OPAC).c_str()), 30, 100);
    apply_size(); apply_alpha(); save_options();
  };
  if (m == WM_CREATE) {
    int oy = 36;  // the title strip sits above the first row
    SetPropA(h, "F4Skin", reinterpret_cast<HANDLE>(1));  // receives theme-change broadcasts
    furn::ui::track(h);
    apply_theme();
    auto mk = [&](const char* cls, const char* t, DWORD st, int x, int y, int ww, int hh, int id = -1, DWORD ex = 0) {
      y += oy;
      if (!lstrcmpiA(cls, "BUTTON") && ((st & BS_TYPEMASK) == BS_PUSHBUTTON || (st & BS_TYPEMASK) == BS_DEFPUSHBUTTON)) st = (st & ~static_cast<DWORD>(BS_TYPEMASK)) | BS_OWNERDRAW;
      HWND c = CreateWindowExA(ex, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, ww, hh, h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
      SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      made_.push_back(c);
      return c;
    };
    mk("BUTTON", show_ ? "Hide overlay" : "Show overlay", BS_PUSHBUTTON | WS_TABSTOP, 12, 8, 150, 28, S_SHOW);
    mapview::retro::init_common_controls();
    {  // master volume for the games' sound
      HWND vl = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_LEFT, 172, 51, 64, 16, h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(S_VOLL)), nullptr, nullptr);
      SendMessageA(vl, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      HWND tb = CreateWindowExA(0, "msctls_trackbar32", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 236, 46, 144, 26, h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(S_VOL)), nullptr, nullptr);
      SendMessageA(tb, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
      SendMessageA(tb, TBM_SETPAGESIZE, 0, 10);
      SendMessageA(tb, TBM_SETPOS, TRUE, volume_);
      SetDlgItemTextA(h, S_VOLL, ("Volume " + std::to_string(volume_) + "%").c_str());
    }
    mk("STATIC", "Width", 0, 12, 52, 40, 16); mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 56, 48, 50, 22, S_W, WS_EX_CLIENTEDGE);
    mk("STATIC", "Height", 0, 120, 52, 44, 16); mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 166, 48, 50, 22, S_H, WS_EX_CLIENTEDGE);
    mk("STATIC", "Opacity %", 0, 12, 82, 60, 16); mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 76, 78, 40, 22, S_OPAC, WS_EX_CLIENTEDGE);
    mk("STATIC", "(30-100, only when no game is selected; games are solid)", 0, 124, 82, 256, 16);
    mk("BUTTON", "Apply", BS_DEFPUSHBUTTON | WS_TABSTOP, 12, 108, 80, 26, S_APPLY);
    mk("STATIC", "Game", 0, 12, 154, 40, 16);
    HWND combo = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 56, 150, 110, 140, S_GAME);
    for (const char* g : {"None", "Snake", "Tetris", "Galaga", "Missile Command", "Doom", "Wolfenstein 3D", "Libretro (consoles)"}) SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(g));
    mk("BUTTON", "Play", BS_PUSHBUTTON | WS_TABSTOP, 176, 148, 96, 26, S_PLAY);
    mk("BUTTON", "New game", BS_PUSHBUTTON | WS_TABSTOP, 278, 148, 100, 26, S_NEW);
    mk("STATIC", "", 0, 12, 182, 366, 62, S_SCORES);
    static const char* kInfo = "Games start paused and fill the overlay with solid black. Click the overlay to play or pause (the small games). Snake: Num 4/6/8/5. Tetris: 4/6 move, 5 soft drop, 8 hard drop, 0 rotate. Galaga: 4/6 steer, 5 stop, 0 or 8 fire. Missile Command: 4/6/8/5 aim, 0 fire. Num Lock on. Your avatar cannot move while a game is running. Drag the overlay by its top strip.";
    {  // the info box grows to fit its text (no scroll bar)
      HDC dc = GetDC(h);
      HGDIOBJ of = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
      RECT tr{0, 0, 350, 0};
      DrawTextA(dc, kInfo, -1, &tr, DT_CALCRECT | DT_WORDBREAK | DT_LEFT);
      SelectObject(dc, of);
      ReleaseDC(h, dc);
      info_h_ = tr.bottom + 2;
    }
    oy = 0;
    mk("STATIC", kInfo, 0, 20, 300, 350, info_h_);
    group_dy_ = 300 + info_h_ + 8 + 8 - 498;  // per-game settings start below the info panel
    made_.clear();
    mk("STATIC", "Doom, Doom II, Final Doom (TNT, Plutonia) and Freedoom. Leave IWAD blank to use the best game in the doom folder, or type a name (doom2, tnt, plutonia, freedoom1...) or pick a file. Map packs go in Extra WADs (separate several with ;). Esc = menu. Changes apply on the next New game.", 0, 12, 498, 366, 30);
    mk("STATIC", "IWAD", 0, 12, 536, 56, 16); mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 70, 532, 258, 22, S_DIWAD, WS_EX_CLIENTEDGE); mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, 334, 531, 44, 24, S_DIWADB);
    mk("STATIC", "Extra WADs", 0, 12, 566, 56, 16); mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 70, 562, 258, 22, S_DFILE, WS_EX_CLIENTEDGE); mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, 334, 561, 44, 24, S_DFILEB);
    mk("STATIC", "Mouse speed", 0, 12, 600, 70, 16); mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 86, 596, 40, 22, S_DSENS, WS_EX_CLIENTEDGE);
    mk("STATIC", "(1-100)", 0, 130, 600, 46, 16);
    mk("STATIC", "Max FPS", 0, 190, 600, 50, 16); mk("EDIT", "", ES_NUMBER | WS_TABSTOP, 244, 596, 40, 22, S_DFPS, WS_EX_CLIENTEDGE);
    mk("STATIC", "(5-120)", 0, 288, 600, 46, 16);
    mk("BUTTON", "WASD movement (W/S walk, A/D strafe; arrows turn)", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 628, 366, 20, S_DWASD);
    doom_ctrls_ = made_;
    made_.clear();
    mk("STATIC", "Wolfenstein 3D and Spear of Destiny: put the game's data files (VSWAP, MAPHEAD ... with the extension .WL6, .WL1, .SOD, .SD2 ...) in the folder below. Esc = menu. The game applies on the next New game.", 0, 12, 498, 366, 42);
    mk("STATIC", "Game", 0, 12, 550, 56, 16);
    { HWND wc = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 70, 546, 308, 220, S_WGAME);
      SendMessageA(wc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Automatic (whatever is in the folder)"));
      for (const auto& g : mapview::wolf::games()) SendMessageA(wc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(g.title)); }
    mk("STATIC", "Folder", 0, 12, 582, 56, 16); mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 70, 578, 258, 22, S_WDIR, WS_EX_CLIENTEDGE); mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, 334, 577, 44, 24, S_WDIRB);
    mk("BUTTON", "WASD movement (W/S walk, A/D strafe, Q/E turn)", BS_AUTOCHECKBOX | WS_TABSTOP, 12, 610, 366, 20, S_WWASD);
    wolf_ctrls_ = made_;
    made_.clear();
    mk("STATIC", "Furetro plays console and arcade games with libretro cores (*_libretro.dll). Both 32-bit and 64-bit cores work (64-bit ones run in a hidden helper). Select your RetroArch cores folder below, and your own games.", 0, 12, 498, 366, 58);
    mk("BUTTON", "Choose game...", BS_PUSHBUTTON | WS_TABSTOP, 12, 558, 150, 28, S_RPICK);
    mk("STATIC", "", SS_ENDELLIPSIS | SS_NOPREFIX, 170, 565, 208, 16, S_RCUR);
    mk("STATIC", "Cores", 0, 12, 598, 56, 16); mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 70, 594, 258, 22, S_RCORES, WS_EX_CLIENTEDGE); mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, 334, 593, 44, 24, S_RCORESB);
    mk("STATIC", "BIOS", 0, 12, 626, 56, 16); mk("EDIT", "", ES_AUTOHSCROLL | WS_TABSTOP, 70, 622, 258, 22, S_RSYS, WS_EX_CLIENTEDGE); mk("BUTTON", "...", BS_PUSHBUTTON | WS_TABSTOP, 334, 621, 44, 24, S_RSYSB);
    mk("BUTTON", "Core options...", BS_PUSHBUTTON | WS_TABSTOP, 12, 654, 100, 26, S_ROPT);
    mk("BUTTON", "Controls...", BS_PUSHBUTTON | WS_TABSTOP, 116, 654, 78, 26, S_RCTL);
    mk("BUTTON", "Cheats...", BS_PUSHBUTTON | WS_TABSTOP, 198, 654, 78, 26, S_RCHEAT);
    mk("BUTTON", "Mute", BS_AUTOCHECKBOX | WS_TABSTOP, 288, 658, 90, 20, S_RMUTE);
    mk("STATIC", "BIOS/firmware files found in the cores or games folders are copied to the BIOS folder when a game starts. F5/F8 = save/load state, Scroll Lock = pause.", 0, 12, 688, 366, 48);
    retro_ctrls_ = made_;
    made_.clear();
    for (auto* grp : {&doom_ctrls_, &wolf_ctrls_, &retro_ctrls_})  // the per-game settings sit under the common ones
      for (HWND c : *grp) {
        RECT r;
        GetWindowRect(c, &r);
        POINT pt{r.left, r.top};
        ScreenToClient(h, &pt);
        SetWindowPos(c, nullptr, pt.x, pt.y + group_dy_, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
      }
    SetDlgItemTextA(h, S_DSENS, std::to_string(doom_sens_).c_str()); SetDlgItemTextA(h, S_DFPS, std::to_string(doom_fps_).c_str()); CheckDlgButton(h, S_DWASD, doom_wasd_);
    SetDlgItemTextA(h, S_DIWAD, doom_iwad_.c_str()); SetDlgItemTextA(h, S_DFILE, doom_file_.c_str());
        SetDlgItemTextA(h, S_W, std::to_string(w_).c_str()); SetDlgItemTextA(h, S_H, std::to_string(h_).c_str());
    SetDlgItemTextA(h, S_OPAC, std::to_string(opacity_).c_str());
    set_ = h;
    {  // title + gear next to it
      LOGFONTA lf{};
      GetObjectA(GetStockObject(DEFAULT_GUI_FONT), sizeof lf, &lf);
      lf.lfWeight = FW_BOLD; lf.lfHeight = -15;
      if (title_font_) DeleteObject(title_font_);
      title_font_ = CreateFontIndirectA(&lf);
      HDC dc = GetDC(h);
      HGDIOBJ of = SelectObject(dc, title_font_);
      SIZE sz{};
      GetTextExtentPoint32A(dc, "GAME OVERLAY SETTINGS", 21, &sz);
      SelectObject(dc, of);
      ReleaseDC(h, dc);
      HWND g = CreateWindowExA(0, "BUTTON", "", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 14 + sz.cx + 10, 6, 26, 26, h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(S_GEAR)), nullptr, nullptr);
      (void)g;
    }
    theme_refresh_controls();
    refresh_game_ui();
  } else if (m == WM_HSCROLL && reinterpret_cast<HWND>(l) == GetDlgItem(h, S_VOL)) {
    volume_ = std::clamp(static_cast<int>(SendDlgItemMessageA(h, S_VOL, TBM_GETPOS, 0, 0)), 0, 100);
    SetDlgItemTextA(h, S_VOLL, ("Volume " + std::to_string(volume_) + "%").c_str());
    apply_volume();
    if (LOWORD(w) == TB_ENDTRACK) save_options();
  } else if (m == WM_COMMAND && HIWORD(w) == EN_CHANGE && (LOWORD(w) == S_DSENS || LOWORD(w) == S_DFPS || LOWORD(w) == S_DIWAD || LOWORD(w) == S_DFILE)) {
    // these take effect as they are typed, so starting a game any way (button, click, command) always uses what is shown
    if (!updating_ui_) {
      switch (LOWORD(w)) {
        case S_DSENS: { const int v = std::atoi(text_of(S_DSENS).c_str()); if (v >= 1) doom_sens_ = std::min(v, 100); break; }
        case S_DFPS: { const int v = std::atoi(text_of(S_DFPS).c_str()); if (v >= 5) doom_fps_ = std::min(v, 120); break; }
        case S_DIWAD: doom_iwad_ = text_of(S_DIWAD); break;
        default: doom_file_ = text_of(S_DFILE); break;
      }
      save_options();
    }
  } else if (m == WM_COMMAND && HIWORD(w) == EN_CHANGE && LOWORD(w) == S_WDIR) {
    if (!updating_ui_) { wolf_dir_ = text_of(S_WDIR); save_options(); }
  } else if (m == WM_COMMAND && HIWORD(w) == CBN_SELCHANGE && LOWORD(w) == S_WGAME) {
    const int i = static_cast<int>(SendDlgItemMessageA(h, S_WGAME, CB_GETCURSEL, 0, 0));
    if (i >= 0) { wolf_game_ = i == 0 ? std::string() : std::string(mapview::wolf::games()[static_cast<std::size_t>(i - 1)].id); save_options(); }
  } else if (m == WM_COMMAND && HIWORD(w) == EN_CHANGE && LOWORD(w) == S_RSYS) {
    if (!updating_ui_) { retro_prefs_.system_dir = text_of(S_RSYS); save_options(); }
  } else if (m == WM_COMMAND && HIWORD(w) == EN_CHANGE && LOWORD(w) == S_RCORES) {
    if (!updating_ui_) { retro_prefs_.cores_dir = text_of(S_RCORES); save_options(); }
  } else if (m == WM_COMMAND && HIWORD(w) == CBN_SELCHANGE && LOWORD(w) == S_GAME) {
    const int i = static_cast<int>(SendDlgItemMessageA(h, S_GAME, CB_GETCURSEL, 0, 0));
    if (i >= 0) set_game(i);
  } else if (m == WM_COMMAND && HIWORD(w) == BN_CLICKED) {
    const int id = LOWORD(w);
    if (id == S_GEAR) { furn::ui::open_appearance(h); return; }
    if (id == S_RPICK) { if (game_ != 7) set_game(7); retro_open_browser(); return; }
    if (id == S_ROPT) { retro_open_options(); return; }
    if (id == S_RCTL) { retro_open_controls(); return; }
    if (id == S_RCHEAT) { retro_open_cheats(); return; }
    if (id == S_RSYSB) {
      char buf[MAX_PATH] = {};
      BROWSEINFOA bi{};
      bi.hwndOwner = h; bi.pszDisplayName = buf; bi.lpszTitle = "Choose the folder where cores look for BIOS/firmware files"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
      if (LPITEMIDLIST pidl = SHBrowseForFolderA(&bi)) {
        char path[MAX_PATH] = {};
        if (SHGetPathFromIDListA(pidl, path)) SetDlgItemTextA(h, S_RSYS, path);
        CoTaskMemFree(pidl);
      }
      return;
    }
    if (id == S_RMUTE) { retro_prefs_.mute = IsDlgButtonChecked(h, S_RMUTE) == BST_CHECKED; save_options(); return; }
    if (id == S_RCORESB) {
      char buf[MAX_PATH] = {};
      BROWSEINFOA bi{};
      bi.hwndOwner = h; bi.pszDisplayName = buf; bi.lpszTitle = "Choose the folder with your libretro cores (*_libretro.dll)"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
      if (LPITEMIDLIST pidl = SHBrowseForFolderA(&bi)) {
        char path[MAX_PATH] = {};
        if (SHGetPathFromIDListA(pidl, path)) SetDlgItemTextA(h, S_RCORES, path);
        CoTaskMemFree(pidl);
      }
      return;
    }
    if (id == S_DIWADB || id == S_DFILEB) {
      char buf[MAX_PATH] = {};
      OPENFILENAMEA o{};
      o.lStructSize = sizeof o; o.hwndOwner = h; o.lpstrFile = buf; o.nMaxFile = MAX_PATH; o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
      o.lpstrFilter = "WAD files\0*.wad\0All files\0*.*\0";
      const std::string start_dir = (fs::path(module_dir()) / "doom").string();
      o.lpstrInitialDir = start_dir.c_str();
      if (GetOpenFileNameA(&o)) {
        if (id == S_DFILEB && !text_of(S_DFILE).empty()) SetDlgItemTextA(h, S_DFILE, (text_of(S_DFILE) + ";" + buf).c_str());  // adds another map pack
        else SetDlgItemTextA(h, id - 1, buf);
      }
    }
    if (id == S_WWASD) { wolf_wasd_ = IsDlgButtonChecked(h, S_WWASD) == BST_CHECKED; wolf_.release_all(); save_options(); explain(wolf_controls()); return; }
    if (id == S_WDIRB) {
      char buf[MAX_PATH] = {};
      BROWSEINFOA bi{};
      bi.hwndOwner = h; bi.pszDisplayName = buf; bi.lpszTitle = "Choose the folder with your Wolfenstein 3D / Spear of Destiny data files"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
      if (LPITEMIDLIST pidl = SHBrowseForFolderA(&bi)) {
        char path[MAX_PATH] = {};
        if (SHGetPathFromIDListA(pidl, path)) SetDlgItemTextA(h, S_WDIR, path);
        CoTaskMemFree(pidl);
      }
      return;
    }
    if (id == S_DWASD) { doom_wasd_ = IsDlgButtonChecked(h, S_DWASD) == BST_CHECKED; doom_.set_wasd(doom_wasd_); save_options(); explain(doom_controls()); return; }
    if (id == S_PLAY || id == S_DIWADB || id == S_DFILEB || id == S_APPLY) {
      doom_iwad_ = text_of(S_DIWAD); doom_file_ = text_of(S_DFILE);
      doom_sens_ = std::clamp(std::atoi(text_of(S_DSENS).c_str()), 1, 100); doom_fps_ = std::clamp(std::atoi(text_of(S_DFPS).c_str()), 5, 120);
      save_options();
      if (id == S_DIWADB || id == S_DFILEB) return;
    }
    if (id == S_PLAY) { if (!game_) set_game(1); toggle_pause(); return; }
    if (id == S_NEW) { new_game(); return; }
    if (id == S_SHOW) { show_ = !show_; raise_pending_ = true; save_options(); refresh_game_ui(); }
    else if (id == S_APPLY) read_edits();
    else if (id == S_CLOSE) ShowWindow(h, SW_HIDE);
  }
}

void MapOverlay::refresh_game_ui() {
  if (!set_ || !IsWindow(set_)) return;
  SendDlgItemMessageA(set_, S_GAME, CB_SETCURSEL, static_cast<WPARAM>(game_), 0);
  SetDlgItemTextA(set_, S_SHOW, show_ ? "Hide overlay" : "Show overlay");
  SetDlgItemTextA(set_, S_PLAY, over_ ? "Play again" : (game_ && !paused_) ? "Pause" : "Play");
  SetDlgItemTextA(set_, S_SCORES, scores_text().c_str());
  updating_ui_ = true;
  SetDlgItemTextA(set_, S_DSENS, std::to_string(doom_sens_).c_str());
  SetDlgItemTextA(set_, S_DFPS, std::to_string(doom_fps_).c_str());
  updating_ui_ = false;
  CheckDlgButton(set_, S_DWASD, doom_wasd_);
  CheckDlgButton(set_, S_WWASD, wolf_wasd_);
  {
    int sel = 0;
    if (const auto* g = mapview::wolf::find_game(wolf_game_)) { const auto& all = mapview::wolf::games(); sel = static_cast<int>(g - all.data()) + 1; }
    SendDlgItemMessageA(set_, S_WGAME, CB_SETCURSEL, static_cast<WPARAM>(sel), 0);
  }
  updating_ui_ = true;
  SetDlgItemTextA(set_, S_WDIR, wolf_data_dir().c_str());
  updating_ui_ = false;
  updating_ui_ = true;
  SetDlgItemTextA(set_, S_RCORES, retro_cores_dir().c_str());
  SetDlgItemTextA(set_, S_RSYS, retro_system_dir().c_str());
  SetDlgItemTextA(set_, S_RCUR, retro_prefs_.rom.empty() ? "(no game chosen yet)" : mapview::retro::pretty_title(mapview::retro::stem_of(retro_prefs_.rom)).c_str());
  CheckDlgButton(set_, S_RMUTE, retro_prefs_.mute);
  updating_ui_ = false;
  for (HWND c : doom_ctrls_) ShowWindow(c, game_ == 5 ? SW_SHOW : SW_HIDE);
  for (HWND c : wolf_ctrls_) ShowWindow(c, game_ == 6 ? SW_SHOW : SW_HIDE);
  for (HWND c : retro_ctrls_) ShowWindow(c, game_ == 7 ? SW_SHOW : SW_HIDE);
  fit_settings_height();
  if (ui_game_ != game_) { ui_game_ = game_; RedrawWindow(set_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN); }
}

// ---- themed look of the settings window (presets + custom colours, chosen with the gear next to the title) ----

void MapOverlay::apply_theme() {
  furn::ui::load();
  th_ = furn::ui::S().th;
  if (br_bg_) DeleteObject(br_bg_);
  if (br_panel_) DeleteObject(br_panel_);
  if (br_fld_) DeleteObject(br_fld_);
  br_bg_ = CreateSolidBrush(th_.bg0);
  br_panel_ = CreateSolidBrush(th_.panel);
  br_fld_ = CreateSolidBrush(th_.fld);
  theme_refresh_controls();
}

void MapOverlay::theme_refresh_controls() {
  if (!set_ || !IsWindow(set_)) return;
  furn::ui::dark_caption(set_, th_.dark);
  for (HWND c = GetWindow(set_, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) furn::ui::style_control(c, th_.dark);
  RedrawWindow(set_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

std::vector<RECT> MapOverlay::panels() const {
  std::vector<RECT> v;
  v.push_back({8, 40, 384, 76});
  v.push_back({8, 80, 384, 174});
  v.push_back({8, 180, 384, 286});
  const int ib = 300 + info_h_ + 8;
  v.push_back({8, 292, 384, ib});
  const int ob = game_ == 5 ? 648 : game_ == 6 ? 640 : game_ == 7 ? 736 : 0;
  if (ob) v.push_back({8, ib + 6, 384, ob + group_dy_ + 6});
  return v;
}

void MapOverlay::fit_settings_height() {
  if (!set_ || !IsWindow(set_)) return;
  const auto ps = panels();
  RECT rc{0, 0, 392, ps.back().bottom + 10};
  AdjustWindowRectEx(&rc, static_cast<DWORD>(GetWindowLongA(set_, GWL_STYLE)), FALSE, static_cast<DWORD>(GetWindowLongA(set_, GWL_EXSTYLE)));
  RECT cur;
  GetWindowRect(set_, &cur);
  if (cur.bottom - cur.top != rc.bottom - rc.top) SetWindowPos(set_, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

bool MapOverlay::themed_event(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT& out) {
  namespace th = furn::ui;
  const bool is_set = h == set_ && set_;
  if (!is_set) return false;
  auto under = [&](HWND c) -> COLORREF {  // what colour is behind a child control
    if (is_set) {
      RECT r;
      GetWindowRect(c, &r);
      POINT pt{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
      ScreenToClient(h, &pt);
      for (const RECT& p : panels()) if (PtInRect(&p, pt)) return th_.panel;
    }
    return th_.bg0;
  };
  switch (m) {
    case WM_ERASEBKGND: {
      HDC dc = reinterpret_cast<HDC>(w);
      RECT rc;
      GetClientRect(h, &rc);
      th::fill(dc, rc, th_.bg0);
      if (is_set) {
        for (const RECT& p : panels()) {
          th::fill(dc, RECT{p.left, p.top, p.right, p.bottom}, th_.bg0);
          HBRUSH pb = CreateSolidBrush(th_.panel);
          HPEN pp = CreatePen(PS_SOLID, 1, th_.line);
          HGDIOBJ ob = SelectObject(dc, pb), op = SelectObject(dc, pp);
          RoundRect(dc, p.left, p.top, p.right, p.bottom, 10, 10);
          SelectObject(dc, ob); SelectObject(dc, op);
          DeleteObject(pb); DeleteObject(pp);
        }
        RECT bar{8, 34, 384, 36};
        th::gradient(dc, bar, th_.accent, th_.bg0, true);
        HGDIOBJ of = SelectObject(dc, title_font_ ? title_font_ : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, th_.accent);
        TextOutA(dc, 14, 9, "GAME OVERLAY SETTINGS", 21);
        SelectObject(dc, of);
      }
      out = 1;
      return true;
    }
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: {
      HDC dc = reinterpret_cast<HDC>(w);
      SetTextColor(dc, th_.text);
      SetBkColor(dc, th_.fld);
      out = reinterpret_cast<LRESULT>(br_fld_);
      return true;
    }
    case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: {
      HDC dc = reinterpret_cast<HDC>(w);
      const COLORREF bgc = under(reinterpret_cast<HWND>(l));
      SetTextColor(dc, th_.text);
      SetBkColor(dc, bgc);
      out = reinterpret_cast<LRESULT>(bgc == th_.panel ? br_panel_ : br_bg_);
      return true;
    }
    case WM_DRAWITEM: {
      const DRAWITEMSTRUCT* d = reinterpret_cast<const DRAWITEMSTRUCT*>(l);
      const int id = static_cast<int>(d->CtlID);
      HDC dc = d->hDC;
      RECT r = d->rcItem;
      th::fill(dc, r, under(d->hwndItem));
      const bool down = (d->itemState & ODS_SELECTED) != 0, off = (d->itemState & ODS_DISABLED) != 0, focus = (d->itemState & ODS_FOCUS) != 0;
      RECT b{r.left, r.top, r.right - 1, r.bottom - 1};
      if (id == S_GEAR) {
        th::rounded_gradient(dc, b, down ? th_.btn1 : th_.btn0, down ? th_.btn0 : th_.btn1, focus ? th_.accent : th_.line, 8);
        th::gear(dc, b, th_.accent, th_.btn1);
        out = TRUE;
        return true;
      }
      const bool action = id == S_PLAY || id == S_APPLY;
      th::rounded_gradient(dc, b, down ? (action ? th_.act1 : th_.btn1) : (action ? th_.act0 : th_.btn0), down ? (action ? th_.act0 : th_.btn0) : (action ? th_.act1 : th_.btn1), action ? th_.action : (focus ? th_.accent : th_.line), 8);
      char t[128] = {};
      GetWindowTextA(d->hwndItem, t, sizeof t);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, off ? th_.dim : action ? th_.action : th_.text);
      HGDIOBJ of = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
      if (down) OffsetRect(&b, 1, 1);
      DrawTextA(dc, t, -1, &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
      SelectObject(dc, of);
      out = TRUE;
      return true;
    }
    case WM_NOTIFY: {
      NMCUSTOMDRAW* nm = reinterpret_cast<NMCUSTOMDRAW*>(l);
      if (!is_set || !nm || nm->hdr.code != NM_CUSTOMDRAW || static_cast<int>(nm->hdr.idFrom) != S_VOL) return false;
      if (nm->dwDrawStage == CDDS_PREPAINT) { th::fill(nm->hdc, nm->rc, th_.panel); out = CDRF_NOTIFYITEMDRAW; return true; }
      if (nm->dwDrawStage != CDDS_ITEMPREPAINT) return false;
      HDC dc = nm->hdc;
      if (nm->dwItemSpec == TBCD_CHANNEL) {
        RECT tr{};
        SendMessageA(nm->hdr.hwndFrom, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&tr));
        const int mid = (nm->rc.top + nm->rc.bottom) / 2;
        RECT ch{nm->rc.left + 2, mid - 3, nm->rc.right - 2, mid + 3};
        RECT fl = ch;
        fl.right = std::clamp<LONG>((tr.left + tr.right) / 2, ch.left, ch.right);
        th::fill(dc, ch, th_.off);
        th::fill(dc, fl, th_.accent);
        out = CDRF_SKIPDEFAULT;
        return true;
      }
      if (nm->dwItemSpec == TBCD_THUMB) {
        RECT t = nm->rc;
        InflateRect(&t, -1, -1);
        th::rounded_gradient(dc, t, th_.on0, th_.on1, th_.text, 6);
        out = CDRF_SKIPDEFAULT;
        return true;
      }
      return false;
    }
    default: return false;
  }
}


namespace {
const COLORREF kPieceColours[7] = {RGB(0, 220, 230), RGB(240, 220, 0), RGB(170, 80, 220), RGB(80, 220, 80), RGB(230, 60, 60), RGB(60, 100, 240), RGB(250, 150, 40)};
void box(HDC dc, int x, int y, int s, COLORREF c) {
  HBRUSH b = CreateSolidBrush(c);
  RECT r{x, y, x + s - 1, y + s - 1};
  FillRect(dc, &r, b);
  DeleteObject(b);
}
}  // namespace

void MapOverlay::draw_game(HDC dc, int w, int ht) {
  HGDIOBJ oldf = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, RGB(220, 230, 245));
  const bool snake = game_ == 1;
  auto cell_spr = [&](const std::string& name, int x, int y, int s, COLORREF c) { if (!skin_.draw(dc, name, x, y, x + s - 1, y + s - 1)) box(dc, x, y, s, c); };
  const int sc = game_score();
  const int best = std::max(sc, scores_.best(game_name()));
  std::string up = kTitles[game_];
  if (game_ == 5) { up = "DOOM"; }
  if (game_ == 6) { up = "WOLFENSTEIN 3D"; }
  if (game_ == 7) { up = retro_.running() ? "FURETRO - " + mapview::retro::pretty_title(mapview::retro::stem_of(retro_prefs_.rom)) : "FURETRO"; }
  for (auto& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  const std::string title = game_ == 7 ? up + "   (Scroll Lock = pause)" : game_ == 6 ? up + "   (Esc = menu, Scroll Lock = free mouse)" : game_ == 5 ? up + "   (Esc = menu, Scroll Lock = free mouse)" : up + "   score " + std::to_string(sc) + "   best " + std::to_string(best);
  TextOutA(dc, 4, 1, title.c_str(), static_cast<int>(title.size()));
  const int top = 16, ah = std::max(10, ht - top);
  RECT field{0, top, w, ht};
  if (game_ == 7) {
    field = {0, top, w, ht};
    draw_retro(dc, field);
  } else if (game_ == 6) {
    field = {0, top, w, ht};
    draw_wolf(dc, field);
  } else if (game_ == 5) {
    field = {0, top, w, ht};
    draw_doom(dc, field);
  } else if (game_ == 3 || game_ == 4) {
    constexpr int LW = 160, LH = 120;
    const double sc2 = std::max(0.5, std::min(static_cast<double>(w) / LW, static_cast<double>(ah) / LH));
    const int ox = static_cast<int>((w - LW * sc2) / 2), oy = top + static_cast<int>((ah - LH * sc2) / 2);
    auto X = [&](double x) { return ox + static_cast<int>(x * sc2); };
    auto Y = [&](double y) { return oy + static_cast<int>(y * sc2); };
    field = {X(0), Y(0), X(LW), Y(LH)};
    HBRUSH bd = CreateSolidBrush(RGB(70, 80, 100));
    RECT fr{field.left - 1, field.top - 1, field.right + 1, field.bottom + 1};
    FrameRect(dc, &fr, bd);
    DeleteObject(bd);
    auto rect = [&](double cx, double cy, double hw, double hh, COLORREF c) {
      HBRUSH b = CreateSolidBrush(c);
      RECT r{X(cx - hw), Y(cy - hh), std::max<int>(X(cx + hw), X(cx - hw) + 1), std::max<int>(Y(cy + hh), Y(cy - hh) + 1)};
      FillRect(dc, &r, b);
      DeleteObject(b);
    };
    skin_.draw(dc, "background", field.left, field.top, field.right, field.bottom);
    // sprite in game units, [x0,x1) x [y0,y1); false = draw the built-in look
    auto spr = [&](const char* n, double x0, double y0, double x1, double y1) { return skin_.draw(dc, n, X(x0), Y(y0), std::max(X(x1), X(x0) + 1), std::max(Y(y1), Y(y0) + 1)); };
    const std::string wv = "Wave " + std::to_string(game_ == 3 ? galaga_.wave() : missile_.wave());
    TextOutA(dc, field.right - 56, top + 1, wv.c_str(), static_cast<int>(wv.size()));
    if (game_ == 3) {
      for (const auto& e : galaga_.enemies()) {
        if (!e.alive) continue;
        const COLORREF c = e.diving ? RGB(255, 120, 60) : e.row == 0 ? RGB(230, 70, 70) : e.row == 1 ? RGB(240, 200, 60) : RGB(80, 160, 240);
        const char* sn = e.diving ? "enemy_dive" : e.row == 0 ? "enemy1" : e.row == 1 ? "enemy2" : "enemy3";
        if (spr(sn, e.x - 5, e.y - 5, e.x + 5, e.y + 3)) continue;
        rect(e.x, e.y, 5, 3, c);
        rect(e.x, e.y - 3, 2, 2, c);
      }
      for (const auto& b : galaga_.player_shots()) if (!spr("shot", b.x - 1, b.y - 3, b.x + 1, b.y + 3)) rect(b.x, b.y, 1, 3, RGB(240, 240, 255));
      for (const auto& b : galaga_.enemy_shots()) if (!spr("enemy_shot", b.x - 1, b.y - 3, b.x + 1, b.y + 3)) rect(b.x, b.y, 1, 3, RGB(255, 90, 90));
      if (!galaga_.over() && !galaga_.blinking()) {
        const double sx = galaga_.ship_x(), sy = games::Galaga::kShipY;
        if (!spr("ship", sx - 6, sy - 7, sx + 6, sy + 2)) { rect(sx, sy, 6, 2, RGB(230, 235, 250)); rect(sx, sy - 4, 2, 3, RGB(230, 235, 250)); }
      }
      for (int i = 0; i < galaga_.lives(); ++i) if (!spr("life", 5 + i * 10, 116, 11 + i * 10, 118)) rect(8 + i * 10, 117, 3, 1, RGB(230, 235, 250));
    } else {
      if (!spr("ground", 0, 114, 160, 120)) rect(80, 117, 80, 3, RGB(110, 80, 40));
      for (int i = 0; i < 6; ++i) if (missile_.city(i)) {
        const double cx = games::MissileCmd::city_x(i);
        if (!spr("city", cx - 6, 101, cx + 6, 110)) { rect(cx, 107, 6, 3, RGB(90, 180, 255)); rect(cx, 103, 3, 2, RGB(140, 210, 255)); }
      }
      for (int b = 0; b < 3; ++b) if (missile_.battery(b)) {
        const double bx = games::MissileCmd::battery_x(b);
        if (!spr("battery", bx - 5, 104, bx + 5, 110)) rect(bx, 107, 5, 3, RGB(120, 220, 120));
        const std::string am = std::to_string(missile_.ammo(b));
        TextOutA(dc, X(games::MissileCmd::battery_x(b)) - 5, Y(112), am.c_str(), static_cast<int>(am.size()));
      }
      for (const auto& m : missile_.missiles()) {
        HPEN pen = CreatePen(PS_SOLID, 1, m.mine ? RGB(120, 220, 255) : RGB(255, 90, 90));
        HGDIOBJ op = SelectObject(dc, pen);
        MoveToEx(dc, X(m.from.x), Y(m.from.y), nullptr);
        LineTo(dc, X(m.pos.x), Y(m.pos.y));
        SelectObject(dc, op);
        DeleteObject(pen);
        if (m.mine) rect(m.to.x, m.to.y, 1.5, 1.5, RGB(120, 220, 255));
      }
      for (const auto& b : missile_.blasts()) {
        if (spr("blast", b.at.x - b.r, b.at.y - b.r, b.at.x + b.r, b.at.y + b.r)) continue;
        HBRUSH bb = CreateSolidBrush(RGB(255, 220, 120));
        HGDIOBJ ob = SelectObject(dc, bb);
        HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, X(b.at.x - b.r), Y(b.at.y - b.r), X(b.at.x + b.r) + 1, Y(b.at.y + b.r) + 1);
        SelectObject(dc, op);
        SelectObject(dc, ob);
        DeleteObject(bb);
      }
      if (!spr("crosshair", missile_.cx() - 5, missile_.cy() - 5, missile_.cx() + 5, missile_.cy() + 5)) {
        rect(missile_.cx(), missile_.cy(), 5, 0.5, RGB(255, 255, 255));
        rect(missile_.cx(), missile_.cy(), 0.5, 5, RGB(255, 255, 255));
      }
    }
  } else if (snake) {
    const int cs = std::max(4, std::min(w / games::Snake::kW, ah / games::Snake::kH));
    const int ox = (w - cs * games::Snake::kW) / 2, oy = top + (ah - cs * games::Snake::kH) / 2;
    field = {ox, oy, ox + cs * games::Snake::kW, oy + cs * games::Snake::kH};
    HBRUSH bd = CreateSolidBrush(RGB(70, 80, 100));
    RECT fr{field.left - 1, field.top - 1, field.right + 1, field.bottom + 1};
    FrameRect(dc, &fr, bd);
    DeleteObject(bd);
    skin_.draw(dc, "background", field.left, field.top, field.right, field.bottom);
    cell_spr("food", ox + snake_.food().x * cs + 1, oy + snake_.food().y * cs + 1, cs - 1, RGB(230, 70, 70));
    bool head = true;
    for (const auto& c : snake_.body()) { cell_spr(head ? "head" : "body", ox + c.x * cs, oy + c.y * cs, cs, head ? RGB(255, 210, 60) : RGB(90, 210, 110)); head = false; }
  } else {
    const int cs = std::max(4, std::min(ah / games::Tetris::kH, (w - 74) / games::Tetris::kW));
    const int ox = 4, oy = top + (ah - cs * games::Tetris::kH) / 2;
    field = {ox, oy, ox + cs * games::Tetris::kW, oy + cs * games::Tetris::kH};
    HBRUSH bd = CreateSolidBrush(RGB(70, 80, 100));
    RECT fr{field.left - 1, field.top - 1, field.right + 1, field.bottom + 1};
    FrameRect(dc, &fr, bd);
    DeleteObject(bd);
    skin_.draw(dc, "background", field.left, field.top, field.right, field.bottom);
    for (int y = 0; y < games::Tetris::kH; ++y)
      for (int x = 0; x < games::Tetris::kW; ++x)
        if (const int v = tetris_.cell(x, y)) cell_spr("block" + std::to_string(v), ox + x * cs, oy + y * cs, cs, kPieceColours[v - 1]);
    if (!tetris_.over()) {
      HBRUSH gb = CreateSolidBrush(RGB(90, 100, 120));
      for (auto p : tetris_.ghost()) {
        if (skin_.draw(dc, "ghost", ox + p.first * cs, oy + p.second * cs, ox + p.first * cs + cs - 1, oy + p.second * cs + cs - 1)) continue;
        RECT r{ox + p.first * cs, oy + p.second * cs, ox + p.first * cs + cs - 1, oy + p.second * cs + cs - 1};
        FrameRect(dc, &r, gb);
      }
      DeleteObject(gb);
      for (auto p : tetris_.current()) if (p.second >= 0) cell_spr("block" + std::to_string(tetris_.type() + 1), ox + p.first * cs, oy + p.second * cs, cs, kPieceColours[tetris_.type()]);
    }
    const int px = field.right + 8;
    auto line = [&](int row, const std::string& t) { TextOutA(dc, px, top + 2 + row * 15, t.c_str(), static_cast<int>(t.size())); };
    line(0, "Score"); line(1, std::to_string(tetris_.score())); line(2, "Lines " + std::to_string(tetris_.lines())); line(3, "Level " + std::to_string(tetris_.level())); line(5, "Next");
    const int ps = std::max(3, cs * 2 / 3);
    for (auto p : games::Tetris::shape(tetris_.next_type(), 0)) cell_spr("block" + std::to_string(tetris_.next_type() + 1), px + p.first * ps, top + 2 + 6 * 15 + 4 + p.second * ps, ps, kPieceColours[tetris_.next_type()]);
  }
  if (paused_ || over_) {
    const char* msg = over_ ? "GAME OVER\nclick to play again" : game_ == 5 || game_ == 6 ? "PAUSED\nclick to resume" : "PAUSED\nclick to play\nNum 4/5/6/8 move, Num 0 action";
    RECT tr = field;
    InflateRect(&tr, -4, 0);
    RECT calc = tr;
    DrawTextA(dc, msg, -1, &calc, DT_CENTER | DT_WORDBREAK | DT_CALCRECT);
    const int bh = calc.bottom - calc.top;
    RECT box_r{tr.left, (field.top + field.bottom - bh) / 2 - 4, tr.right, (field.top + field.bottom + bh) / 2 + 4};
    HBRUSH bb = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(dc, &box_r, bb);
    DeleteObject(bb);
    SetTextColor(dc, RGB(255, 235, 140));
    RECT dr = box_r;
    dr.top += 4;
    DrawTextA(dc, msg, -1, &dr, DT_CENTER | DT_WORDBREAK);
  }
  SelectObject(dc, oldf);
}
