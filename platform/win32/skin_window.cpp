#include "skin_window.hpp"

#include <windowsx.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <commctrl.h>

#include "furn/module_registry.hpp"
#include "gdip_dyn.hpp"
#include "runtime.hpp"
#include "socket_hooks.hpp"
#include "win_util.hpp"

namespace furn::win {

namespace {
constexpr const wchar_t* kClass = L"FurnarchySkin";
SkinWindow* g_active = nullptr;
void CALLBACK fast_timer_proc(HWND, UINT, UINT_PTR, DWORD) {
  if (g_active) g_active->pump();
}
}  // namespace

SkinWindow::SkinWindow(Runtime& rt) : rt_(rt) {
  load_config();
  g_active = this;
}

SkinWindow::~SkinWindow() {
  g_active = nullptr;
  if (fast_timer_) KillTimer(nullptr, fast_timer_);
  if (hook_) UnhookWindowsHookEx(hook_);
  skin_.reset();  // before the window: scripts may still reference host services
  if (tip_) DestroyWindow(tip_);
  if (hwnd_) DestroyWindow(hwnd_);
}

void SkinWindow::load_config() {
  std::ifstream cfg(rt_.root() / L"skin" / L"skin.ini");
  for (std::string line; std::getline(cfg, line);) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    const auto eq = line.find('=');
    if (eq == std::string::npos || line[0] == '#') continue;
    const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
    if (key == "skin") skin_name_ = val;
    else if (key == "anchor") anchor_right_ = val != "left";
    else if (key == "base_width") base_width_ = std::max(1, std::atoi(val.c_str()));
  }
}

HWND SkinWindow::find_client() const {
  if (const HWND w = socket_hooks().client_window(); w && IsWindow(w)) return GetAncestor(w, GA_ROOT);
  struct Ctx {
    DWORD pid;
    HWND best;
    long area;
  } ctx{GetCurrentProcessId(), nullptr, 0};
  struct Cb {
    static BOOL CALLBACK fn(HWND h, LPARAM lp) {
      auto* c = reinterpret_cast<Ctx*>(lp);
      DWORD pid = 0;
      GetWindowThreadProcessId(h, &pid);
      if (pid != c->pid || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
      wchar_t cls[64];
      GetClassNameW(h, cls, 64);
      if (!lstrcmpW(cls, kClass)) return TRUE;
      RECT r;
      GetClientRect(h, &r);
      const long a = (r.right - r.left) * (r.bottom - r.top);
      if (a > c->area) { c->area = a; c->best = h; }
      return TRUE;
    }
  };
  EnumWindows(&Cb::fn, reinterpret_cast<LPARAM>(&ctx));
  return ctx.best;
}

// Skin coordinates are laid out for a 640-wide client. A right-anchored skin keeps its distance from the
// client's right edge, so the icon stays in the corner when the window is wider.
int SkinWindow::shift_x() const {
  if (!anchor_right_ || !owner_) return 0;
  RECT cr{};
  GetClientRect(owner_, &cr);
  return cr.right - base_width_;
}

fsml::Pos SkinWindow::to_skin(POINT client_pt) const { return {client_pt.x - shift_x(), client_pt.y}; }

bool SkinWindow::ensure_window() {
  if (hwnd_) return true;
  if (failed_) return false;
  const HWND owner = find_client();
  if (!owner) return false;
  if (!gdip().load()) {
    log("skin: GDI+ unavailable; skin disabled");
    failed_ = true;
    return false;
  }
  owner_ = owner;
  try {
    skin_ = std::make_unique<fsml::Skin>((rt_.root() / L"skin" / widen(skin_name_)).wstring(), static_cast<fsml::SkinHost&>(*this));
  } catch (const std::exception& e) {
    log(std::string("skin: ") + e.what());
    rt_.speak(std::string("Skin '") + skin_name_ + "' could not be loaded: " + e.what(), true);
    failed_ = true;
    return false;
  }
  WNDCLASSW wc{};
  wc.lpfnWndProc = &SkinWindow::wnd_proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = kClass;
  RegisterClassW(&wc);
  hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"Furnarchy", WS_POPUP, 0, 0, 1, 1,
                          owner, nullptr, wc.hInstance, this);
  if (!hwnd_) {
    log("skin: CreateWindow failed " + std::to_string(GetLastError()));
    skin_.reset();
    failed_ = true;
    return false;
  }
  HMODULE self = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&SkinWindow::move_hook), &self);
  hook_ = SetWindowsHookExW(WH_CALLWNDPROCRET, &SkinWindow::move_hook, self, GetCurrentThreadId());
  last_pump_ = GetTickCount();
  fast_timer_ = SetTimer(nullptr, 0, 30, &fast_timer_proc);
  log("skin: loaded skin '" + skin_name_ + "'");
  return true;
}

// ---- SkinHost services ----------------------------------------------------------------------
std::size_t SkinWindow::mod_count() { return rt_.modules().manifests().size(); }

void SkinWindow::sync_order() {
  const auto& list = rt_.modules().manifests();
  if (disp_for_ == list.size() && disp_.size() == list.size()) return;
  if (!order_loaded_) {
    order_loaded_ = true;
    std::ifstream in(rt_.root() / L"skin" / L"module_order.txt");
    for (std::string l; std::getline(in, l);) {
      while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
      if (!l.empty()) order_.push_back(l);
    }
  }
  disp_.clear();
  std::vector<bool> used(list.size(), false);
  for (const auto& f : order_)
    for (std::size_t i = 0; i < list.size(); ++i)
      if (!used[i] && list[i].folder == f) { used[i] = true; disp_.push_back(i); break; }
  for (std::size_t i = 0; i < list.size(); ++i)  // modules that were never placed go at the end
    if (!used[i]) disp_.push_back(i);
  disp_for_ = list.size();
}

std::size_t SkinWindow::real_index(std::size_t display) {
  sync_order();
  return display < disp_.size() ? disp_[display] : static_cast<std::size_t>(-1);
}

void SkinWindow::save_order() {
  const auto& list = rt_.modules().manifests();
  order_.clear();
  for (const auto i : disp_)
    if (i < list.size()) order_.push_back(list[i].folder);
  std::error_code ec;
  std::filesystem::create_directories(rt_.root() / L"skin", ec);
  std::ofstream out(rt_.root() / L"skin" / L"module_order.txt", std::ios::trunc);
  for (const auto& f : order_) out << f << '\n';
}

bool SkinWindow::mod_info(std::size_t index, fsml::ModInfo* out) {
  const auto& list = rt_.modules().manifests();
  const std::size_t real = real_index(index);
  if (real >= list.size()) return false;
  const auto& m = list[real];
  out->name = m.name;
  out->state = rt_.modules().is_enabled(m.folder) ? 1 : 0;
  std::error_code ec;
  std::string thumb;
  if (!m.thumb.empty() && std::filesystem::exists(m.root / widen(m.thumb), ec)) thumb = m.thumb;
  else
    for (const char* n : {"thumb.png", "icon.png", "thumb.bmp", "thumb.tga"})
      if (std::filesystem::exists(m.root / n, ec)) { thumb = n; break; }
  if (thumb.empty()) {
    out->root = "gen:" + m.name;  // the image cache draws a generated icon
    out->thumb.clear();
  } else {
    out->root = narrow(m.root.native());
    out->thumb = thumb;
  }
  return true;
}

void SkinWindow::mod_enable(std::size_t index, bool on) {
  const auto& list = rt_.modules().manifests();
  const std::size_t real = real_index(index);
  if (real >= list.size()) return;
  const std::string folder = list[real].folder;
  if (rt_.modules().is_enabled(folder) != on) rt_.toggle_module(folder);
  nudge_ = 6;
}

void SkinWindow::mod_touch(std::size_t index) {
  const auto& list = rt_.modules().manifests();
  const std::size_t real = real_index(index);
  if (real < list.size()) rt_.configure_module(list[real].folder);
  // The tray is its own window, so the client gets no mouse traffic from a click here and can leave new chat
  // lines undrawn until the mouse moves over it. Poke it a few times over the next ~200 ms.
  nudge_ = 6;
  rt_.nudge_client();
}

void SkinWindow::mod_move(std::size_t from, std::size_t to) {
  sync_order();
  if (from >= disp_.size() || to >= disp_.size() || from == to) return;
  const std::size_t moved = disp_[from];
  disp_.erase(disp_.begin() + static_cast<std::ptrdiff_t>(from));
  disp_.insert(disp_.begin() + static_cast<std::ptrdiff_t>(to), moved);
  save_order();
  mod_states_.clear();  // states are re-read against the new order
}

void SkinWindow::speak(const std::string& text, bool error) { rt_.speak(text, error); }
void SkinWindow::command(const std::string& cmd) {
  rt_.run_command(cmd, false);
  nudge_ = 6;
  rt_.nudge_client();
}
bool SkinWindow::shift_down() { return (GetKeyState(VK_SHIFT) & 0x8000) != 0; }

void SkinWindow::show_tip(const std::string& text, fsml::Pos) {
  if (!hwnd_) return;
  if (!tip_) {
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    tip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT,
                           CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!tip_) return;
    SetWindowPos(tip_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SendMessageW(tip_, TTM_SETDELAYTIME, TTDT_INITIAL, 0);
    SendMessageW(tip_, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
    SendMessageW(tip_, TTM_SETDELAYTIME, TTDT_RESHOW, 0);
  }
  POINT pt;
  GetCursorPos(&pt);
  ScreenToClient(hwnd_, &pt);
  const std::wstring wtext = widen(text);
  std::vector<wchar_t> buf(wtext.begin(), wtext.end());
  buf.push_back(0);
  TOOLINFOW ti{};
  ti.cbSize = sizeof ti;
  ti.hwnd = hwnd_;
  ti.uId = 0xB2A391FD;
  ti.lpszText = buf.data();
  ti.rect = {pt.x, pt.y, pt.x + 1, pt.y + 1};
  if (!SendMessageW(tip_, TTM_GETTOOLCOUNT, 0, 0)) SendMessageW(tip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
  else SendMessageW(tip_, TTM_SETTOOLINFOW, 0, reinterpret_cast<LPARAM>(&ti));
  SendMessageW(tip_, TTM_ACTIVATE, TRUE, 0);
  MSG mm{};
  mm.hwnd = hwnd_;
  mm.message = WM_MOUSEMOVE;
  mm.lParam = MAKELPARAM(pt.x, pt.y);
  mm.pt = pt;
  ClientToScreen(hwnd_, &mm.pt);
  SendMessageW(tip_, TTM_RELAYEVENT, 0, reinterpret_cast<LPARAM>(&mm));
}

void SkinWindow::hide_tip() {
  if (!tip_) return;
  SendMessageW(tip_, TTM_POP, 0, 0);
  SendMessageW(tip_, TTM_ACTIVATE, FALSE, 0);
}

// ---- drawing ---------------------------------------------------------------------------------
void SkinWindow::render() {
  auto& g = gdip();
  if (!hwnd_ || !skin_ || !g.ok || !owner_) return;
  bounds_ = skin_->bounds();
  skin_->clear_dirty();
  if (bounds_.w <= 0 || bounds_.h <= 0) {
    if (visible_) { ShowWindow(hwnd_, SW_HIDE); visible_ = false; }
    return;
  }
  const int W = bounds_.w, H = bounds_.h;
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof bi.bmiHeader;
  bi.bmiHeader.biWidth = W;
  bi.bmiHeader.biHeight = -H;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  const HDC screen = GetDC(nullptr);
  const HDC mem = CreateCompatibleDC(screen);
  const HBITMAP dib = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  if (!dib || !bits) {
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return;
  }
  const HGDIOBJ old = SelectObject(mem, dib);
  std::memset(bits, 0, static_cast<std::size_t>(W) * static_cast<std::size_t>(H) * 4);

  void *bmp = nullptr, *gfx = nullptr;
  if (g.GdipCreateBitmapFromScan0(W, H, W * 4, kPixelFormat32bppPARGB, static_cast<BYTE*>(bits), &bmp) == 0 &&
      g.GdipGetImageGraphicsContext(bmp, &gfx) == 0) {
    g.GdipSetInterpolationMode(gfx, 5);  // nearest neighbour: skins are pixel art drawn 1:1
    fsml::Canvas canvas(gfx, -bounds_.x, -bounds_.y, {0, 0, W, H});
    skin_->paint(canvas);
  }
  if (gfx) g.GdipDeleteGraphics(gfx);
  if (bmp) g.GdipDisposeImage(bmp);

  POINT origin{0, 0};
  ClientToScreen(owner_, &origin);
  win_pos_ = {origin.x + bounds_.x + shift_x(), origin.y + bounds_.y};
  SIZE sz{W, H};
  POINT src{0, 0};
  BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
  UpdateLayeredWindow(hwnd_, screen, &win_pos_, &sz, mem, &src, 0, &bf, ULW_ALPHA);
  GetClientRect(owner_, &last_client_);
  if (!visible_ && IsWindowVisible(owner_) && !IsIconic(owner_)) { ShowWindow(hwnd_, SW_SHOWNOACTIVATE); visible_ = true; }

  SelectObject(mem, old);
  DeleteObject(dib);
  DeleteDC(mem);
  ReleaseDC(nullptr, screen);
}

void SkinWindow::follow() {
  if (!hwnd_ || !visible_ || !owner_ || in_follow_ || !IsWindow(owner_)) return;
  in_follow_ = true;
  RECT cr{};
  GetClientRect(owner_, &cr);
  if (cr.right != last_client_.right || cr.bottom != last_client_.bottom) {
    render();  // the right-anchored skin moves inside a resized client
  } else {
    POINT origin{0, 0};
    ClientToScreen(owner_, &origin);
    const POINT want{origin.x + bounds_.x + shift_x(), origin.y + bounds_.y};
    if (want.x != win_pos_.x || want.y != win_pos_.y) {
      win_pos_ = want;
      SetWindowPos(hwnd_, nullptr, want.x, want.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
  }
  in_follow_ = false;
}

LRESULT CALLBACK SkinWindow::move_hook(int code, WPARAM wp, LPARAM lp) {
  if (code >= 0 && g_active && g_active->owner_) {
    const auto* c = reinterpret_cast<const CWPRETSTRUCT*>(lp);
    if (c->hwnd == g_active->owner_ &&
        (c->message == WM_WINDOWPOSCHANGED || c->message == WM_MOVE || c->message == WM_SIZE || c->message == WM_MOVING ||
         c->message == WM_SIZING))
      g_active->follow();
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

void SkinWindow::pump() {
  if (!hwnd_ || !skin_) return;
  const DWORD now = GetTickCount();
  const unsigned dt = now - last_pump_;
  last_pump_ = now;
  // Module state changes (from commands, other modules...) become onModState events, by tray position.
  const auto& list = rt_.modules().manifests();
  sync_order();
  if (mod_states_.size() != list.size()) mod_states_.assign(list.size(), -1);
  for (std::size_t d = 0; d < disp_.size() && d < list.size(); ++d) {
    const int st = rt_.modules().is_enabled(list[disp_[d]].folder) ? 1 : 0;
    if (mod_states_[d] != st) {
      const bool first = mod_states_[d] < 0;
      mod_states_[d] = st;
      if (!first) skin_->mod_state(static_cast<unsigned>(d), st);
    }
  }
  if (nudge_ > 0) {
    --nudge_;
    rt_.nudge_client();
  }
  skin_->tick(dt);
  if (skin_->dirty()) render();
  follow();
}

void SkinWindow::on_timer() {
  if (hwnd_) {
    const HWND now_owner = find_client();
    if (!IsWindow(hwnd_) || now_owner != owner_) {
      log("skin: client window changed; recreating the skin window");
      if (fast_timer_) { KillTimer(nullptr, fast_timer_); fast_timer_ = 0; }
      if (hook_) { UnhookWindowsHookEx(hook_); hook_ = nullptr; }
      skin_.reset();
      if (IsWindow(hwnd_)) DestroyWindow(hwnd_);
      hwnd_ = nullptr;
      visible_ = false;
      tracking_ = false;
      mod_states_.clear();
    }
  }
  if (!ensure_window()) return;
  owner_ = find_client();
  const bool want = owner_ && IsWindowVisible(owner_) && !IsIconic(owner_);
  if (!want) {
    if (visible_) { ShowWindow(hwnd_, SW_HIDE); visible_ = false; }
    return;
  }
  if (!visible_) render();
  // The icon is owned by the client, so Windows already keeps it above the client. Only lift it when something has slipped between
  // (never above other windows such as the Furetro game window, which the icon used to cover until that was moved).
  bool below_owner = false;
  for (HWND w = owner_; w; w = GetWindow(w, GW_HWNDPREV)) if (w == hwnd_) { below_owner = false; break; } else below_owner = true;
  if (visible_ && GetForegroundWindow() == owner_ && below_owner)
    SetWindowPos(hwnd_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool SkinWindow::wheel(int delta, POINT screen_pt) {
  if (!hwnd_ || !skin_ || !visible_ || !owner_) return false;
  POINT c = screen_pt;
  ScreenToClient(owner_, &c);
  const fsml::Pos p = to_skin(c);
  if (!skin_->hit(p)) return false;
  skin_->mouse_wheel(p, delta);
  if (skin_->dirty()) render();
  return true;
}

// ---- window messages -------------------------------------------------------------------------
LRESULT CALLBACK SkinWindow::wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
  }
  if (auto* self = reinterpret_cast<SkinWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA))) return self->handle(h, m, w, l);
  return DefWindowProcW(h, m, w, l);
}

LRESULT SkinWindow::handle(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!skin_) return DefWindowProcW(h, m, w, l);
  auto skin_pos = [&]() {  // from the cursor, so dragging with the mouse captured stays consistent
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(owner_, &p);
    return to_skin(p);
  };
  auto finish = [&] { if (skin_ && skin_->dirty()) render(); };
  switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
      if (!tracking_) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        tracking_ = true;
      }
      skin_->mouse_move(skin_pos());
      finish();
      return 0;
    case WM_MOUSELEAVE:
      tracking_ = false;
      if (GetCapture() != h) skin_->mouse_move({-10000, -10000});
      finish();
      return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN:
      SetCapture(h);
      skin_->mouse_down(skin_pos(), m == WM_RBUTTONDOWN);
      finish();
      return 0;
    case WM_LBUTTONUP: case WM_RBUTTONUP:
      skin_->mouse_up(skin_pos(), m == WM_RBUTTONUP);
      if (!(w & (MK_LBUTTON | MK_RBUTTON)) && GetCapture() == h) ReleaseCapture();
      finish();
      return 0;
    case WM_LBUTTONDBLCLK:
      skin_->mouse_dblclick(skin_pos());
      finish();
      return 0;
    case WM_SETCURSOR:
      SetCursor(LoadCursorW(nullptr, IDC_ARROW));
      return TRUE;
    default: break;
  }
  return DefWindowProcW(h, m, w, l);
}

}  // namespace furn::win
