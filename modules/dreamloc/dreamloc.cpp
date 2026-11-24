// Dream Locator: lists the dreams the server labels on the map and the players near you, draws a compass on the
// game screen that points at the one you pick, and flies the camera to any of them.
// Port of DreamLoc.dll ("Dream Locator v1.0", (c)2007 Mercenary Enclave Productions, an imitation of Cluracan's
// Gangsta Lovin' module), with the Seek and Fly modules folded in.
// Commands: dreamloc (window)   seek NAME / seek %NAME (fly the camera to a player)   fly / flight (free camera)
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "dream_logic.hpp"
#include "furn/camera.hpp"
#include "furn/ui_theme.hpp"
#include "furn/module.hpp"
#include "furn/protocol.hpp"
#include "furn/text.hpp"
#include "furn/world.hpp"

namespace fs = std::filesystem;
using dreamloc::Dream;

namespace {
enum {
  IDC_TAB = 200, IDC_DREAMS, IDC_PLAYERS, IDC_STATUS, IDC_LIST = 210,
  BTN_FLIGHT = 310, BTN_RESET,
  CMD_COMPASS = 301, CMD_FAVES, CMD_CONFIG, CMD_ABOUT, CMD_ENTER, CMD_ADDFAVE, CMD_FLYTO,
  FAV_ENTER = 401, FAV_DELETE, FAV_CLEAR, FAV_CLOSE,
  CFG_LIST = 501, CFG_CHOOSE, CFG_RESET, CFG_CLOSE, CFG_SWATCH, CFG_LEFT, CFG_RIGHT, CFG_UP, CFG_DOWN, CFG_CENTER, CFG_POS
};
const char* kMainClass = "FurnarchyDreamLoc";
const char* kOverlayClass = "FurnarchyDreamLocOverlay";
const char* kFavClass = "FurnarchyDreamFaves";
const char* kCfgClass = "FurnarchyDreamConfig";

constexpr int kColorCount = 10;
const char* kColorNames[kColorCount] = {"Compass Border", "Compass", "Needle Border", "Needle", "Distance Text",
                                        "Distance Shadow", "Camera Coordinates", "Camera Coordinates Shadow",
                                        "Target Coordinates", "Target Coordinates Shadow"};
const char* kColorKeys[kColorCount] = {"CompassBorder", "Compass", "NeedleBorder", "Needle", "Distance",
                                       "DistanceShadow", "CameraCoord", "CameraCoordShadow", "TargetCoord", "TargetCoordShadow"};
const COLORREF kDefaultColors[kColorCount] = {RGB(0, 0, 0), RGB(255, 255, 255), RGB(0, 0, 0), RGB(255, 60, 60),
                                              RGB(255, 255, 255), RGB(0, 0, 0), RGB(200, 220, 255), RGB(0, 0, 0),
                                              RGB(255, 230, 150), RGB(0, 0, 0)};
constexpr COLORREF kKey = RGB(255, 0, 255);  // transparent colour of the overlay
constexpr int kOvW = 320, kOvH = 232, kRingY = 100, kRingR = 50;

COLORREF safe(COLORREF c) { return c == kKey ? RGB(254, 0, 255) : c; }

LRESULT CALLBACK main_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK overlay_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK fav_proc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK cfg_proc(HWND, UINT, WPARAM, LPARAM);

struct Player {
  std::string name;
  int x = 0, y = 0;
  bool operator==(const Player& o) const { return name == o.name && x == o.x && y == o.y; }
};
struct Target {
  bool has = false, player = false;
  std::string name;
  int x = 0, y = 0;
};
enum class Cam { Idle, Seek, Free };
}  // namespace

class DreamLoc;
static DreamLoc* g_dl = nullptr;

class DreamLoc final : public furn::Module {
 public:
  explicit DreamLoc(const FurnHost& h) : Module(h) { g_dl = this; }
  ~DreamLoc() override { g_dl = nullptr; }

  // ---- module events -----------------------------------------------------------------------
  void on_start() override {
    register_command("dreamloc");
    register_command("seek");
    register_command("flight");
    register_command("fly");
    dir_ = fs::path(data_dir());
    std::ifstream f(dir_ / "favorites.txt", std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    faves_ = dreamloc::parse_favorites(ss.str());
    for (int i = 0; i < kColorCount; ++i) colors_[i] = kDefaultColors[i];
    std::ifstream c(dir_ / "colors.ini");
    for (std::string l; std::getline(c, l);) {
      const auto eq = l.find('=');
      if (eq == std::string::npos) continue;
      const std::string k = l.substr(0, eq);
      const long v = std::strtol(l.c_str() + eq + 1, nullptr, 10);
      if (k == "OffsetX") off_x_ = static_cast<int>(v);
      else if (k == "OffsetY") off_y_ = static_cast<int>(v);
      else if (k == "Compass_On") compass_on_ = v != 0;
      else
        for (int i = 0; i < kColorCount; ++i) if (k == kColorKeys[i]) colors_[i] = static_cast<COLORREF>(static_cast<unsigned long>(v));
    }
    if (off_x_ == 0 && off_y_ == 0) { off_x_ = 88; off_y_ = -72; }  // an untouched 0,0 from an older version
    sync_tick();
  }
  void on_stop() override {
    stop_camera(false);
    for (HWND w : {main_, fav_, cfg_, overlay_}) if (w && IsWindow(w)) DestroyWindow(w);
    if (tick_on_) { tick_on_ = false; fast_tick(false); }
  }
  void on_enable(bool e) override {
    enabled_ = e;
    if (!e) {
      stop_camera(false);
      if (overlay_ && IsWindow(overlay_)) ShowWindow(overlay_, SW_HIDE);
    }
    sync_tick();
  }
  void on_disconnected() override {
    stop_camera(false);
    dreams_.clear();
    players_.clear();
    target_ = {};
    dirty_ = true;
    if (overlay_ && IsWindow(overlay_)) ShowWindow(overlay_, SW_HIDE);
  }

  bool on_command(const std::vector<std::string_view>& a) override {
    if (a.empty()) return false;
    if (a[0] == "dreamloc") {
      if (a.size() > 1 && a[1] == "help") help(); else open_main();
      return true;
    }
    if (a[0] == "flight" || a[0] == "fly") {
      // @fly [on|off]: free camera. With no argument it switches, like the window's button.
      const bool flying = cam_ == Cam::Free;
      if (a.size() > 1 && a[1] == "on") { if (!flying) toggle_flight(); }
      else if (a.size() > 1 && a[1] == "off") { if (flying) toggle_flight(); }
      else toggle_flight();
      return true;
    }
    if (a[0] != "seek") return false;
    std::string q;
    for (std::size_t i = 1; i < a.size(); ++i) q += (i > 1 ? " " : "") + std::string(a[i]);
    if (q.empty()) { help(); return true; }
    bool exact = false;
    if (q[0] == '%') { exact = true; q.erase(0, 1); }
    FurnAvatar t{};
    if (!world_find(q, !exact, t)) {
      speak("Could not find player starting with \"" + furn::text::escape_markup(q) + "\".");
      return true;
    }
    fly_to(t.x, t.y, "<name shortname='" + furn::protocol::make_shortname(t.name) + "' forced>" + furn::text::escape_markup(t.name) + "</name>");
    return true;
  }

  void help() {
    explain("<b>Dream Locator</b> lists dreams and players, points a compass at your pick on the game screen and flies the camera there.");
    explain("dreamloc - open the window (also: right-click the icon). Dreams and Players tabs; press Fly on a row to look at it.");
    explain("Pick a row to aim the compass at it. Double-click a dream to enter it.");
    explain("seek NAME - fly the camera to the first player whose name starts with NAME;  seek %NAME - exact name");
    explain("fly [on|off] (also: flight) - free camera: WASD or the arrow keys pan, Shift goes faster. Esc (or flight again) returns the camera.");
  }
  void on_configure() override { open_main(); }

  void on_inbound(const FurnLine& l) override {
    if (l.origin != FURN_ORIGIN_WIRE || !l.text || !l.text[0]) return;
    const std::string line = l.text;
    if (cam_ != Cam::Idle) {
      if (line[0] == '@') { hide_line(FURN_HIDE_CLIENT); return; }  // keep the camera where we put it
      const char c = line[0];
      if (cam_ == Cam::Seek && (c == '/' || c == 'A' || c == 'D') && has_me_ && line.size() >= 11 && furn::line_uid(line.c_str()) == me_uid_) {
        FurnAvatar me{};
        if (world_self(me) && (me.x != me_x_ || me.y != me_y_)) stop_camera(false);  // we walked: stay where the game puts us
      }
    }
    if (furn::World::is_map_change(line)) {  // a new map: what we listed for the old one no longer exists
      dreams_.clear();
      players_.clear();
      if (players_list_ && IsWindow(players_list_)) ListView_DeleteAllItems(players_list_);
      if (!target_.has || !target_.player) target_ = {};
      players_ms_ = 0;
      dirty_ = true;
    }
    if (line[0] == '<' || line[0] == ')') players_ms_ = 0;  // someone arrived or left: refresh the Players list now
    if (line[0] == ']' || line[0] == ';') {
      if (dreamloc::is_reset(line)) {
        dreams_.clear();
        if (!target_.player) target_ = {};
        dirty_ = true;
      } else if (const auto d = dreamloc::parse_dream(line)) {
        dreams_.erase(std::remove_if(dreams_.begin(), dreams_.end(), [&](const Dream& x) { return x.coords == d->coords; }), dreams_.end());
        dreams_.push_back(*d);
        dirty_ = true;
      } else if (line.size() > 1 && line[1] == 's' && !dreamloc::parse_clear(line)) {
        if (!warned_) { warned_ = true; std::string hex; for (unsigned char ch : line.substr(0, 40)) { char b[8]; std::snprintf(b, sizeof b, "%02X ", ch); hex += b; } explain("Dream Locator saw a dream label it could not read (please report this): " + hex); }
      } else if (const auto c = dreamloc::parse_clear(line)) {
        dreams_.erase(std::remove_if(dreams_.begin(), dreams_.end(), [&](const Dream& x) { return x.coords == *c; }), dreams_.end());
        dirty_ = true;
      }
    }
  }

  void on_outbound(const FurnLine& line) override {
    if (cam_ != Cam::Free || line.origin != FURN_ORIGIN_WIRE || !line.text) return;
    const char* t = line.text;
    if (std::strlen(t) == 3 && t[0] == 'm' && t[1] == ' ') {  // walking moves the flying camera instead
      const char* dir = t[2] == '1' ? "SW" : t[2] == '3' ? "SE" : t[2] == '7' ? "NW" : t[2] == '9' ? "NE" : nullptr;
      if (dir) { step(dir); push_camera(); hide_line(); }
    } else if (!std::strcmp(t, "<") || !std::strcmp(t, ">")) {
      hide_line();  // no turning while flying
    }
  }

  bool on_key(unsigned vk, bool shift) override {
    if (cam_ == Cam::Idle) return false;
    if (vk == 0x1B) { stop_camera(true); return true; }
    if (cam_ != Cam::Free) return false;
    const char* dir = nullptr;
    switch (vk) {
      case 0x26: case 'W': dir = "NE"; break;
      case 0x28: case 'S': dir = "SW"; break;
      case 0x25: case 'A': dir = "NW"; break;
      case 0x27: case 'D': dir = "SE"; break;
      default: return false;
    }
    for (int i = 0, n = shift ? 5 : 1; i < n; ++i) step(dir);
    push_camera();
    return true;
  }

  void on_tick(unsigned ms) override {
    if (reannounce_ms_ > 0 && (reannounce_ms_ -= static_cast<int>(ms)) <= 0) { reannounce_ms_ = 0; reannounce(cam_x_, cam_y_); }
    if (main_ && IsWindow(main_)) {
      if (dirty_) { dirty_ = false; rebuild_dreams(); }
      if ((players_ms_ -= static_cast<int>(ms)) <= 0) { players_ms_ = 320; refresh_players(); }
    } else {
      dirty_ = false;
    }
  }

  void on_fast_tick(unsigned ms) override {
    if (animating_) {
      elapsed_ += ms;
      const double p = std::min(1.0, elapsed_ / 800.0);
      const double t = 1.0 - std::pow(1.0 - p, 3.0);
      cam_x_ = static_cast<int>(std::lround(start_x_ + (tx_ - start_x_) * t));
      cam_y_ = static_cast<int>(std::lround(start_y_ + (ty_ - start_y_) * t));
      send_to_client(furn::camera_line(cam_x_, cam_y_));
      if (p >= 1.0) { animating_ = false; reannounce(tx_, ty_); sync_tick(); }
    }
    update_overlay();
  }

  // ---- camera --------------------------------------------------------------------------------
  void fly_to(int x, int y, const std::string& label) {
    int cx = 0, cy = 0;
    const bool have_cam = world_camera(cx, cy);
    if (cam_ == Cam::Idle) begin_hold(have_cam, cx, cy);
    start_x_ = cam_known_ ? cam_x_ : (have_cam ? cx : x);
    start_y_ = cam_known_ ? cam_y_ : (have_cam ? cy : y);
    cam_ = Cam::Seek;
    tx_ = x;
    ty_ = y;
    elapsed_ = 0;
    animating_ = true;
    sync_tick();
    speak("Flying to " + label + " at (<i>" + std::to_string(x) + ", " + std::to_string(y) + "</i>). Press <font color=\"bcast\">ESC</font> to return the camera.");
    update_status();
  }
  void toggle_flight() {
    if (cam_ == Cam::Free) { stop_camera(true); return; }
    int cx = 0, cy = 0;
    const bool have_cam = world_camera(cx, cy);
    if (cam_ == Cam::Idle) {
      FurnAvatar me{};
      if (!have_cam && !world_self(me)) { speak("Camera position unknown. Please move your character to sync first.", true); return; }
      begin_hold(have_cam, cx, cy);
      cam_x_ = have_cam ? cx : me.x;
      cam_y_ = have_cam ? cy : me.y;
      cam_known_ = true;
    }
    animating_ = false;
    cam_ = Cam::Free;
    sync_tick();
    speak("Flight mode on, camera at (" + std::to_string(cam_x_) + ", " + std::to_string(cam_y_) + "). WASD or the arrow keys pan (Shift = faster). Esc or <b>flight</b> to stop.");
    update_status();
  }
  void stop_camera(bool restore) {
    if (animating_) animating_ = false;
    if (captured_) { captured_ = false; key_capture(false); }
    const bool was = cam_ != Cam::Idle;
    cam_ = Cam::Idle;
    cam_known_ = false;
    reannounce_ms_ = 0;
    sync_tick();
    if (restore && was) {
      int cx = orig_x_, cy = orig_y_;
      FurnAvatar me{};
      if (world_camera(cx, cy) || have_orig_) send_to_client(furn::camera_line(cx, cy));  // the server's latest, even while blocked
      else if (world_self(me)) send_to_client(furn::camera_line(me.x, me.y));
    }
    have_orig_ = false;
    update_status();
  }

  // ---- windows -------------------------------------------------------------------------------
  void open_main() {
    if (main_ && IsWindow(main_)) { ShowWindow(main_, SW_RESTORE); SetForegroundWindow(main_); return; }
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES};
    InitCommonControlsEx(&icc);
    HINSTANCE inst = instance();
    reg(kMainClass, main_proc, inst);
    const HWND owner = static_cast<HWND>(client_window());

    HMENU bar = CreateMenu(), sys = CreatePopupMenu(), help_m = CreatePopupMenu();
    AppendMenuA(sys, MF_STRING | (compass_on_ ? MF_CHECKED : MF_UNCHECKED), CMD_COMPASS, "Compass on game screen");
    AppendMenuA(sys, MF_STRING, CMD_FAVES, "Favorites...");
    AppendMenuA(sys, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(sys, MF_STRING, CMD_CONFIG, "Configuration...");
    AppendMenuA(help_m, MF_STRING, CMD_ABOUT, "About...");
    AppendMenuA(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(sys), "Main");
    AppendMenuA(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help_m), "Help");

    main_ = CreateWindowExA(WS_EX_TOOLWINDOW, kMainClass, "Dream Locator", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 520, 480,
                            owner, bar, inst, nullptr);

    if (main_) furn::ui::skin(main_, data_dir());
    if (!main_) { speak("Could not open the Dream Locator window.", true); return; }
    HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    tab_ = CreateWindowExA(0, WC_TABCONTROLA, "", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, main_, reinterpret_cast<HMENU>(IDC_TAB), inst, nullptr);
    const char* tabs[] = {"Dreams", "Players"};
    for (int i = 0; i < 2; ++i) {
      TCITEMA ti{};
      ti.mask = TCIF_TEXT;
      ti.pszText = const_cast<char*>(tabs[i]);
      SendMessageA(tab_, TCM_INSERTITEMA, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&ti));
    }
    SendMessageA(tab_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    const char* dh[] = {"Name", "Fly", "Caption", "Location"};
    const int dw[] = {170, 50, 170, 80};
    dreams_list_ = make_list(IDC_DREAMS, dh, dw, 4);
    const char* ph[] = {"Name", "Fly", "Location"};
    const int pw[] = {200, 50, 100};
    players_list_ = make_list(IDC_PLAYERS, ph, pw, 3);
    status_ = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 10, 10, main_, reinterpret_cast<HMENU>(IDC_STATUS), inst, nullptr);
    btn_flight_ = CreateWindowExA(0, "BUTTON", "Free flight", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, main_, reinterpret_cast<HMENU>(BTN_FLIGHT), inst, nullptr);
    btn_reset_ = CreateWindowExA(0, "BUTTON", "Return camera", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, main_, reinterpret_cast<HMENU>(BTN_RESET), inst, nullptr);
    for (HWND w : {status_, btn_flight_, btn_reset_}) SendMessageA(w, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    layout();
    show_tab();
    rebuild_dreams();
    players_ms_ = 0;
    refresh_players();
    ShowWindow(main_, SW_SHOW);
    SetForegroundWindow(main_);
  }

  HWND make_list(int id, const char* const* heads, const int* widths, int n) {
    HWND l = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                             0, 0, 10, 10, main_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance(), nullptr);
    ListView_SetExtendedListViewStyle(l, LVS_EX_FULLROWSELECT);
    SendMessageA(l, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    for (int i = 0; i < n; ++i) {
      LVCOLUMNA col{};
      col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
      col.pszText = const_cast<char*>(heads[i]);
      col.cx = widths[i];
      col.iSubItem = i;
      SendMessageA(l, LVM_INSERTCOLUMNA, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&col));
    }
    if (!l) speak("Dream Locator: could not create a list control.", true);
    return l;
  }

  void layout() {
    if (!main_) return;
    RECT rc;
    GetClientRect(main_, &rc);
    const int w = rc.right, h = rc.bottom, bar_h = 32;
    // The tab control only supplies the tab strip; the lists sit below it so nothing overlaps.
    const int strip = 28;
    MoveWindow(tab_, 0, 0, w, strip, TRUE);
    for (HWND l : {dreams_list_, players_list_}) MoveWindow(l, 0, strip, w, std::max(0, h - bar_h - strip), TRUE);
    MoveWindow(btn_reset_, w - 104, h - bar_h + 4, 98, 24, TRUE);
    MoveWindow(btn_flight_, w - 208, h - bar_h + 4, 98, 24, TRUE);
    MoveWindow(status_, 6, h - bar_h + 8, std::max(10, w - 220), 18, TRUE);
  }
  int cur_tab() const { return static_cast<int>(SendMessageA(tab_, TCM_GETCURSEL, 0, 0)); }
  void show_tab() {
    const bool d = cur_tab() == 0;
    ShowWindow(dreams_list_, d ? SW_SHOW : SW_HIDE);
    ShowWindow(players_list_, d ? SW_HIDE : SW_SHOW);
    update_status();
  }
  void update_status() {
    if (!status_) return;
    std::string s = cur_tab() == 0 ? std::to_string(dreams_.size()) + " Dreams" : std::to_string(players_.size()) + " Players";
    if (cam_ == Cam::Seek) s += "  -  camera away (Esc returns it)";
    else if (cam_ == Cam::Free) s += "  -  free flight (WASD, Esc returns)";
    SetWindowTextA(status_, s.c_str());
    if (btn_flight_) SetWindowTextA(btn_flight_, cam_ == Cam::Free ? "Stop flying" : "Free flight");
  }

  static void set_row(HWND list, int i, const std::vector<std::string>& cells) {
    for (std::size_t c = 0; c < cells.size(); ++c) {
      std::string t = cells[c];
      LVITEMA it{};
      it.mask = LVIF_TEXT;
      it.iItem = i;
      it.iSubItem = static_cast<int>(c);
      it.pszText = t.data();
      SendMessageA(list, c == 0 ? LVM_INSERTITEMA : LVM_SETITEMTEXTA, c == 0 ? 0 : static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&it));
    }
  }

  void rebuild_dreams() {
    if (!dreams_list_) return;
    std::sort(dreams_.begin(), dreams_.end(), [](const Dream& a, const Dream& b) {
      return furn::text::to_lower(dreamloc::spaced(a.name)) < furn::text::to_lower(dreamloc::spaced(b.name));
    });
    rebuilding_ = true;  // list notifications during the rebuild must not clear the target
    SendMessageA(dreams_list_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(dreams_list_);
    int reselect = -1, i = 0;
    for (const auto& d : dreams_) {
      set_row(dreams_list_, i, {dreamloc::spaced(d.name), "Fly", dreamloc::spaced(d.caption), dreamloc::location_text(d)});
      if (target_.has && !target_.player && d.x == target_.x && d.y == target_.y) reselect = i;
      ++i;
    }
    if (reselect >= 0) {
      ListView_SetItemState(dreams_list_, reselect, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    } else if (!target_.player) {
      target_ = {};
    }
    rebuilding_ = false;
    SendMessageA(dreams_list_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(dreams_list_, nullptr, TRUE);
    update_status();
  }

  void refresh_players() {
    if (!players_list_) return;
    FurnAvatar me{};
    const bool has_me = world_self(me);
    std::vector<Player> now;
    for (const auto& a : world_avatars()) {
      if (has_me && a.uid == me.uid) continue;
      if (!a.name[0]) continue;
      now.push_back({a.name, a.x, a.y});
    }
    std::sort(now.begin(), now.end(), [](const Player& a, const Player& b) { return furn::text::to_lower(a.name) < furn::text::to_lower(b.name); });
    if (now == players_) return;
    players_ = std::move(now);
    std::string keep;
    const int sel = static_cast<int>(SendMessageA(players_list_, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED));
    if (target_.player && target_.has) keep = target_.name;
    (void)sel;
    rebuilding_ = true;
    SendMessageA(players_list_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(players_list_);
    int i = 0;
    for (const auto& p : players_) {
      set_row(players_list_, i, {p.name, "Fly", "(" + std::to_string(p.x * 2) + "," + std::to_string(p.y) + ")"});
      if (!keep.empty() && p.name == keep) ListView_SetItemState(players_list_, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
      ++i;
    }
    rebuilding_ = false;
    SendMessageA(players_list_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(players_list_, nullptr, TRUE);
    update_status();
  }

  int selected(HWND list) const { return static_cast<int>(SendMessageA(list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED)); }
  void on_select(int list_id) {
    if (rebuilding_) return;
    HWND list = list_id == IDC_DREAMS ? dreams_list_ : players_list_;
    const int i = selected(list);
    if (list_id == IDC_DREAMS) {
      if (i >= 0 && static_cast<std::size_t>(i) < dreams_.size()) {
        const Dream& d = dreams_[static_cast<std::size_t>(i)];
        target_ = {true, false, dreamloc::spaced(d.name), d.x, d.y};
      } else if (!target_.player) {
        target_ = {};
      }
    } else if (i >= 0 && static_cast<std::size_t>(i) < players_.size()) {
      const Player& p = players_[static_cast<std::size_t>(i)];
      target_ = {true, true, p.name, p.x, p.y};
    }
  }
  /// The Fly button of a row was pressed.
  void fly_row(int list_id, int i) {
    if (list_id == IDC_DREAMS && i >= 0 && static_cast<std::size_t>(i) < dreams_.size()) {
      const Dream& d = dreams_[static_cast<std::size_t>(i)];
      fly_to(d.x, d.y, "the dream <b>" + furn::text::escape_markup(dreamloc::spaced(d.name)) + "</b>");
    } else if (list_id == IDC_PLAYERS && i >= 0 && static_cast<std::size_t>(i) < players_.size()) {
      const Player& p = players_[static_cast<std::size_t>(i)];
      FurnAvatar t{};
      const bool found = world_find(p.name, false, t);
      const int x = found ? t.x : p.x, y = found ? t.y : p.y;
      fly_to(x, y, "<name shortname='" + furn::protocol::make_shortname(p.name) + "' forced>" + furn::text::escape_markup(p.name) + "</name>");
    }
  }
  void click_list(int list_id, POINT pt_in_list) {
    HWND list = list_id == IDC_DREAMS ? dreams_list_ : players_list_;
    LVHITTESTINFO hit{};
    hit.pt = pt_in_list;
    SendMessageA(list, LVM_SUBITEMHITTEST, 0, reinterpret_cast<LPARAM>(&hit));
    if (hit.iItem >= 0 && hit.iSubItem == 1) fly_row(list_id, hit.iItem);
  }
  void enter_selected() {
    const int i = selected(dreams_list_);
    if (i < 0 || static_cast<std::size_t>(i) >= dreams_.size()) return;
    enter(dreamloc::make_url(dreams_[static_cast<std::size_t>(i)]));
  }
  void enter(const std::string& url) { send_to_server("fdl " + url); }
  void add_favorite() {
    const int i = selected(dreams_list_);
    if (i < 0 || static_cast<std::size_t>(i) >= dreams_.size()) return;
    const Dream& d = dreams_[static_cast<std::size_t>(i)];
    const std::string url = dreamloc::make_url(d);
    for (const auto& f : faves_) if (f.url == url) { SetWindowTextA(status_, "Already in your favorites."); return; }
    faves_.push_back({dreamloc::spaced(d.name) + (d.caption.empty() ? "" : " - " + dreamloc::spaced(d.caption)), url});
    save_faves();
    SetWindowTextA(status_, ("Added \"" + dreamloc::spaced(d.name) + "\" to Favorites").c_str());
    if (fav_ && IsWindow(fav_)) fill_faves();
  }
  void dreams_context(POINT screen) {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, CMD_ENTER, "Enter Dream");
    AppendMenuA(m, MF_STRING, CMD_FLYTO, "Fly camera to dream");
    AppendMenuA(m, MF_STRING, CMD_ADDFAVE, "Add to Favorites");
    SetMenuDefaultItem(m, CMD_ENTER, FALSE);
    if (selected(dreams_list_) < 0) for (int id : {CMD_ENTER, CMD_FLYTO, CMD_ADDFAVE}) EnableMenuItem(m, static_cast<UINT>(id), MF_GRAYED);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, screen.x, screen.y, 0, main_, nullptr);
    DestroyMenu(m);
  }
  void main_command(int id) {
    switch (id) {
      case CMD_COMPASS:
        compass_on_ = !compass_on_;
        CheckMenuItem(GetMenu(main_), CMD_COMPASS, compass_on_ ? MF_CHECKED : MF_UNCHECKED);
        save_settings();
        sync_tick();
        if (!compass_on_ && overlay_ && IsWindow(overlay_)) ShowWindow(overlay_, SW_HIDE);
        break;
      case CMD_FAVES: open_faves(); break;
      case CMD_CONFIG: open_config(); break;
      case CMD_ENTER: enter_selected(); break;
      case CMD_FLYTO: fly_row(IDC_DREAMS, selected(dreams_list_)); break;
      case CMD_ADDFAVE: add_favorite(); break;
      case BTN_FLIGHT: toggle_flight(); break;
      case BTN_RESET: stop_camera(true); break;
      case CMD_ABOUT:
        MessageBoxA(main_,
                    "Dream Locator\nVersion 1.0\n\n"
                    "Imitation of Cluracan's Gangsta Lovin' module\nIncludes Compass drawing code from Gangsta Lovin'",
                    "About", MB_OK | MB_ICONINFORMATION);
        break;
      default: break;
    }
  }
  void main_closed() { main_ = tab_ = dreams_list_ = players_list_ = status_ = btn_flight_ = btn_reset_ = nullptr; }
  void main_notify(NMHDR* nh) {
    if (nh->idFrom == IDC_TAB && nh->code == TCN_SELCHANGE) { show_tab(); return; }
    const int id = static_cast<int>(nh->idFrom);
    if (id != IDC_DREAMS && id != IDC_PLAYERS) return;
    if (nh->code == LVN_ITEMCHANGED) on_select(id);
    else if (nh->code == NM_CLICK) {
      POINT p;
      GetCursorPos(&p);
      ScreenToClient(nh->hwndFrom, &p);
      click_list(id, p);
    } else if (nh->code == NM_DBLCLK && id == IDC_DREAMS) {
      POINT p;
      GetCursorPos(&p);
      ScreenToClient(nh->hwndFrom, &p);
      LVHITTESTINFO hit{};
      hit.pt = p;
      SendMessageA(nh->hwndFrom, LVM_SUBITEMHITTEST, 0, reinterpret_cast<LPARAM>(&hit));
      if (hit.iSubItem != 1) enter_selected();  // the Fly button handles its own click
    } else if (nh->code == NM_RCLICK && id == IDC_DREAMS) {
      POINT p;
      GetCursorPos(&p);
      dreams_context(p);
    }
  }
  /// Draws the "Fly" column as a push button.
  LRESULT main_customdraw(NMLVCUSTOMDRAW* cd) {
    switch (cd->nmcd.dwDrawStage) {
      case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW;
      case CDDS_ITEMPREPAINT: return CDRF_NOTIFYSUBITEMDRAW;
      case CDDS_ITEMPREPAINT | CDDS_SUBITEM:
        if (cd->iSubItem == 1) {
          RECT r{};
          r.top = 1;
          r.left = LVIR_BOUNDS;
          SendMessageA(cd->nmcd.hdr.hwndFrom, LVM_GETSUBITEMRECT, static_cast<WPARAM>(cd->nmcd.dwItemSpec), reinterpret_cast<LPARAM>(&r));
          InflateRect(&r, -3, -1);
          DrawFrameControl(cd->nmcd.hdc, &r, DFC_BUTTON, DFCS_BUTTONPUSH);
          SetBkMode(cd->nmcd.hdc, TRANSPARENT);
          SetTextColor(cd->nmcd.hdc, GetSysColor(COLOR_BTNTEXT));
          DrawTextA(cd->nmcd.hdc, "Fly", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
          return CDRF_SKIPDEFAULT;
        }
        return CDRF_DODEFAULT;
      default: return CDRF_DODEFAULT;
    }
  }

  // ---- compass overlay on the game screen --------------------------------------------------------
  void update_overlay() {
    const auto hide = [&] { if (overlay_ && IsWindow(overlay_) && IsWindowVisible(overlay_)) ShowWindow(overlay_, SW_HIDE); };
    if (!enabled_ || !compass_on_ || player_name().empty()) { hide(); return; }
    const HWND root = static_cast<HWND>(client_window());
    if (!root || !IsWindow(root) || IsIconic(root) || !IsWindowVisible(root)) { hide(); return; }
    if (!overlay_ || !IsWindow(overlay_)) {
      HINSTANCE inst = instance();
      WNDCLASSA wc{};
      wc.lpfnWndProc = overlay_proc;
      wc.hInstance = inst;
      wc.lpszClassName = kOverlayClass;
      RegisterClassA(&wc);
      overlay_ = CreateWindowExA(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kOverlayClass, "", WS_POPUP, 0, 0,
                                 kOvW, kOvH, root, nullptr, inst, nullptr);
      if (!overlay_) return;
      SetLayeredWindowAttributes(overlay_, kKey, 0, LWA_COLORKEY);
      last_pos_ = {-32000, -32000};
    }
    // The centre of the game view, in client coordinates.
    const DWORD now = GetTickCount();
    if (now - view_stamp_ > 1000 || view_root_ != root) { detect_view(root); view_stamp_ = now; view_root_ = root; }
    // Where the avatar is: the view centre, shifted by how far the avatar is from the camera.
    FurnAvatar me{};
    const bool has_me = world_self(me);
    int cx = 0, cy = 0;
    const bool has_cam = world_camera(cx, cy);
    int dx = 0, dy = 0;
    if (has_me && has_cam) {
      const auto a = dreamloc::tile_px(me.x, me.y), c = dreamloc::tile_px(cx, cy);
      dx = a.x - c.x;
      dy = a.y - c.y;
    }
    POINT org{0, 0};
    ClientToScreen(root, &org);
    RECT cr;
    GetClientRect(root, &cr);
    long sx = org.x + view_x_ + off_x_ + dx, sy = org.y + view_y_ + off_y_ + dy;
    sx = std::clamp(sx, org.x + 0L, org.x + cr.right);
    sy = std::clamp(sy, org.y + 0L, org.y + cr.bottom);
    const POINT pos{sx - kOvW / 2, sy - kRingY};

    // What the compass shows.
    Target t = target_;
    if (t.has && t.player) {
      FurnAvatar a{};
      if (world_find(t.name, false, a)) { t.x = a.x; t.y = a.y; }
    }
    const dreamloc::Pos you = has_me ? dreamloc::Pos{me.x, me.y} : (has_cam ? dreamloc::Pos{cx, cy} : dreamloc::Pos{});
    const std::string sig = (t.has ? t.name + "|" + std::to_string(t.x) + "," + std::to_string(t.y) : std::string("-")) + "/" +
                            std::to_string(you.x) + "," + std::to_string(you.y) + "/" + std::to_string(colors_gen_);
    if (sig != last_sig_) {
      last_sig_ = sig;
      shown_ = t;
      shown_you_ = you;
      if (IsWindowVisible(overlay_)) InvalidateRect(overlay_, nullptr, FALSE);
    }
    if (pos.x != last_pos_.x || pos.y != last_pos_.y || !IsWindowVisible(overlay_)) {
      last_pos_ = pos;
      const bool was_hidden = !IsWindowVisible(overlay_);
      SetWindowPos(overlay_, nullptr, pos.x, pos.y, kOvW, kOvH, SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
      if (was_hidden) InvalidateRect(overlay_, nullptr, FALSE);
    }
  }
  void detect_view(HWND root) {
    RECT cr;
    GetClientRect(root, &cr);
    const long total = static_cast<long>(cr.right) * cr.bottom;
    long best = 0;
    RECT br{};
    for (HWND c = GetWindow(root, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
      if (!IsWindowVisible(c)) continue;
      RECT r;
      GetWindowRect(c, &r);
      MapWindowPoints(nullptr, root, reinterpret_cast<POINT*>(&r), 2);
      const long w = r.right - r.left, h = r.bottom - r.top, a = w * h;
      if (w >= 320 && h >= 240 && a < total * 98 / 100 && a > best) { best = a; br = r; }
    }
    if (best > 0) {
      view_x_ = (br.left + br.right) / 2;
      view_y_ = (br.top + br.bottom) / 2;
    } else {  // the game view fills the window: the map sits in its upper part
      view_x_ = cr.right / 2;
      view_y_ = cr.bottom * 40 / 100;
    }
  }
  void paint_overlay(HWND wnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(wnd, &ps);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, kOvW, kOvH);
    HGDIOBJ old = SelectObject(mem, bmp);
    RECT all{0, 0, kOvW, kOvH};
    HBRUSH bg = CreateSolidBrush(kKey);
    FillRect(mem, &all, bg);
    DeleteObject(bg);
    SetBkMode(mem, TRANSPARENT);
    HFONT font = CreateFontA(15, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Tahoma");
    HGDIOBJ oldfont = SelectObject(mem, font);

    const int cx = kOvW / 2, cy = kRingY;
    const auto ring = [&](int x, int y, int rad, int width, COLORREF line, COLORREF fill, bool filled) {
      HPEN p = CreatePen(PS_SOLID, width, safe(line));
      HBRUSH b = filled ? CreateSolidBrush(safe(fill)) : static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
      HGDIOBJ op = SelectObject(mem, p), ob = SelectObject(mem, b);
      Ellipse(mem, x - rad, y - rad, x + rad, y + rad);
      SelectObject(mem, op);
      SelectObject(mem, ob);
      DeleteObject(p);
      if (filled) DeleteObject(b);
    };
    ring(cx, cy, kRingR, 5, colors_[0], 0, false);  // the avatar stays visible in the middle: the ring is hollow
    ring(cx, cy, kRingR, 3, colors_[1], 0, false);

    const Target& t = shown_;
    std::string title = "No Dream Selected", dist, you = "You:    " + std::to_string(shown_you_.x) + " , " + std::to_string(shown_you_.y), them;
    if (t.has) {
      title = t.name;
      them = "Them: " + std::to_string(t.x) + " , " + std::to_string(t.y);
      const auto c = dreamloc::compute({t.x, t.y}, shown_you_);
      if (c.valid) {
        ring(cx + static_cast<int>(std::lround(c.ux * kRingR)), cy + static_cast<int>(std::lround(c.uy * kRingR)), 10, 2, colors_[2], colors_[3], true);
        dist = "Distance: " + std::to_string(c.distance);
      } else {
        dist = "Distance: 0";
      }
    }
    const auto text = [&](const std::string& s, int y, COLORREF fg, COLORREF shadow) {
      RECT r{0, y, kOvW, y + 18};
      RECT rs{1, y + 1, kOvW + 1, y + 19};
      SetTextColor(mem, safe(shadow));
      DrawTextA(mem, s.c_str(), -1, &rs, DT_CENTER | DT_SINGLELINE | DT_NOCLIP);
      SetTextColor(mem, safe(fg));
      DrawTextA(mem, s.c_str(), -1, &r, DT_CENTER | DT_SINGLELINE | DT_NOCLIP);
    };
    int y = kRingY + kRingR + 16;
    text(title, y, colors_[4], colors_[5]);
    y += 17;
    if (!dist.empty()) { text(dist, y, colors_[4], colors_[5]); y += 17; }
    text(you, y, colors_[6], colors_[7]);
    y += 17;
    if (!them.empty()) text(them, y, colors_[8], colors_[9]);

    BitBlt(dc, 0, 0, kOvW, kOvH, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldfont);
    DeleteObject(font);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(wnd, &ps);
  }

  // ---- favorites ------------------------------------------------------------------------------
  void open_faves() {
    if (fav_ && IsWindow(fav_)) { ShowWindow(fav_, SW_RESTORE); SetForegroundWindow(fav_); fill_faves(); return; }
    HINSTANCE inst = instance();
    reg(kFavClass, fav_proc, inst);
    fav_ = CreateWindowExA(WS_EX_TOOLWINDOW, kFavClass, "Favorite Dreams", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 520, 340,
                           main_, nullptr, inst, nullptr);
    if (fav_) furn::ui::skin(fav_, data_dir());
    fav_list_ = CreateWindowExA(WS_EX_CLIENTEDGE, WC_LISTVIEWA, "", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                0, 0, 10, 10, fav_, reinterpret_cast<HMENU>(IDC_LIST), inst, nullptr);
    ListView_SetExtendedListViewStyle(fav_list_, LVS_EX_FULLROWSELECT);
    const char* heads[] = {"Name", "Furc URL"};
    const int widths[] = {200, 280};
    for (int i = 0; i < 2; ++i) {
      LVCOLUMNA col{};
      col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
      col.pszText = const_cast<char*>(heads[i]);
      col.cx = widths[i];
      col.iSubItem = i;
      SendMessageA(fav_list_, LVM_INSERTCOLUMNA, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&col));
    }
    fav_close_ = CreateWindowExA(0, "BUTTON", "Close", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 10, 10, fav_,
                                 reinterpret_cast<HMENU>(FAV_CLOSE), inst, nullptr);
    SendMessageA(fav_close_, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    SendMessageA(fav_list_, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    fav_layout();
    fill_faves();
    ShowWindow(fav_, SW_SHOW);
    SetForegroundWindow(fav_);
  }
  void fav_layout() {
    RECT rc;
    GetClientRect(fav_, &rc);
    MoveWindow(fav_list_, 0, 0, rc.right, std::max(0, static_cast<int>(rc.bottom) - 40), TRUE);
    MoveWindow(fav_close_, rc.right - 90, rc.bottom - 34, 80, 26, TRUE);
  }
  void fill_faves() {
    ListView_DeleteAllItems(fav_list_);
    int i = 0;
    for (auto& f : faves_) set_row(fav_list_, i++, {f.name, f.url});
  }
  int fav_selected() const { return selected(fav_list_); }
  void fav_context(POINT screen) {
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, FAV_ENTER, "Enter Dream...");
    AppendMenuA(m, MF_STRING, FAV_DELETE, "Delete Dream From List...");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, FAV_CLEAR, "Clear Favorites List...");
    SetMenuDefaultItem(m, FAV_ENTER, FALSE);
    if (fav_selected() < 0) { EnableMenuItem(m, FAV_ENTER, MF_GRAYED); EnableMenuItem(m, FAV_DELETE, MF_GRAYED); }
    TrackPopupMenu(m, TPM_RIGHTBUTTON, screen.x, screen.y, 0, fav_, nullptr);
    DestroyMenu(m);
  }
  void fav_command(int id) {
    const int i = fav_selected();
    const bool ok = i >= 0 && static_cast<std::size_t>(i) < faves_.size();
    if (id == FAV_ENTER && ok) enter(faves_[static_cast<std::size_t>(i)].url);
    else if (id == FAV_DELETE && ok) {
      const auto& f = faves_[static_cast<std::size_t>(i)];
      if (MessageBoxA(fav_, ("Delete \"" + f.name + "\" from Favorites\n\nAre you sure? This is irreversible!").c_str(), "Warning",
                      MB_YESNO | MB_ICONWARNING) == IDYES) {
        faves_.erase(faves_.begin() + i);
        save_faves();
        fill_faves();
      }
    } else if (id == FAV_CLEAR) {
      if (MessageBoxA(fav_, "Clear the whole favorites list?\n\nAre you sure? This is irreversible!", "Warning", MB_YESNO | MB_ICONWARNING) == IDYES) {
        faves_.clear();
        save_faves();
        fill_faves();
      }
    } else if (id == FAV_CLOSE) DestroyWindow(fav_);
  }
  void fav_closed() { fav_ = fav_list_ = fav_close_ = nullptr; }
  void fav_activate() { fav_command(FAV_ENTER); }

  // ---- configuration ----------------------------------------------------------------------------
  void open_config() {
    if (cfg_ && IsWindow(cfg_)) { SetForegroundWindow(cfg_); return; }
    HINSTANCE inst = instance();
    reg(kCfgClass, cfg_proc, inst);
    RECT r{0, 0, 360, 330};
    const DWORD style = WS_CAPTION | WS_SYSMENU;
    AdjustWindowRect(&r, style, FALSE);
    cfg_ = CreateWindowExA(WS_EX_TOOLWINDOW, kCfgClass, "Configuration", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                           main_, nullptr, inst, nullptr);
    if (cfg_) furn::ui::skin(cfg_, data_dir());
    const auto mk = [&](const char* cls, const char* t, DWORD st, int x, int y, int w, int h, int id, DWORD ex = 0) {
      HWND c = CreateWindowExA(ex, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, w, h, cfg_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), inst, nullptr);
      SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
      return c;
    };
    mk("STATIC", "Pick a part of the compass, then Choose Color...", 0, 12, 10, 336, 16, 0);
    cfg_list_ = mk("LISTBOX", "", LBS_NOTIFY | WS_VSCROLL, 12, 30, 200, 180, CFG_LIST, WS_EX_CLIENTEDGE);
    for (int i = 0; i < kColorCount; ++i) SendMessageA(cfg_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(kColorNames[i]));
    SendMessageA(cfg_list_, LB_SETCURSEL, 0, 0);
    cfg_swatch_ = mk("STATIC", "", SS_NOTIFY, 226, 30, 120, 40, CFG_SWATCH, WS_EX_CLIENTEDGE);
    mk("BUTTON", "Choose Color...", BS_PUSHBUTTON, 226, 80, 120, 26, CFG_CHOOSE);
    mk("BUTTON", "Reset Colors", BS_PUSHBUTTON, 226, 114, 120, 26, CFG_RESET);
    mk("STATIC", "Move the compass on the game screen (it should sit on your avatar):", 0, 12, 224, 336, 16, 0);
    mk("BUTTON", "<", BS_PUSHBUTTON, 12, 246, 34, 26, CFG_LEFT);
    mk("BUTTON", ">", BS_PUSHBUTTON, 50, 246, 34, 26, CFG_RIGHT);
    mk("BUTTON", "^", BS_PUSHBUTTON, 88, 246, 34, 26, CFG_UP);
    mk("BUTTON", "v", BS_PUSHBUTTON, 126, 246, 34, 26, CFG_DOWN);
    mk("BUTTON", "Center", BS_PUSHBUTTON, 164, 246, 60, 26, CFG_CENTER);
    cfg_pos_ = mk("STATIC", "", 0, 232, 252, 120, 16, CFG_POS);
    mk("BUTTON", "Close", BS_DEFPUSHBUTTON, 266, 292, 80, 26, CFG_CLOSE);
    cfg_show_pos();
    ShowWindow(cfg_, SW_SHOW);
    SetForegroundWindow(cfg_);
  }
  void cfg_show_pos() { SetWindowTextA(cfg_pos_, ("offset " + std::to_string(off_x_) + ", " + std::to_string(off_y_)).c_str()); }
  int cfg_index() const { return std::max(0, static_cast<int>(SendMessageA(cfg_list_, LB_GETCURSEL, 0, 0))); }
  COLORREF swatch_color() const { return colors_[cfg_index()]; }
  void cfg_command(int id, int code) {
    const int step = (GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 8;
    if (id == CFG_LIST && code == LBN_SELCHANGE) InvalidateRect(cfg_swatch_, nullptr, TRUE);
    else if (id == CFG_CHOOSE || (id == CFG_SWATCH && code == STN_CLICKED)) {
      static COLORREF custom[16];
      CHOOSECOLORA cc{};
      cc.lStructSize = sizeof cc;
      cc.hwndOwner = cfg_;
      cc.rgbResult = colors_[cfg_index()];
      cc.lpCustColors = custom;
      cc.Flags = CC_RGBINIT | CC_FULLOPEN;
      if (ChooseColorA(&cc)) {
        colors_[cfg_index()] = cc.rgbResult;
        ++colors_gen_;
        save_settings();
        InvalidateRect(cfg_swatch_, nullptr, TRUE);
      }
    } else if (id == CFG_RESET) {
      for (int i = 0; i < kColorCount; ++i) colors_[i] = kDefaultColors[i];
      ++colors_gen_;
      save_settings();
      InvalidateRect(cfg_swatch_, nullptr, TRUE);
    } else if (id == CFG_LEFT || id == CFG_RIGHT || id == CFG_UP || id == CFG_DOWN || id == CFG_CENTER) {
      if (id == CFG_LEFT) off_x_ -= step;
      else if (id == CFG_RIGHT) off_x_ += step;
      else if (id == CFG_UP) off_y_ -= step;
      else if (id == CFG_DOWN) off_y_ += step;
      else { off_x_ = 88; off_y_ = -72; }
      save_settings();
      cfg_show_pos();
    } else if (id == CFG_CLOSE) DestroyWindow(cfg_);
  }
  void cfg_closed() { cfg_ = cfg_list_ = cfg_swatch_ = cfg_pos_ = nullptr; }
  HWND cfg_swatch() const { return cfg_swatch_; }

 private:
  static HINSTANCE instance() {
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&main_proc), &inst);
    return inst;
  }
  static void reg(const char* cls, WNDPROC proc, HINSTANCE inst) {
    WNDCLASSA wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = cls;
    RegisterClassA(&wc);  // fails harmlessly when already registered
  }
  void save_faves() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "favorites.txt", std::ios::binary | std::ios::trunc);
    f << dreamloc::serialize(faves_);
  }
  void save_settings() {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    std::ofstream f(dir_ / "colors.ini", std::ios::trunc);
    for (int i = 0; i < kColorCount; ++i) f << kColorKeys[i] << '=' << static_cast<unsigned long>(colors_[i]) << "\n";
    f << "OffsetX=" << off_x_ << "\nOffsetY=" << off_y_ << "\nCompass_On=" << (compass_on_ ? 1 : 0) << "\n";
  }

  // The fast timer runs while the camera animates or the compass is on screen.
  void sync_tick() {
    const bool want = enabled_ && (animating_ || compass_on_);
    if (want != tick_on_) { tick_on_ = want; fast_tick(want); }
  }
  void begin_hold(bool have_cam, int cx, int cy) {
    if (have_cam) { orig_x_ = cx; orig_y_ = cy; have_orig_ = true; }
    FurnAvatar me{};
    has_me_ = world_self(me);
    if (has_me_) { me_uid_ = me.uid; me_x_ = me.x; me_y_ = me.y; }
    key_capture(true);
    captured_ = true;
    cam_known_ = false;
  }
  void step(const std::string& dir) {
    const bool even = std::abs(cam_y_) % 2 == 0;
    if (dir == "NE") { --cam_y_; if (even) ++cam_x_; }
    else if (dir == "SW") { ++cam_y_; if (!even) --cam_x_; }
    else if (dir == "NW") { --cam_y_; if (!even) --cam_x_; }
    else if (dir == "SE") { ++cam_y_; if (even) ++cam_x_; }
  }
  void push_camera() {
    cam_known_ = true;
    send_to_client(furn::camera_line(cam_x_, cam_y_));
    reannounce_ms_ = 250;
  }
  // The game may not draw avatars far from where it was looking: tell it again about the ones near the new view.
  void reannounce(int cx, int cy) {
    cam_known_ = true;
    cam_x_ = cx;
    cam_y_ = cy;
    FurnAvatar me{};
    const bool has_me = world_self(me);
    for (const auto& a : world_avatars()) {
      if (has_me && a.uid == me.uid) continue;
      if (std::abs(a.x - cx) > 40 || std::abs(a.y - cy) > 40) continue;
      const std::string l = world_create_line(a.uid);
      if (!l.empty()) send_to_client(l);
    }
  }

  fs::path dir_;
  std::vector<Dream> dreams_;
  bool warned_ = false;
  std::vector<Player> players_;
  std::vector<dreamloc::Favorite> faves_;
  COLORREF colors_[kColorCount]{};
  unsigned colors_gen_ = 0;
  Target target_, shown_;
  dreamloc::Pos shown_you_{};
  std::string last_sig_;
  bool rebuilding_ = false, dirty_ = false, compass_on_ = true, enabled_ = true, tick_on_ = false;
  int players_ms_ = 0, off_x_ = 88, off_y_ = -72, view_x_ = 0, view_y_ = 0;
  DWORD view_stamp_ = 0;
  HWND view_root_ = nullptr;
  POINT last_pos_{-32000, -32000};
  // camera control
  Cam cam_ = Cam::Idle;
  bool animating_ = false, captured_ = false, have_orig_ = false, has_me_ = false, cam_known_ = false;
  int orig_x_ = 0, orig_y_ = 0, start_x_ = 0, start_y_ = 0, tx_ = 0, ty_ = 0, cam_x_ = 0, cam_y_ = 0, me_x_ = 0, me_y_ = 0, reannounce_ms_ = 0;
  unsigned me_uid_ = 0;
  double elapsed_ = 0;
  HWND main_ = nullptr, tab_ = nullptr, dreams_list_ = nullptr, players_list_ = nullptr, status_ = nullptr, btn_flight_ = nullptr, btn_reset_ = nullptr;
  HWND overlay_ = nullptr, fav_ = nullptr, fav_list_ = nullptr, fav_close_ = nullptr;
  HWND cfg_ = nullptr, cfg_list_ = nullptr, cfg_swatch_ = nullptr, cfg_pos_ = nullptr;
};

namespace {
LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_dl) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_SIZE: g_dl->layout(); return 0;
    case WM_COMMAND: g_dl->main_command(LOWORD(w)); return 0;
    case WM_NOTIFY: {
      auto* nh = reinterpret_cast<NMHDR*>(l);
      if (nh->code == NM_CUSTOMDRAW && (nh->idFrom == IDC_DREAMS || nh->idFrom == IDC_PLAYERS)) return g_dl->main_customdraw(reinterpret_cast<NMLVCUSTOMDRAW*>(l));
      g_dl->main_notify(nh);
      return 0;
    }
    case WM_GETMINMAXINFO: reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {420, 300}; return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_dl->main_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}

LRESULT CALLBACK overlay_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_PAINT && g_dl) { g_dl->paint_overlay(h); return 0; }
  if (m == WM_ERASEBKGND) return 1;
  if (m == WM_NCHITTEST) return HTTRANSPARENT;
  if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
  return DefWindowProcA(h, m, w, l);
}

LRESULT CALLBACK fav_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_dl) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_SIZE: g_dl->fav_layout(); return 0;
    case WM_COMMAND: g_dl->fav_command(LOWORD(w)); return 0;
    case WM_NOTIFY: {
      const auto* nh = reinterpret_cast<const NMHDR*>(l);
      if (nh->idFrom == IDC_LIST) {
        if (nh->code == NM_DBLCLK) g_dl->fav_activate();
        else if (nh->code == NM_RCLICK) { POINT p; GetCursorPos(&p); g_dl->fav_context(p); }
      }
      return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_dl->fav_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}

LRESULT CALLBACK cfg_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_dl) return DefWindowProcA(h, m, w, l);
  switch (m) {
    case WM_COMMAND: g_dl->cfg_command(LOWORD(w), HIWORD(w)); return 0;
    case WM_CTLCOLORSTATIC:
      if (reinterpret_cast<HWND>(l) == g_dl->cfg_swatch()) {
        static HBRUSH brush = nullptr;
        if (brush) DeleteObject(brush);
        brush = CreateSolidBrush(g_dl->swatch_color());
        return reinterpret_cast<LRESULT>(brush);
      }
      return DefWindowProcA(h, m, w, l);
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: g_dl->cfg_closed(); return 0;
    default: return DefWindowProcA(h, m, w, l);
  }
}
}  // namespace

FURN_DEFINE_MODULE(DreamLoc, "Dream Locator", "2.0.0", "Port of Dream Locator by Mercenary Enclave Productions, with Seek and Fly",
                   "Lists dreams and players, aims a compass at them on the game screen and flies the camera to them")
