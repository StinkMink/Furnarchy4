// Ferretgatchi: a Tamagotchi-style pocket pet. The case is a per-pixel-transparent window (no frame), the animals live in its screen.
// All the rules (needs, animations, commands) are in gatchi_logic.hpp; this file is the window, the art and the commands.
#include <windows.h>
#include <objidl.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "furn/module.hpp"
#include "gatchi_logic.hpp"
#include "gatchi_pack.hpp"
#include "gdip_dyn.hpp"

namespace fs = std::filesystem;
using namespace gatchi;

namespace {

namespace gp = furn::win;
constexpr int kPad = 3;  // transparent border added around every cell so scaling never clips or bleeds
constexpr UINT_PTR kTimerId = 1;
constexpr UINT kTimerMs = 66;  // ~15 frames a second

struct Cell {
  std::vector<UINT32> px;
  void* bmp = nullptr;
  int w = 0, h = 0;  // including the padding
  int base = 0;      // lowest opaque row (cell pixels from its top edge)
  double ax = 0;     // the point placed at the animal's position (cell pixels from its left edge)
  bool empty = true;
};
struct Sheet {
  const char* file;
  double x0, y0, sx, sy;  // grid origin and step
  int cw, ch;             // cell size
  const int (*cuts)[9] = nullptr;  // explicit frame windows (the together sheet)
  std::vector<Cell> cell[2];  // [0] as drawn (facing right), [1] mirrored
  double rowbase[6] = {};
  bool ok = false;
};

const char* const kSheetFiles[kSheets] = {"tamagotchi_sprite_sheet", "tamagotchi2_sprite_sheet", "tamagotchi3_rasterized", "tamagotchi4_rasterized",
                                          "bunny_rasterized",        "bunny2_rasterized",        "bunny3_rasterized",
                                          "playing_and_sleeping_rasterized_fixed"};

std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<std::size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

// whole file as bytes (empty if it can't be read); plain stdio, no iostream locale machinery
std::string read_file(const fs::path& p) {
  std::string out;
  FILE* f = _wfopen(p.c_str(), L"rb");
  if (!f) return out;
  char buf[65536];
  std::size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
  std::fclose(f);
  return out;
}

std::string lower(std::string s) {
  for (auto& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  return s;
}

}  // namespace

class Ferretgatchi final : public furn::Module {
 public:
  explicit Ferretgatchi(const FurnHost& h) : Module(h) {}

  void on_start() override {
    dir_ = fs::path(data_dir());
    std::error_code ec;
    fs::create_directories(dir_, ec);
    art_dir_ = fs::path(module_root());
    for (const char* c : {"feed", "play", "pet", "clean", "bath", "heal", "sleep", "ferret", "bunny", "gatchi"}) register_command(c);
    load_state();
    last_tick_ = GetTickCount64();
    last_save_ = last_tick_;
    enabled_ = true;
  }
  void on_stop() override {
    save_state();
    destroy_window();
  }
  void on_enable(bool e) override {
    enabled_ = e;
    if (!e) {
      save_state();  // paused: the clock stops, the window goes away
      hide();
    } else {
      last_tick_ = GetTickCount64();
    }
  }
  void on_disconnected() override { save_state(); }
  void on_tick(unsigned) override {
    if (!enabled_) return;
    ensure_window();
  }
  void on_configure() override {
    explain("<b>Ferretgatchi</b>: a pocket pet that lives in its own little case on your screen.\n"
            "@ferret and @bunny give you an egg (one of each at a time). Care for them with @feed, @play, @pet, @clean (droppings), @bath, @heal and @sleep; add ferret or bunny to pick one.\n"
            "Click the left button of the case for the status page, the middle button feeds, the right one plays. Right-click for everything else, drag the case to move it, "
            "and use the mouse wheel (or @gatchi size) to resize it.");
  }

  // ---- commands ----
  bool on_command(const std::vector<std::string_view>& argv) override {
    if (argv.empty()) return false;
    const std::string cmd = lower(std::string(argv[0]));
    std::string arg = argv.size() > 1 ? lower(std::string(argv[1])) : "";
    static const struct { const char* name; Verb v; } kVerbs[] = {{"feed", Verb::Feed}, {"play", Verb::Play}, {"pet", Verb::Pet}, {"clean", Verb::Clean},
                                                                    {"bath", Verb::Bath}, {"heal", Verb::Heal}, {"sleep", Verb::Sleep}};
    for (const auto& k : kVerbs) {
      if (cmd != k.name) continue;
      Verb v = k.v;
      int which = -1;
      if (v == Verb::Sleep && (arg == "off" || arg == "wake" || arg == "up")) { v = Verb::Wake; arg = argv.size() > 2 ? lower(std::string(argv[2])) : ""; }
      if (!arg.empty() && arg != "both" && arg != "all") {
        if (arg == "ferret") which = 0;
        else if (arg == "bunny" || arg == "rabbit") which = 1;
        else { explain("Use @" + cmd + " ferret, @" + cmd + " bunny, or just @" + cmd + " for both."); return true; }
      }
      do_action(v, which);
      return true;
    }
    if (cmd == "ferret" || cmd == "bunny") { pet_command(cmd == "ferret" ? Species::Ferret : Species::Bunny, argv); return true; }
    if (cmd == "gatchi") { gatchi_command(argv); return true; }
    return false;
  }

 private:
  // ============================================================================================================================
  // state
  // ============================================================================================================================
  fs::path state_path() const { return dir_ / "ferretgatchi.state"; }
  void load_state() {
    w_ = parse_state(read_file(state_path()), static_cast<std::uint64_t>(GetTickCount64()) * 2654435761ull + 1);
    if (w_.win_w < 160) w_.win_w = 480;
  }
  void save_state() {
    if (!state_loaded_ok()) return;
    std::error_code ec;
    fs::create_directories(dir_, ec);
    const fs::path tmp = dir_ / "ferretgatchi.state.tmp";
    {
      const std::string data = serialize(w_);
      if (FILE* f = _wfopen(tmp.c_str(), L"wb")) {
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
      }
    }
    fs::rename(tmp, state_path(), ec);
    if (ec) { fs::remove(state_path(), ec); fs::rename(tmp, state_path(), ec); }
    last_save_ = GetTickCount64();
  }
  bool state_loaded_ok() const { return !dir_.empty(); }

  // ============================================================================================================================
  // commands
  // ============================================================================================================================
  void do_action(Verb v, int which) {
    const std::string said = w_.act(v, which);
    if (!said.empty()) explain(said);
    save_state();
    render();
  }

  std::string status_text(const Pet& p) const {
    Out o;
    o << p.name << " the " << species_name(p.sp);
    if (!p.alive()) { o << ": an egg, it'll hatch soon."; return o.s; }
    o << " (" << life_stage(p) << "): Happiness " << static_cast<int>(p.happiness + 0.5) << "%, Hunger " << hunger_word(p.fullness) << " (" << static_cast<int>(p.fullness + 0.5)
      << "% full), Cleanliness " << static_cast<int>(p.clean + 0.5) << "%, Tiredness " << tired_word(p.energy) << " (" << static_cast<int>(100 - p.energy + 0.5) << "%), Age " << age_text(p.age_s);
    if (p.sick) o << ", unwell";
    if (p.asleep) o << ", asleep";
    if (!p.droppings.empty()) o << ", " << p.droppings.size() << (p.droppings.size() == 1 ? " dropping" : " droppings") << " to clean up";
    return o.s;
  }

  void pet_command(Species sp, const std::vector<std::string_view>& argv) {
    const std::string what = species_name(sp);
    Pet& p = w_.pet[World::idx(sp)];
    const std::string sub = argv.size() > 1 ? lower(std::string(argv[1])) : "";
    if (sub.empty()) {
      if (p.present()) { explain("You already have a " + what + ": " + status_text(p) + "\nOnly one of each at a time. (@" + what + " name <name>, @" + what + " release confirm)"); return; }
      w_.hatch_new(sp);
      explain("You found a " + what + " egg! It will hatch in a few minutes.");
      save_state();
      render();
      return;
    }
    if (sub == "status") { explain(p.present() ? status_text(p) : "No " + what + " yet. Type @" + what + " to get an egg."); return; }
    if (!p.present()) { explain("No " + what + " yet. Type @" + what + " to get an egg."); return; }
    if (sub == "name") {
      std::string n;
      for (std::size_t i = 2; i < argv.size(); ++i) { if (i > 2) n += ' '; n += std::string(argv[i]); }
      n = clean_name(n);
      if (n.empty()) { explain("Give it a name: @" + what + " name Fluffy"); return; }
      p.name = n;
      explain("Your " + what + " is now called " + n + ".");
      save_state();
      render();
      return;
    }
    if (sub == "release" || sub == "away") {
      if (argv.size() > 2 && lower(std::string(argv[2])) == "confirm") {
        const std::string n = p.name;
        w_.release(sp);
        explain(n + " has gone off to live in the wild. You can get a new egg any time.");
        save_state();
        render();
      } else {
        explain("This lets " + p.name + " go for good. Type @" + what + " release confirm to do it.");
      }
      return;
    }
    explain("Use @" + what + " (egg), @" + what + " status, @" + what + " name <name> or @" + what + " release confirm.");
  }

  void gatchi_command(const std::vector<std::string_view>& argv) {
    const std::string sub = argv.size() > 1 ? lower(std::string(argv[1])) : "";
    if (sub.empty() || sub == "help") {
      explain("<b>Ferretgatchi</b>\n"
              "@ferret / @bunny: get an egg.  @feed @play @pet @clean @bath @heal @sleep [ferret|bunny].\n"
              "@gatchi status, @gatchi size <160-1200>, @gatchi screen on|off, @gatchi pos reset.");
      return;
    }
    if (sub == "status") {
      bool any = false;
      for (const Pet& p : w_.pet) if (p.present()) { explain(status_text(p)); any = true; }
      if (!any) explain("No pets yet. Type @ferret or @bunny to get an egg.");
      return;
    }
    if (sub == "size" && argv.size() > 2) {
      const int n = std::atoi(std::string(argv[2]).c_str());
      if (n < 160 || n > 1200) { explain("Size is the case's width in pixels, 160 to 1200."); return; }
      set_size(n);
      return;
    }
    if (sub == "screen") {
      const std::string a = argv.size() > 2 ? lower(std::string(argv[2])) : "";
      w_.screen_bg = a.empty() ? !w_.screen_bg : a == "on";
      explain(std::string("The screen backdrop is ") + (w_.screen_bg ? "on." : "off (see-through)."));
      save_state();
      render();
      return;
    }
    if (sub == "pos" || sub == "position") { reset_position(); explain("The case is back at the corner of the game window."); return; }
    explain("Unknown option. Try @gatchi help.");
  }

  // ============================================================================================================================
  // art
  // ============================================================================================================================
  // Decodes the first embedded image of an SVG into premultiplied BGRA pixels.
  bool load_svg_pixels(const fs::path& file, std::vector<UINT32>& px, int& w, int& h) {
    if (pack_.empty() && !fga_read(read_file(art_dir_ / "ferretgatchi.fga"), pack_)) return false;
    const auto it = pack_.find(file.string());
    if (it == pack_.end()) return false;
    const std::string& data = it->second;
    auto& G = gp::gdip();
    if (!G.load()) return false;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, data.size());
    if (!mem) return false;
    void* dst = GlobalLock(mem);
    std::memcpy(dst, data.data(), data.size());
    GlobalUnlock(mem);
    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(mem, TRUE, &stream) != S_OK) { GlobalFree(mem); return false; }
    void* src = nullptr;
    bool ok = false;
    if (G.GdipCreateBitmapFromStream(stream, &src) == 0 && src) {
      UINT uw = 0, uh = 0;
      G.GdipGetImageWidth(src, &uw);
      G.GdipGetImageHeight(src, &uh);
      w = static_cast<int>(uw);
      h = static_cast<int>(uh);
      if (w > 0 && h > 0 && w < 8192 && h < 8192) {
        px.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0u);
        void* dbmp = nullptr;
        if (G.GdipCreateBitmapFromScan0(w, h, w * 4, gp::kPixelFormat32bppPARGB, reinterpret_cast<BYTE*>(px.data()), &dbmp) == 0 && dbmp) {
          void* g = nullptr;
          if (G.GdipGetImageGraphicsContext(dbmp, &g) == 0 && g) {
            G.GdipGraphicsClear(g, 0);
            G.GdipSetInterpolationMode(g, 5);  // nearest: a straight 1:1 copy
            G.GdipSetPixelOffsetMode(g, 4);
            ok = G.GdipDrawImageRectRect(g, src, 0, 0, static_cast<float>(w), static_cast<float>(h), 0, 0, static_cast<float>(w), static_cast<float>(h), gp::kUnitPixel, nullptr, nullptr, nullptr) == 0;
            G.GdipDeleteGraphics(g);
          }
          G.GdipDisposeImage(dbmp);
        }
      }
      G.GdipDisposeImage(src);
    }
    stream->Release();
    return ok;
  }

  bool load_art() {
    if (art_tried_) return art_ok_;
    art_tried_ = true;
    auto& G = gp::gdip();
    if (!G.load()) { art_error_ = "GDI+ is not available."; return false; }
    int w = 0, h = 0;
    if (!load_svg_pixels(fs::path("main window"), case_px_, w, h)) { art_error_ = "ferretgatchi.fga is missing or damaged"; return false; }
    case_w_ = w;
    case_h_ = h;
    G.GdipCreateBitmapFromScan0(w, h, w * 4, gp::kPixelFormat32bppPARGB, reinterpret_cast<BYTE*>(case_px_.data()), &case_src_);
    if (!load_svg_pixels(fs::path("poop"), poop_px_, poop_w_, poop_h_)) { art_error_ = "ferretgatchi.fga is missing or damaged"; return false; }
    G.GdipCreateBitmapFromScan0(poop_w_, poop_h_, poop_w_ * 4, gp::kPixelFormat32bppPARGB, reinterpret_cast<BYTE*>(poop_px_.data()), &poop_bmp_);
    for (int s = 0; s < kSheets; ++s) {
      Sheet& sh = sheets_[s];
      sh.file = kSheetFiles[s];
      if (s == kDuoSheet) { sh.x0 = 0; sh.y0 = 0; sh.sx = kDuoCellW; sh.sy = kDuoRowH; sh.cw = 112; sh.ch = 112; sh.cuts = kDuoCuts; }
      else { sh.x0 = 22; sh.y0 = 15; sh.sx = 107; sh.sy = 107; sh.cw = 107; sh.ch = 107; }
      std::vector<UINT32> m;
      int mw = 0, mh = 0;
      if (!load_svg_pixels(fs::path(sh.file), m, mw, mh)) { art_error_ = std::string("ferretgatchi.fga is missing or damaged (") + sh.file + ")"; return false; }
      cut_sheet(sh, m, mw, mh);
      sh.ok = true;
    }
    art_ok_ = true;
    return true;
  }

  void cut_sheet(Sheet& sh, const std::vector<UINT32>& m, int mw, int mh) {
    auto& G = gp::gdip();
    for (int mir = 0; mir < 2; ++mir) sh.cell[mir].assign(48, Cell{});
    double bases[6][8];
    int counts[6] = {};
    for (int r = 0; r < 6; ++r) {
      for (int c = 0; c < 8; ++c) {
        const bool duo = sh.cuts != nullptr;
        const int sx0 = duo ? sh.cuts[r][c] : static_cast<int>(sh.x0 + sh.sx * c + 0.5), sy0 = duo ? kDuoRows[r] : static_cast<int>(sh.y0 + sh.sy * r + 0.5);
        const int chei = duo ? kDuoRows[r + 1] - kDuoRows[r] : sh.ch;
        const int cwid = duo ? sh.cuts[r][c + 1] - sh.cuts[r][c] : sh.cw;
        Cell& a = sh.cell[0][static_cast<std::size_t>(r * 8 + c)];
        Cell& b = sh.cell[1][static_cast<std::size_t>(r * 8 + c)];
        a.w = b.w = cwid + 2 * kPad;
        a.h = b.h = chei + 2 * kPad;
        a.ax = duo ? kDuoCellW * (c + 0.5) - sx0 : cwid / 2.0;
        b.ax = cwid - a.ax;
        a.px.assign(static_cast<std::size_t>(a.w) * static_cast<std::size_t>(a.h), 0u);
        b.px = a.px;
        int base = -1;
        for (int y = 0; y < chei; ++y) {
          for (int x = 0; x < cwid; ++x) {
            const int X = sx0 + x, Y = sy0 + y;
            if (X < 0 || Y < 0 || X >= mw || Y >= mh) continue;
            const UINT32 v = m[static_cast<std::size_t>(Y) * static_cast<std::size_t>(mw) + static_cast<std::size_t>(X)];
            if ((v >> 24) == 0) continue;
            a.px[static_cast<std::size_t>(y + kPad) * static_cast<std::size_t>(a.w) + static_cast<std::size_t>(x + kPad)] = v;
            b.px[static_cast<std::size_t>(y + kPad) * static_cast<std::size_t>(a.w) + static_cast<std::size_t>(cwid - 1 - x + kPad)] = v;
            if ((v >> 24) > 40) base = std::max(base, y + 1);
          }
        }
        a.base = b.base = base < 0 ? 0 : base;
        a.empty = b.empty = base < 0;
        G.GdipCreateBitmapFromScan0(a.w, a.h, a.w * 4, gp::kPixelFormat32bppPARGB, reinterpret_cast<BYTE*>(a.px.data()), &a.bmp);
        G.GdipCreateBitmapFromScan0(b.w, b.h, b.w * 4, gp::kPixelFormat32bppPARGB, reinterpret_cast<BYTE*>(b.px.data()), &b.bmp);
        if (!a.empty) bases[r][counts[r]++] = a.base;
      }
    }
    // feet of every frame in a row stand on one line: the median lowest row (jumping frames are higher, never lower)
    for (int r = 0; r < 6; ++r) {
      if (counts[r] == 0) { sh.rowbase[r] = sh.ch; continue; }
      std::sort(bases[r], bases[r] + counts[r]);
      sh.rowbase[r] = bases[r][counts[r] / 2];
    }
  }

  // ============================================================================================================================
  // window
  // ============================================================================================================================
  static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    Ferretgatchi* self = nullptr;
    if (m == WM_NCCREATE) {
      self = static_cast<Ferretgatchi*>(reinterpret_cast<CREATESTRUCTA*>(lp)->lpCreateParams);
      SetWindowLongPtrA(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
      self = reinterpret_cast<Ferretgatchi*>(GetWindowLongPtrA(h, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcA(h, m, wp, lp);
    try {
      return self->on_message(h, m, wp, lp);
    } catch (...) {
      return DefWindowProcA(h, m, wp, lp);
    }
  }

  [[nodiscard]] int win_h() const { return static_cast<int>(std::lround(static_cast<double>(w_.win_w) * kCaseH / kCaseW)); }
  [[nodiscard]] double m2p() const { return static_cast<double>(w_.win_w) / kCaseW; }

  HWND owner_root() const {
    HWND c = static_cast<HWND>(client_window());
    if (!c || !IsWindow(c)) return nullptr;
    HWND r = GetAncestor(c, GA_ROOT);
    return r ? r : c;
  }

  bool client_running() const {
    HWND r = owner_root();
    return r && IsWindowVisible(r) && !IsIconic(r);
  }

  void ensure_window() {
    HWND root = owner_root();
    if (!root) { hide(); return; }
    if (win_ && root != owner_) destroy_window();  // the game was restarted
    if (!win_) {
      if (!create_window(root)) return;
    }
    if (client_running()) show();
    else hide();
  }

  bool create_window(HWND root) {
    if (!load_art()) {
      if (!art_error_reported_) { art_error_reported_ = true; speak("[f] Ferretgatchi can't start: " + art_error_, true); }
      return false;
    }
    HINSTANCE inst = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&Ferretgatchi::wnd_proc), &inst);
    if (!class_registered_) {
      WNDCLASSEXA wc{};
      wc.cbSize = sizeof wc;
      wc.lpfnWndProc = &Ferretgatchi::wnd_proc;
      wc.hInstance = inst;
      wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
      wc.lpszClassName = "FurnFerretgatchi";
      RegisterClassExA(&wc);
      class_registered_ = true;
      class_inst_ = inst;
    }
    const int W = w_.win_w, H = win_h();
    int x = static_cast<int>(w_.win_x), y = static_cast<int>(w_.win_y);
    RECT rr{};
    GetWindowRect(root, &rr);
    if (w_.win_x < 0 || w_.win_y < 0 || !on_a_monitor(x, y, W, H)) {
      x = rr.right - W - 30;
      y = rr.top + 60;
      keep_on_screen(x, y, W, H);
      w_.win_x = x;
      w_.win_y = y;
    }
    win_ = CreateWindowExA(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, "FurnFerretgatchi", "Ferretgatchi", WS_POPUP, x, y, W, H, root, nullptr, inst, this);
    if (!win_) return false;
    owner_ = root;
    last_tick_ = GetTickCount64();
    SetTimer(win_, kTimerId, kTimerMs, nullptr);
    render();
    return true;
  }

  static bool on_a_monitor(int x, int y, int w, int h) {
    POINT p{x + w / 2, y + h / 2};
    return MonitorFromPoint(p, MONITOR_DEFAULTTONULL) != nullptr;
  }
  static void keep_on_screen(int& x, int& y, int w, int h) {
    POINT p{x + w / 2, y + h / 2};
    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    if (!mon || !GetMonitorInfoA(mon, &mi)) return;
    x = std::clamp(x, static_cast<int>(mi.rcWork.left), std::max(static_cast<int>(mi.rcWork.left), static_cast<int>(mi.rcWork.right) - w));
    y = std::clamp(y, static_cast<int>(mi.rcWork.top), std::max(static_cast<int>(mi.rcWork.top), static_cast<int>(mi.rcWork.bottom) - h));
  }

  void show() {
    if (!win_ || visible_) return;
    ShowWindow(win_, SW_SHOWNOACTIVATE);
    visible_ = true;
    last_tick_ = GetTickCount64();
    render();
  }
  void hide() {
    if (win_ && visible_) ShowWindow(win_, SW_HIDE);
    visible_ = false;
  }
  void destroy_window() {
    free_dib();
    if (win_) {
      KillTimer(win_, kTimerId);
      DestroyWindow(win_);
    }
    win_ = nullptr;
    owner_ = nullptr;
    visible_ = false;
    if (class_registered_) {
      UnregisterClassA("FurnFerretgatchi", class_inst_);
      class_registered_ = false;
    }
  }

  void reset_position() {
    w_.win_x = w_.win_y = -1;
    if (!win_) return;
    RECT rr{};
    GetWindowRect(owner_, &rr);
    int x = rr.right - w_.win_w - 30, y = rr.top + 60;
    keep_on_screen(x, y, w_.win_w, win_h());
    w_.win_x = x;
    w_.win_y = y;
    SetWindowPos(win_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    save_state();
  }

  void set_size(int width) {
    width = std::clamp(width, 160, 1200);
    if (width == w_.win_w) return;
    RECT r{};
    int cx = 0, cy = 0;
    if (win_ && GetWindowRect(win_, &r)) { cx = (r.left + r.right) / 2; cy = (r.top + r.bottom) / 2; }
    w_.win_w = width;
    if (win_) {
      int x = cx - width / 2, y = cy - win_h() / 2;
      keep_on_screen(x, y, width, win_h());
      w_.win_x = x;
      w_.win_y = y;
      SetWindowPos(win_, nullptr, x, y, width, win_h(), SWP_NOZORDER | SWP_NOACTIVATE);
      free_dib();
    }
    save_state();
    render();
  }

  // ---- messages ----
  LRESULT on_message(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
      case WM_TIMER:
        if (wp == kTimerId) tick_window();
        return 0;
      case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
      case WM_ERASEBKGND: return 1;
      case WM_NCHITTEST: {
        POINT p{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        RECT r{};
        GetWindowRect(h, &r);
        const double mx = (p.x - r.left) / m2p(), my = (p.y - r.top) / m2p();
        if (button_at(mx, my) >= 0 || in_screen(mx, my)) return HTCLIENT;
        return HTCAPTION;  // the rest of the case drags the whole thing
      }
      case WM_LBUTTONDOWN: {
        const double mx = static_cast<short>(LOWORD(lp)) / m2p(), my = static_cast<short>(HIWORD(lp)) / m2p();
        pressed_ = button_at(mx, my);
        click_in_screen_ = pressed_ < 0 && in_screen(mx, my);
        SetCapture(h);
        render();
        return 0;
      }
      case WM_LBUTTONUP: {
        if (GetCapture() == h) ReleaseCapture();
        const double mx = static_cast<short>(LOWORD(lp)) / m2p(), my = static_cast<short>(HIWORD(lp)) / m2p();
        const int b = pressed_;
        const bool screen = click_in_screen_;
        pressed_ = -1;
        click_in_screen_ = false;
        if (b >= 0 && button_at(mx, my) == b) press_button(b);
        else if (screen && in_screen(mx, my)) click_screen(mx, my);
        render();
        return 0;
      }
      case WM_RBUTTONUP: context_menu(h); return 0;
      case WM_MOUSEWHEEL: {
        const int steps = GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
        if (steps != 0) set_size(static_cast<int>(std::lround(w_.win_w * std::pow(1.07, steps))));
        return 0;
      }
      case WM_EXITSIZEMOVE: remember_position(); return 0;
      case WM_DESTROY: return 0;
      default: break;
    }
    return DefWindowProcA(h, m, wp, lp);
  }

  void remember_position() {
    RECT r{};
    if (win_ && GetWindowRect(win_, &r)) {
      w_.win_x = r.left;
      w_.win_y = r.top;
      save_state();
    }
  }

  void press_button(int b) {
    if (b == 0) { view_status_ = !view_status_; return; }
    view_status_ = false;
    do_action(b == 1 ? Verb::Feed : Verb::Play, -1);
  }

  void click_screen(double mx, double my) {
    if (view_status_) { view_status_ = false; return; }
    // a click on an animal pets it
    int best = -1;
    double bestd = 1e9;
    for (int i = 0; i < 2; ++i) {
      const Pet& p = w_.pet[i];
      if (!p.present() || w_.anim[i].hidden) continue;
      const double cx = kHoleX0 + w_.anim[i].x * kHoleW;
      const double d = std::fabs(mx - cx);
      if (d < 120 && my > kFloorY - 270 && my < kFloorY + 20 && d < bestd) { best = i; bestd = d; }
    }
    if (w_.duo.playing && std::fabs(mx - (kHoleX0 + w_.duo.cx * kHoleW)) < 200) { do_action(Verb::Pet, -1); return; }
    if (best >= 0) do_action(Verb::Pet, best);
  }

  void context_menu(HWND h) {
    HMENU m = CreatePopupMenu();
    HMENU sizes = CreatePopupMenu();
    enum { kStatus = 1, kFeed, kPlay, kPet, kClean, kBath, kHeal, kSleep, kWake, kFerret, kBunny, kSmall = 20, kMedium, kLarge, kHuge, kBg, kReset };
    AppendMenuA(m, MF_STRING | (view_status_ ? MF_CHECKED : 0), kStatus, "Status page");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(m, MF_STRING, kFeed, "Feed");
    AppendMenuA(m, MF_STRING, kPlay, "Play");
    AppendMenuA(m, MF_STRING, kPet, "Pet");
    AppendMenuA(m, MF_STRING, kClean, "Clean up droppings");
    AppendMenuA(m, MF_STRING, kBath, "Bath");
    AppendMenuA(m, MF_STRING, kHeal, "Heal");
    AppendMenuA(m, MF_STRING, kSleep, "Sleep");
    AppendMenuA(m, MF_STRING, kWake, "Wake up");
    AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
    if (!w_.pet[0].present()) AppendMenuA(m, MF_STRING, kFerret, "Get a ferret egg");
    if (!w_.pet[1].present()) AppendMenuA(m, MF_STRING, kBunny, "Get a bunny egg");
    AppendMenuA(sizes, MF_STRING | (w_.win_w == 360 ? MF_CHECKED : 0), kSmall, "Small");
    AppendMenuA(sizes, MF_STRING | (w_.win_w == 480 ? MF_CHECKED : 0), kMedium, "Medium");
    AppendMenuA(sizes, MF_STRING | (w_.win_w == 640 ? MF_CHECKED : 0), kLarge, "Large");
    AppendMenuA(sizes, MF_STRING | (w_.win_w == 800 ? MF_CHECKED : 0), kHuge, "Huge");
    AppendMenuA(m, MF_POPUP, reinterpret_cast<UINT_PTR>(sizes), "Size (or use the mouse wheel)");
    AppendMenuA(m, MF_STRING | (w_.screen_bg ? MF_CHECKED : 0), kBg, "Screen backdrop");
    AppendMenuA(m, MF_STRING, kReset, "Reset position");
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(h);
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, nullptr);
    PostMessageA(h, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
      case kStatus: view_status_ = !view_status_; break;
      case kFeed: view_status_ = false; do_action(Verb::Feed, -1); break;
      case kPlay: view_status_ = false; do_action(Verb::Play, -1); break;
      case kPet: do_action(Verb::Pet, -1); break;
      case kClean: do_action(Verb::Clean, -1); break;
      case kBath: do_action(Verb::Bath, -1); break;
      case kHeal: do_action(Verb::Heal, -1); break;
      case kSleep: do_action(Verb::Sleep, -1); break;
      case kWake: do_action(Verb::Wake, -1); break;
      case kFerret: pet_command(Species::Ferret, {"ferret"}); break;
      case kBunny: pet_command(Species::Bunny, {"bunny"}); break;
      case kSmall: set_size(360); break;
      case kMedium: set_size(480); break;
      case kLarge: set_size(640); break;
      case kHuge: set_size(800); break;
      case kBg: w_.screen_bg = !w_.screen_bg; save_state(); break;
      case kReset: reset_position(); break;
      default: break;
    }
    render();
  }

  // ---- the clock ----
  void tick_window() {
    const ULONGLONG now = GetTickCount64();
    double dt = static_cast<double>(now - last_tick_);
    last_tick_ = now;
    // paused whenever the module is off or the game isn't running: no catching up afterwards either
    if (!enabled_ || !visible_ || !client_running()) return;
    dt = std::min(dt, 1000.0);
    std::string said;
    sim_acc_ += dt / 1000.0;
    if (sim_acc_ >= 0.5) {
      w_.sim(sim_acc_, &said);
      sim_acc_ = 0;
    }
    const auto out = w_.step(dt);
    for (int i = 0; i < 2; ++i) if (out.hatched[i]) said += w_.pet[i].name + " hatched! Say hello with @pet. ";
    if (!said.empty()) explain(said);
    if (now - last_save_ > 15000) save_state();
    render();
  }

  // ============================================================================================================================
  // drawing
  // ============================================================================================================================
  void free_dib() {
    auto& G = gp::gdip();
    if (dib_bmp_) { G.GdipDisposeImage(dib_bmp_); dib_bmp_ = nullptr; }
    if (dib_) { SelectObject(mem_dc_, old_bm_); DeleteObject(dib_); dib_ = nullptr; }
    if (mem_dc_) { DeleteDC(mem_dc_); mem_dc_ = nullptr; }
    if (scaled_bmp_) { G.GdipDisposeImage(scaled_bmp_); scaled_bmp_ = nullptr; }
    scaled_px_.clear();
    scaled_w_ = 0;
    bits_ = nullptr;
  }

  bool ensure_dib() {
    const int W = w_.win_w, H = win_h();
    if (dib_ && dib_w_ == W && dib_h_ == H) return true;
    free_dib();
    auto& G = gp::gdip();
    HDC scr = GetDC(nullptr);
    mem_dc_ = CreateCompatibleDC(scr);
    ReleaseDC(nullptr, scr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    dib_ = CreateDIBSection(mem_dc_, &bi, DIB_RGB_COLORS, &bits_, nullptr, 0);
    if (!dib_ || !bits_) { free_dib(); return false; }
    old_bm_ = SelectObject(mem_dc_, dib_);
    dib_w_ = W;
    dib_h_ = H;
    if (G.GdipCreateBitmapFromScan0(W, H, W * 4, gp::kPixelFormat32bppPARGB, static_cast<BYTE*>(bits_), &dib_bmp_) != 0) { free_dib(); return false; }
    // the case, scaled once for this size
    scaled_px_.assign(static_cast<std::size_t>(W) * static_cast<std::size_t>(H), 0u);
    if (G.GdipCreateBitmapFromScan0(W, H, W * 4, gp::kPixelFormat32bppPARGB, reinterpret_cast<BYTE*>(scaled_px_.data()), &scaled_bmp_) == 0) {
      void* g = nullptr;
      if (G.GdipGetImageGraphicsContext(scaled_bmp_, &g) == 0 && g) {
        G.GdipGraphicsClear(g, 0);
        G.GdipSetInterpolationMode(g, 7);  // high-quality bicubic
        G.GdipSetPixelOffsetMode(g, 4);
        G.GdipDrawImageRectRect(g, case_src_, 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 0, static_cast<float>(case_w_), static_cast<float>(case_h_), gp::kUnitPixel, nullptr, nullptr, nullptr);
        G.GdipDeleteGraphics(g);
      }
    }
    return true;
  }

  // drawing helpers (g = a GDI+ graphics for the frame)
  void fill_round(void* g, double x, double y, double w, double h, double r, UINT32 col) {
    auto& G = gp::gdip();
    void *path = nullptr, *brush = nullptr;
    r = std::min({r, w / 2, h / 2});
    const int d = std::max(1, static_cast<int>(std::lround(2 * r)));
    const int ix = static_cast<int>(std::lround(x)), iy = static_cast<int>(std::lround(y)), iw = static_cast<int>(std::lround(w)), ih = static_cast<int>(std::lround(h));
    if (G.GdipCreatePath(0, &path) != 0) return;
    G.GdipAddPathArcI(path, ix, iy, d, d, 180, 90);
    G.GdipAddPathArcI(path, ix + iw - d, iy, d, d, 270, 90);
    G.GdipAddPathArcI(path, ix + iw - d, iy + ih - d, d, d, 0, 90);
    G.GdipAddPathArcI(path, ix, iy + ih - d, d, d, 90, 90);
    G.GdipClosePathFigure(path);
    if (G.GdipCreateSolidFill(col, &brush) == 0) {
      G.GdipFillPath(g, brush, path);
      G.GdipDeleteBrush(brush);
    }
    G.GdipDeletePath(path);
  }

  void text(void* g, const std::wstring& s, double x, double y, double w, double h, double px, bool bold, UINT32 col, int halign) {
    auto& G = gp::gdip();
    void *fam = nullptr, *font = nullptr, *fmt = nullptr, *brush = nullptr;
    if (G.GdipCreateFontFamilyFromName(L"Segoe UI", nullptr, &fam) != 0 && G.GdipCreateFontFamilyFromName(L"Arial", nullptr, &fam) != 0) return;
    if (G.GdipCreateFont(fam, static_cast<float>(px), bold ? 1 : 0, gp::kUnitPixel, &font) == 0 && G.GdipCreateStringFormat(0, 0, &fmt) == 0 &&
        G.GdipCreateSolidFill(col, &brush) == 0) {
      G.GdipSetStringFormatAlign(fmt, halign);
      G.GdipSetStringFormatLineAlign(fmt, 1);
      const gp::GpRectF box{static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h)};
      G.GdipDrawString(g, s.c_str(), -1, font, &box, fmt, brush);
    }
    if (brush) G.GdipDeleteBrush(brush);
    if (fmt) G.GdipDeleteStringFormat(fmt);
    if (font) G.GdipDeleteFont(font);
    G.GdipDeleteFontFamily(fam);
  }

  // one animation cell. cx/floor are in master space; scale = master pixels per sheet pixel
  void draw_cell(void* g, int sheet, int row, int col, bool mirror, double cx, double floor_y, double scale, double dx) {
    if (sheet < 0 || sheet >= kSheets || !sheets_[sheet].ok) return;
    const Sheet& sh = sheets_[sheet];
    const Cell& c = sh.cell[mirror ? 1 : 0][static_cast<std::size_t>(row * 8 + col)];
    if (c.empty || !c.bmp) return;
    const double s = m2p();
    const double left = (cx + dx - (c.ax + kPad) * scale) * s;
    const double top = (floor_y - (sh.rowbase[row] + kPad) * scale) * s;
    gp::gdip().GdipDrawImageRectRect(g, c.bmp, static_cast<float>(left), static_cast<float>(top), static_cast<float>(c.w * scale * s), static_cast<float>(c.h * scale * s), 0, 0,
                                     static_cast<float>(c.w), static_cast<float>(c.h), gp::kUnitPixel, nullptr, nullptr, nullptr);
  }

  void draw_dropping(void* g, double fx) {
    const double s = m2p();
    const double wd = kDropW * s, hd = kDropW * poop_h_ / poop_w_ * s;
    const double cx = (kHoleX0 + fx * kHoleW) * s;
    gp::gdip().GdipDrawImageRectRect(g, poop_bmp_, static_cast<float>(cx - wd / 2), static_cast<float>(kFloorY * s - hd), static_cast<float>(wd), static_cast<float>(hd), 0, 0,
                                     static_cast<float>(poop_w_), static_cast<float>(poop_h_), gp::kUnitPixel, nullptr, nullptr, nullptr);
  }

  void draw_pet(void* g, int i) {
    const Pet& p = w_.pet[i];
    const Anim& a = w_.anim[i];
    if (!p.present() || a.hidden) return;
    const Frame& f = anim_frame(a, p.sp);
    draw_cell(g, f.sheet, f.row, f.col, !a.right, kHoleX0 + a.x * kHoleW, kFloorY, kSpritePx * p.growth(), f.dx);
  }

  void draw_duo(void* g) {
    const DuoDef& d = duo_def(w_.duo.kind);
    const Frame& f = d.f[static_cast<std::size_t>(std::clamp(w_.duo.idx, 0, static_cast<int>(d.f.size()) - 1))];
    const double gr = (w_.pet[0].growth() + w_.pet[1].growth()) / 2;
    draw_cell(g, f.sheet, f.row, f.col, false, kHoleX0 + w_.duo.cx * kHoleW, kFloorY, kSpritePx * kDuoBoost * gr, 0);
  }

  static UINT32 bar_color(double v) { return v > 55 ? gp::argb(255, 0x5CC46B) : v > 28 ? gp::argb(255, 0xE6B84A) : gp::argb(255, 0xE0605A); }

  void draw_status(void* g) {
    const double s = m2p();
    auto M = [&](double v) { return v * s; };
    fill_round(g, M(kHoleX0 + 6), M(kHoleY0 + 6), M(kHoleW - 12), M(kHoleH - 12), M(34), gp::argb(238, 0x13202E));
    std::vector<int> shown;
    for (int i = 0; i < 2; ++i) if (w_.pet[i].present()) shown.push_back(i);
    if (shown.empty()) {
      text(g, L"No pet yet", M(kHoleX0), M(kHoleY0 + 40), M(kHoleW), M(60), M(38), true, gp::argb(255, 0xFFFFFF), 1);
      text(g, L"Type @ferret or @bunny", M(kHoleX0), M(kHoleY0 + 110), M(kHoleW), M(44), M(30), false, gp::argb(255, 0xC8D4E0), 1);
      return;
    }
    const double secH = (kHoleH - 24) / static_cast<double>(shown.size());
    for (std::size_t n = 0; n < shown.size(); ++n) {
      const Pet& p = w_.pet[shown[n]];
      const double top = kHoleY0 + 14 + secH * static_cast<double>(n);
      const double lx = kHoleX0 + 34, rx = kHoleX1 - 34;
      const std::wstring title = widen(p.name) + (p.sp == Species::Ferret ? L"  (ferret)" : L"  (bunny)");
      text(g, title, M(lx), M(top), M(rx - lx - 150), M(48), M(36), true, gp::argb(255, 0xFFFFFF), 0);
      text(g, widen(life_stage(p)), M(rx - 150), M(top), M(150), M(48), M(30), false, gp::argb(255, 0x9FB4C8), 2);
      if (!p.alive()) {
        text(g, L"Still an egg... it will hatch soon.", M(lx), M(top + 70), M(rx - lx), M(50), M(30), false, gp::argb(255, 0xC8D4E0), 0);
        continue;
      }
      struct Row { const wchar_t* label; double v; std::wstring note; double good; };  // bar length, text, how "good" it is (colour)
      const Row rows[4] = {{L"Happiness", p.happiness, widen(std::to_string(static_cast<int>(p.happiness + 0.5))) + L"%", p.happiness},
                           {L"Hunger", p.fullness, widen(hunger_word(p.fullness)), p.fullness},
                           {L"Cleanliness", p.clean, widen(std::to_string(static_cast<int>(p.clean + 0.5))) + L"%", p.clean},
                           {L"Tiredness", 100 - p.energy, widen(tired_word(p.energy)), p.energy}};
      double y = top + 58;
      for (const Row& r : rows) {
        text(g, r.label, M(lx), M(y), M(190), M(36), M(27), false, gp::argb(255, 0xE6EDF4), 0);
        const double bx = lx + 196, bw = rx - bx - 118;
        fill_round(g, M(bx), M(y + 8), M(bw), M(20), M(10), gp::argb(255, 0x34465A));
        if (r.v > 0.5) fill_round(g, M(bx), M(y + 8), M(std::max(20.0, bw * r.v / 100.0)), M(20), M(10), bar_color(r.good));
        text(g, r.note, M(rx - 112), M(y), M(112), M(36), M(25), false, gp::argb(255, 0xC8D4E0), 2);
        y += 42;
      }
      std::wstring health = p.sick ? L"Unwell (try @heal)" : p.asleep ? L"Asleep" : L"Healthy";
      text(g, L"Age", M(lx), M(y), M(190), M(36), M(27), false, gp::argb(255, 0xE6EDF4), 0);
      text(g, widen(age_text(p.age_s)), M(lx + 196), M(y), M(200), M(36), M(27), true, gp::argb(255, 0xFFFFFF), 0);
      text(g, health, M(rx - 250), M(y), M(250), M(36), M(25), false, p.sick ? gp::argb(255, 0xE0605A) : gp::argb(255, 0xC8D4E0), 2);
    }
  }

  void render() {
    if (!win_ || !visible_ || !art_ok_) return;
    if (!ensure_dib()) return;
    auto& G = gp::gdip();
    void* g = nullptr;
    if (G.GdipGetImageGraphicsContext(dib_bmp_, &g) != 0 || !g) return;
    const double s = m2p();
    const int W = w_.win_w, H = win_h();
    G.GdipGraphicsClear(g, 0);
    G.GdipSetSmoothingMode(g, 4);
    G.GdipSetTextRenderingHint(g, 4);
    G.GdipSetInterpolationMode(g, 7);
    G.GdipSetPixelOffsetMode(g, 4);
    // the screen: an LCD-green backdrop (or, when switched off, see-through: alpha 1 keeps it clickable)
    {
      void* br = nullptr;
      if (G.GdipCreateSolidFill(w_.screen_bg ? gp::argb(255, 0xCFE2C2) : gp::argb(1, 0x000000), &br) == 0) {
        G.GdipFillRectangleI(g, br, static_cast<int>(kHoleX0 * s) - 1, static_cast<int>(kHoleY0 * s) - 1, static_cast<int>(kHoleW * s) + 3, static_cast<int>(kHoleH * s) + 3);
        G.GdipDeleteBrush(br);
      }
    }
    if (view_status_) {
      draw_status(g);
    } else if (!w_.any()) {
      text(g, L"Type @ferret or @bunny", kHoleX0 * s, (kHoleY0 + 230) * s, kHoleW * s, 60 * s, 34 * s, true, w_.screen_bg ? gp::argb(255, 0x2F4A2A) : gp::argb(255, 0xFFFFFF), 1);
      text(g, L"to find an egg", kHoleX0 * s, (kHoleY0 + 290) * s, kHoleW * s, 60 * s, 30 * s, false, w_.screen_bg ? gp::argb(255, 0x2F4A2A) : gp::argb(255, 0xE6EDF4), 1);
    } else {
      for (const Pet& p : w_.pet) for (double d : p.droppings) draw_dropping(g, d);
      if (w_.duo.kind != DuoKind::None && w_.duo.playing) {
        draw_duo(g);
      } else {
        int order[2] = {0, 1};
        if (w_.anim[0].x > w_.anim[1].x) std::swap(order[0], order[1]);
        for (int i : order) draw_pet(g, i);
      }
    }
    // the case, over everything
    G.GdipSetInterpolationMode(g, 5);
    G.GdipDrawImageRectRect(g, scaled_bmp_, 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 0, static_cast<float>(W), static_cast<float>(H), gp::kUnitPixel, nullptr, nullptr, nullptr);
    if (pressed_ >= 0) {  // a pressed button goes a little darker
      void* br = nullptr;
      if (G.GdipCreateSolidFill(gp::argb(70, 0x000000), &br) == 0) {
        const Button& b = kButtons[pressed_];
        G.GdipFillEllipseI(g, br, static_cast<int>((b.x - b.r) * s), static_cast<int>((b.y - b.r) * s), static_cast<int>(2 * b.r * s), static_cast<int>(2 * b.r * s));
        G.GdipDeleteBrush(br);
      }
    }
    G.GdipDeleteGraphics(g);
    SIZE sz{W, H};
    POINT src{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC scr = GetDC(nullptr);
    UpdateLayeredWindow(win_, scr, nullptr, &sz, mem_dc_, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, scr);
  }

  // ============================================================================================================================
  // members
  // ============================================================================================================================
  World w_;
  fs::path dir_, art_dir_;
  std::map<std::string, std::string> pack_;
  bool enabled_ = true;
  ULONGLONG last_tick_ = 0, last_save_ = 0;
  double sim_acc_ = 0;

  HWND win_ = nullptr, owner_ = nullptr;
  bool visible_ = false, class_registered_ = false;
  HINSTANCE class_inst_ = nullptr;
  bool view_status_ = false;
  int pressed_ = -1;
  bool click_in_screen_ = false;

  bool art_tried_ = false, art_ok_ = false, art_error_reported_ = false;
  std::string art_error_;
  Sheet sheets_[kSheets];
  std::vector<UINT32> case_px_, poop_px_, scaled_px_;
  int case_w_ = 0, case_h_ = 0, poop_w_ = 0, poop_h_ = 0;
  void *case_src_ = nullptr, *poop_bmp_ = nullptr, *scaled_bmp_ = nullptr;

  HDC mem_dc_ = nullptr;
  HBITMAP dib_ = nullptr;
  HGDIOBJ old_bm_ = nullptr;
  void* bits_ = nullptr;
  void* dib_bmp_ = nullptr;
  int dib_w_ = 0, dib_h_ = 0, scaled_w_ = 0;
};

FURN_DEFINE_MODULE(Ferretgatchi, "Ferretgatchi", "1.0", "Furnarchy 4", "A pocket pet: raise a ferret and a bunny in a little Tamagotchi-style case")
