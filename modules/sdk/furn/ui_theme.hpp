// Shared colour themes for every Furnarchy module window (header-only; each module DLL carries its own copy).
// One theme is chosen for all of them: data\furnarchy-theme.ini. Call furn::ui::skin(hwnd, data_dir()) on a top-level
// window and it is themed (background, labels, edits, combos, push buttons, lists, sliders) and gets an
// "Appearance..." entry in its title-bar menu where the preset or the custom colours are chosen.
#pragma once
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include "furn/sys_load.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace furn::ui {

struct Base {
  COLORREF bg, panel, line, accent, action, text;
};

constexpr int kPresetCount = 4;  // index 4 means "Custom"
constexpr int kCustom = 4;

inline const char* preset_name(int i) {
  static const char* n[] = {"Crimson", "Console Blue", "Pearl", "Gold", "Custom"};
  return n[std::clamp(i, 0, 4)];
}
inline Base preset(int i) {
  switch (i) {
    case 1: return {RGB(0x0c, 0x18, 0x30), RGB(0x0f, 0x21, 0x40), RGB(0x2a, 0x5f, 0x8f), RGB(0x38, 0xd6, 0xff), RGB(0xff, 0xc2, 0x3a), RGB(0xdc, 0xef, 0xff)};
    case 2: return {RGB(0xf2, 0xf5, 0xfa), RGB(0xff, 0xff, 0xff), RGB(0x9f, 0xb1, 0xc8), RGB(0xc8, 0x96, 0x2a), RGB(0xb0, 0x17, 0x1f), RGB(0x15, 0x23, 0x3a)};
    case 3: return {RGB(0x1d, 0x16, 0x0a), RGB(0x2a, 0x20, 0x0d), RGB(0x9b, 0x7a, 0x2c), RGB(0xff, 0xcf, 0x4a), RGB(0xff, 0xf1, 0xb8), RGB(0xfb, 0xf1, 0xd8)};
    default: return {RGB(0x24, 0x0a, 0x12), RGB(0x34, 0x11, 0x1c), RGB(0x9a, 0x2a, 0x3c), RGB(0xff, 0x5a, 0x6e), RGB(0xff, 0xd3, 0x6a), RGB(0xff, 0xe9, 0xec)};
  }
}

inline COLORREF blend(COLORREF a, COLORREF b, int pct_b) {  // pct_b % of b, the rest a
  pct_b = std::clamp(pct_b, 0, 100);
  auto mix = [&](int x, int y) { return (x * (100 - pct_b) + y * pct_b) / 100; };
  return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}
inline int luma(COLORREF c) { return (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000; }

struct Theme {
  Base b{};
  bool dark = true;
  COLORREF bg0, bg1, panel, panel_lo, line, accent, action, text, dim, btn0, btn1, act0, act1, fld, h0, h1, on0, on1, off;
};

inline Theme derive(const Base& b) {
  Theme t;
  t.b = b;
  t.dark = luma(b.bg) < 128;
  t.bg0 = b.bg;
  t.bg1 = blend(b.bg, b.text, t.dark ? 7 : 0);
  t.bg0 = t.dark ? blend(b.bg, RGB(0, 0, 0), 35) : blend(b.bg, b.line, 18);
  t.panel = b.panel;
  t.panel_lo = blend(b.panel, b.bg, 55);
  t.line = b.line;
  t.accent = b.accent;
  t.action = b.action;
  t.text = b.text;
  t.dim = blend(b.text, b.panel, 42);
  t.btn0 = blend(b.panel, b.line, t.dark ? 45 : 8);
  t.btn1 = blend(b.panel, b.line, t.dark ? 18 : 22);
  t.act0 = blend(b.panel, b.action, t.dark ? 24 : 8);
  t.act1 = blend(b.panel, b.action, t.dark ? 10 : 20);
  t.fld = t.dark ? blend(b.bg, RGB(0, 0, 0), 45) : RGB(255, 255, 255);
  t.h0 = blend(b.panel, b.accent, t.dark ? 38 : 22);
  t.h1 = blend(b.panel, b.accent, t.dark ? 10 : 4);
  t.on0 = blend(b.accent, RGB(255, 255, 255), 35);
  t.on1 = b.accent;
  t.off = blend(b.panel, b.line, 40);
  return t;
}

inline std::string base_to_string(const Base& b) {
  char buf[96];
  std::snprintf(buf, sizeof buf, "%06X,%06X,%06X,%06X,%06X,%06X", static_cast<unsigned>(b.bg), static_cast<unsigned>(b.panel), static_cast<unsigned>(b.line),
                static_cast<unsigned>(b.accent), static_cast<unsigned>(b.action), static_cast<unsigned>(b.text));
  return buf;
}
inline bool base_from_string(const std::string& s, Base& out) {
  unsigned v[6] = {};
  if (std::sscanf(s.c_str(), "%x,%x,%x,%x,%x,%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
  out = {v[0] & 0xFFFFFF, v[1] & 0xFFFFFF, v[2] & 0xFFFFFF, v[3] & 0xFFFFFF, v[4] & 0xFFFFFF, v[5] & 0xFFFFFF};
  return true;
}
inline COLORREF role_color(const Base& b, int i) {
  const COLORREF c[] = {b.bg, b.panel, b.line, b.accent, b.action, b.text};
  return c[std::clamp(i, 0, 5)];
}
inline void set_role(Base& b, int i, COLORREF c) {
  COLORREF* p[] = {&b.bg, &b.panel, &b.line, &b.accent, &b.action, &b.text};
  *p[std::clamp(i, 0, 5)] = c;
}

// ---- GDI helpers ------------------------------------------------------------------------------------------------
inline void gradient(HDC dc, RECT r, COLORREF c0, COLORREF c1, bool horizontal) {
  TRIVERTEX v[2] = {
      {r.left, r.top, static_cast<COLOR16>(GetRValue(c0) << 8), static_cast<COLOR16>(GetGValue(c0) << 8), static_cast<COLOR16>(GetBValue(c0) << 8), 0},
      {r.right, r.bottom, static_cast<COLOR16>(GetRValue(c1) << 8), static_cast<COLOR16>(GetGValue(c1) << 8), static_cast<COLOR16>(GetBValue(c1) << 8), 0}};
  GRADIENT_RECT gr{0, 1};
  GradientFill(dc, v, 2, &gr, 1, horizontal ? GRADIENT_FILL_RECT_H : GRADIENT_FILL_RECT_V);
}
inline void fill(HDC dc, const RECT& r, COLORREF c) {
  HBRUSH b = CreateSolidBrush(c);
  FillRect(dc, &r, b);
  DeleteObject(b);
}
/// Rounded outline (no fill).
inline void outline(HDC dc, const RECT& r, COLORREF c, int radius = 8) {
  HPEN p = CreatePen(PS_SOLID, 1, c);
  HGDIOBJ op = SelectObject(dc, p), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
  RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
  SelectObject(dc, ob);
  SelectObject(dc, op);
  DeleteObject(p);
}
/// A rounded box filled with a vertical gradient, with an outline.
inline void rounded_gradient(HDC dc, const RECT& r, COLORREF c0, COLORREF c1, COLORREF line, int radius = 8) {
  HRGN rg = CreateRoundRectRgn(r.left, r.top, r.right + 1, r.bottom + 1, radius, radius);
  SelectClipRgn(dc, rg);
  gradient(dc, r, c0, c1, false);
  SelectClipRgn(dc, nullptr);
  DeleteObject(rg);
  outline(dc, r, line, radius);
}
/// A gear glyph centred in `r`.
inline void gear(HDC dc, const RECT& r, COLORREF c, COLORREF hole) {
  const double cx = (r.left + r.right) / 2.0, cy = (r.top + r.bottom) / 2.0;
  const double R = std::min(r.right - r.left, r.bottom - r.top) / 2.0 - 3.0, ri = R * 0.74;
  POINT pts[48];
  const double pi = 3.14159265358979;
  for (int i = 0; i < 48; ++i) {  // 8 teeth, 6 points per tooth: out, out, in, in ... (two outer, two inner)
    const int tooth = i / 6, k = i % 6;
    const double base = tooth * (2 * pi / 8);
    const double step = 2 * pi / 8 / 6;
    const double a = base + k * step;
    const bool outer = k == 1 || k == 2;
    const double rr = outer ? R : ri;
    pts[i] = {static_cast<LONG>(cx + rr * std::cos(a)), static_cast<LONG>(cy + rr * std::sin(a))};
  }
  HBRUSH b = CreateSolidBrush(c);
  HPEN p = CreatePen(PS_SOLID, 1, c);
  HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
  Polygon(dc, pts, 48);
  HBRUSH hb = CreateSolidBrush(hole);
  HPEN hp = CreatePen(PS_SOLID, 1, hole);
  SelectObject(dc, hb);
  SelectObject(dc, hp);
  const int hr = static_cast<int>(R * 0.36);
  Ellipse(dc, static_cast<int>(cx) - hr, static_cast<int>(cy) - hr, static_cast<int>(cx) + hr + 1, static_cast<int>(cy) + hr + 1);
  SelectObject(dc, ob);
  SelectObject(dc, op);
  DeleteObject(b); DeleteObject(p); DeleteObject(hb); DeleteObject(hp);
}


// ---- shared state (per DLL copy; kept in step through the theme file and a broadcast message) --------------------------
struct State {
  int idx = 0;  // 0 Crimson (default), 1 Console Blue, 2 Pearl, 3 Gold, 4 Custom
  Base custom = preset(0);
  Theme th = derive(preset(0));
  HBRUSH bg = nullptr, panel = nullptr, fld = nullptr;  // old brushes are not deleted: windows' classes may still point at them
  std::string path, last;
  int gen = 1;  // bumped whenever the colours change; controls are restyled once per generation
  State() { rebuild(); }
  void rebuild() {
    ++gen;
    th = derive(idx == kCustom ? custom : preset(idx));
    bg = CreateSolidBrush(th.bg0);
    panel = CreateSolidBrush(th.panel);
    fld = CreateSolidBrush(th.fld);
  }
  Base base() const { return idx == kCustom ? custom : preset(idx); }
};
inline State& S() { static State s; return s; }
inline UINT msg() { static UINT m = RegisterWindowMessageA("Furnarchy4ThemeChanged"); return m; }

inline bool load() {  // true when the theme changed
  State& s = S();
  if (s.path.empty()) return false;
  std::ifstream f(s.path);
  std::string all, l;
  int idx = 0;
  Base cu = preset(0);
  while (std::getline(f, l)) {
    all += l + "\n";
    const auto eq = l.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = l.substr(0, eq), v = l.substr(eq + 1);
    if (k == "theme") idx = std::clamp(std::atoi(v.c_str()), 0, kCustom);
    else if (k == "custom") base_from_string(v, cu);
  }
  if (all == s.last) return false;
  s.last = all;
  s.idx = idx;
  s.custom = cu;
  s.rebuild();
  return true;
}
inline void set_dir(const std::string& dir) {
  State& s = S();
  if (!s.path.empty() || dir.empty()) return;
  s.path = dir + "\\furnarchy-theme.ini";
  load();
}
inline void save() {
  State& s = S();
  if (s.path.empty()) return;
  std::ofstream f(s.path, std::ios::trunc);
  f << "theme=" << s.idx << "\ncustom=" << base_to_string(s.custom) << "\n";
  f.close();
  std::ifstream g(s.path);
  std::string all, l;
  while (std::getline(g, l)) all += l + "\n";
  s.last = all;
}

inline void dark_caption(HWND w, bool dark) {
  using Fn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
  static Fn fn = [] { HMODULE m = furn::sys::load_system_library("dwmapi.dll"); return m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, "DwmSetWindowAttribute"))) : nullptr; }();
  if (!fn) return;
  const BOOL v = dark ? TRUE : FALSE;
  fn(w, 20, &v, sizeof v);
  fn(w, 19, &v, sizeof v);
}

/// Dark or light visual style for a standard control (the dark ones need Windows 10 1809; otherwise they are ignored).
inline void set_theme(HWND h, LPCWSTR a, LPCWSTR b) {
  using Fn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
  static Fn fn = [] { HMODULE m = furn::sys::load_system_library("uxtheme.dll"); return m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, "SetWindowTheme"))) : nullptr; }();
  if (fn) fn(h, a, b);
}
inline void style_control(HWND h, bool dark) {
  char cls[40] = {};
  GetClassNameA(h, cls, sizeof cls);
  const std::string c = cls;
  const LONG st = GetWindowLongA(h, GWL_STYLE);
  if (c == "Button") {
    const LONG t = st & BS_TYPEMASK;
    if (t == BS_CHECKBOX || t == BS_AUTOCHECKBOX || t == BS_RADIOBUTTON || t == BS_AUTORADIOBUTTON || t == BS_3STATE || t == BS_AUTO3STATE || t == BS_GROUPBOX)
      set_theme(h, L"", L"");  // classic look: the text then takes the colours the window hands out
  } else if (c == "Edit" || c == "ComboBox") {
    if (dark) set_theme(h, L"DarkMode_CFD", nullptr); else set_theme(h, nullptr, nullptr);
  } else if (c == "SysListView32" || c == "SysTreeView32") {
    const Theme& t = S().th;
    if (dark) set_theme(h, L"DarkMode_Explorer", nullptr); else set_theme(h, nullptr, nullptr);
    if (c == "SysListView32") {
      SendMessageA(h, LVM_SETBKCOLOR, 0, static_cast<LPARAM>(t.fld));
      SendMessageA(h, LVM_SETTEXTBKCOLOR, 0, static_cast<LPARAM>(t.fld));
      SendMessageA(h, LVM_SETTEXTCOLOR, 0, static_cast<LPARAM>(t.text));
    } else {
      SendMessageA(h, TVM_SETBKCOLOR, 0, static_cast<LPARAM>(t.fld));
      SendMessageA(h, TVM_SETTEXTCOLOR, 0, static_cast<LPARAM>(t.text));
    }
  } else if (c == "msctls_progress32") {
    const Theme& t = S().th;
    set_theme(h, L"", L"");
    SendMessageA(h, PBM_SETBKCOLOR, 0, static_cast<LPARAM>(t.off));
    SendMessageA(h, PBM_SETBARCOLOR, 0, static_cast<LPARAM>(t.accent));
  }
}

/// Owner-drawn push button.
inline void draw_button(const DRAWITEMSTRUCT* d, COLORREF under, bool action) {
  const Theme& t = S().th;
  HDC dc = d->hDC;
  RECT r = d->rcItem;
  fill(dc, r, under);
  const bool down = (d->itemState & ODS_SELECTED) != 0, off = (d->itemState & ODS_DISABLED) != 0, focus = (d->itemState & ODS_FOCUS) != 0;
  RECT b{r.left, r.top, r.right - 1, r.bottom - 1};
  rounded_gradient(dc, b, down ? (action ? t.act1 : t.btn1) : (action ? t.act0 : t.btn0), down ? (action ? t.act0 : t.btn0) : (action ? t.act1 : t.btn1),
                   action ? t.action : (focus ? t.accent : t.line), 8);
  char txt[160] = {};
  GetWindowTextA(d->hwndItem, txt, sizeof txt);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, off ? t.dim : action ? t.action : t.text);
  HFONT f = reinterpret_cast<HFONT>(SendMessageA(d->hwndItem, WM_GETFONT, 0, 0));
  HGDIOBJ of = SelectObject(dc, f ? f : GetStockObject(DEFAULT_GUI_FONT));
  if (down) OffsetRect(&b, 1, 1);
  DrawTextA(dc, txt, -1, &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  SelectObject(dc, of);
}

/// Custom drawing for a slider (trackbar). Returns true when it handled the notification.
inline bool trackbar_draw(NMCUSTOMDRAW* nm, COLORREF under, LRESULT& out) {
  const Theme& t = S().th;
  if (nm->dwDrawStage == CDDS_PREPAINT) {
    fill(nm->hdc, nm->rc, under);  // no stray box around the slider
    out = CDRF_NOTIFYITEMDRAW;
    return true;
  }
  if (nm->dwDrawStage != CDDS_ITEMPREPAINT) return false;
  HDC dc = nm->hdc;
  if (nm->dwItemSpec == TBCD_CHANNEL) {
    RECT tr{};
    SendMessageA(nm->hdr.hwndFrom, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&tr));
    const int mid = (nm->rc.top + nm->rc.bottom) / 2;
    RECT ch{nm->rc.left + 2, mid - 3, nm->rc.right - 2, mid + 3};
    RECT fl = ch;
    fl.right = std::clamp<LONG>((tr.left + tr.right) / 2, ch.left, ch.right);
    fill(dc, ch, t.off);
    fill(dc, fl, t.accent);
    out = CDRF_SKIPDEFAULT;
    return true;
  }
  if (nm->dwItemSpec == TBCD_THUMB) {
    RECT r = nm->rc;
    InflateRect(&r, -1, -1);
    rounded_gradient(dc, r, t.on0, t.on1, t.text, 6);
    out = CDRF_SKIPDEFAULT;
    return true;
  }
  return false;
}

inline void open_appearance(HWND owner);

inline std::vector<HWND>& tracked() { static std::vector<HWND> v; return v; }
inline void track(HWND h) { auto& v = tracked(); if (std::find(v.begin(), v.end(), h) == v.end()) v.push_back(h); }
/// Closes every themed window of this module (used when the module is turned off).
inline void close_all() {
  const auto v = tracked();
  tracked().clear();
  for (HWND h : v) {
    if (!IsWindow(h)) continue;
    SendMessageA(h, WM_CLOSE, 0, 0);
    if (IsWindow(h)) DestroyWindow(h);
  }
}

// ---- tab controls: painted entirely here ----------------------------------------------------------------------------------
inline void draw_tabs(HWND h, HDC dc) {
  const Theme& t = S().th;
  RECT rc;
  GetClientRect(h, &rc);
  fill(dc, rc, t.bg0);
  const int n = static_cast<int>(SendMessageA(h, TCM_GETITEMCOUNT, 0, 0)), sel = static_cast<int>(SendMessageA(h, TCM_GETCURSEL, 0, 0));
  HFONT f = reinterpret_cast<HFONT>(SendMessageA(h, WM_GETFONT, 0, 0));
  HGDIOBJ of = SelectObject(dc, f ? f : GetStockObject(DEFAULT_GUI_FONT));
  SetBkMode(dc, TRANSPARENT);
  int strip = 0;
  for (int i = 0; i < n; ++i) { RECT r{}; SendMessageA(h, TCM_GETITEMRECT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&r)); strip = std::max<int>(strip, r.bottom); }
  RECT body{rc.left, strip, rc.right, rc.bottom};
  HBRUSH lb = CreateSolidBrush(t.line);
  FrameRect(dc, &body, lb);
  DeleteObject(lb);
  for (int i = 0; i < n; ++i) {
    RECT r{};
    SendMessageA(h, TCM_GETITEMRECT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&r));
    const bool on = i == sel;
    if (on) { r.top = std::max<LONG>(0, r.top - 2); r.bottom += 1; }
    RECT g = r;
    g.right -= 1;
    gradient(dc, RECT{g.left, g.top, g.right, g.bottom}, on ? t.h0 : t.btn1, on ? t.panel : t.btn1, false);
    HBRUSH ob = CreateSolidBrush(t.line);
    FrameRect(dc, &g, ob);
    DeleteObject(ob);
    if (on) { RECT a{g.left, g.top, g.right, g.top + 2}; fill(dc, a, t.accent); RECT cover{g.left + 1, g.bottom - 1, g.right - 1, g.bottom}; fill(dc, cover, t.panel); }
    char buf[160] = {};
    TCITEMA it{};
    it.mask = TCIF_TEXT;
    it.pszText = buf;
    it.cchTextMax = static_cast<int>(sizeof buf);
    SendMessageA(h, TCM_GETITEMA, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&it));
    SetTextColor(dc, on ? t.accent : t.text);
    RECT tr = g;
    DrawTextA(dc, buf, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  }
  SelectObject(dc, of);
}
inline LRESULT CALLBACK tab_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  WNDPROC o = reinterpret_cast<WNDPROC>(GetPropA(h, "F4TabOld"));
  switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(h, &ps);
      draw_tabs(h, dc);
      EndPaint(h, &ps);
      return 0;
    }
    case WM_PRINTCLIENT: draw_tabs(h, reinterpret_cast<HDC>(w)); return 0;
    case WM_NCDESTROY: {
      if (IsWindowUnicode(h)) SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(o)); else SetWindowLongPtrA(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(o));
      RemovePropA(h, "F4TabOld");
      return IsWindowUnicode(h) ? CallWindowProcW(o, h, m, w, l) : CallWindowProcA(o, h, m, w, l);
    }
    case TCM_SETCURSEL: case TCM_INSERTITEMA: case TCM_INSERTITEMW: case TCM_SETITEMA: case TCM_SETITEMW: case TCM_DELETEITEM: case TCM_DELETEALLITEMS: {
      const LRESULT r = IsWindowUnicode(h) ? CallWindowProcW(o, h, m, w, l) : CallWindowProcA(o, h, m, w, l);
      InvalidateRect(h, nullptr, FALSE);
      return r;
    }
    default: break;
  }
  return IsWindowUnicode(h) ? CallWindowProcW(o, h, m, w, l) : CallWindowProcA(o, h, m, w, l);
}

/// List-view header, drawn from its custom-draw notifications.
inline bool header_draw(NMCUSTOMDRAW* nm, LRESULT& out) {
  const Theme& t = S().th;
  HDC dc = nm->hdc;
  if (nm->dwDrawStage == CDDS_PREPAINT) {
    RECT rc;
    GetClientRect(nm->hdr.hwndFrom, &rc);
    fill(dc, rc, t.btn1);
    out = CDRF_NOTIFYITEMDRAW;
    return true;
  }
  if (nm->dwDrawStage != CDDS_ITEMPREPAINT) return false;
  RECT r = nm->rc;
  gradient(dc, r, t.btn0, t.btn1, false);
  RECT edge{r.right - 1, r.top + 2, r.right, r.bottom - 2};
  fill(dc, edge, t.line);
  char buf[160] = {};
  HDITEMA hi{};
  hi.mask = HDI_TEXT | HDI_FORMAT;
  hi.pszText = buf;
  hi.cchTextMax = static_cast<int>(sizeof buf);
  SendMessageA(nm->hdr.hwndFrom, HDM_GETITEMA, static_cast<WPARAM>(nm->dwItemSpec), reinterpret_cast<LPARAM>(&hi));
  HFONT f = reinterpret_cast<HFONT>(SendMessageA(nm->hdr.hwndFrom, WM_GETFONT, 0, 0));
  HGDIOBJ of = SelectObject(dc, f ? f : GetStockObject(DEFAULT_GUI_FONT));
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, t.text);
  RECT tr{r.left + 6, r.top, r.right - 6, r.bottom};
  const UINT al = (hi.fmt & HDF_JUSTIFYMASK) == HDF_RIGHT ? DT_RIGHT : (hi.fmt & HDF_JUSTIFYMASK) == HDF_CENTER ? DT_CENTER : DT_LEFT;
  DrawTextA(dc, buf, -1, &tr, al | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  SelectObject(dc, of);
  out = CDRF_SKIPDEFAULT;
  return true;
}

// Menu bar (undocumented "UAH" messages sent to windows with a menu)
struct UahMenu { HMENU hmenu; HDC hdc; DWORD flags; };
struct UahItem { int pos; DWORD metrics[12 + 5]; };
struct UahDrawItem { DRAWITEMSTRUCT dis; UahMenu um; UahItem umi; };
inline void menubar_line(HWND h) {
  MENUBARINFO mbi{sizeof mbi};
  if (!GetMenu(h) || !GetMenuBarInfo(h, OBJID_MENU, 0, &mbi)) return;
  RECT cl, wr;
  GetClientRect(h, &cl);
  MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&cl), 2);
  GetWindowRect(h, &wr);
  OffsetRect(&cl, -wr.left, -wr.top);
  RECT line = cl;
  line.bottom = line.top;
  line.top -= 1;
  HDC dc = GetWindowDC(h);
  fill(dc, line, S().th.bg0);
  ReleaseDC(h, dc);
}

// ---- skinning of a top-level window --------------------------------------------------------------------------------------
inline void style_child(HWND c) {
  // restyling a control that is already in this generation's look only makes it flash or glitch (SetWindowTheme repaints), so it is done once
  if (reinterpret_cast<INT_PTR>(GetPropA(c, "F4Gen")) == S().gen) return;
  SetPropA(c, "F4Gen", reinterpret_cast<HANDLE>(static_cast<INT_PTR>(S().gen)));
  char cls[40] = {};
  GetClassNameA(c, cls, sizeof cls);
  if (!lstrcmpiA(cls, "Button")) {
    const LONG st = GetWindowLongA(c, GWL_STYLE);
    const LONG type = st & BS_TYPEMASK;
    if ((type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) && !(st & (BS_ICON | BS_BITMAP))) {
      if (!GetPropA(c, "F4Btn")) {
        SetPropA(c, "F4Btn", reinterpret_cast<HANDLE>(type == BS_DEFPUSHBUTTON ? 2 : 1));
        SetWindowLongA(c, GWL_STYLE, (st & ~static_cast<LONG>(BS_TYPEMASK)) | BS_OWNERDRAW);
      }
      InvalidateRect(c, nullptr, TRUE);
      return;
    }
  }
  if (!lstrcmpiA(cls, "SysTabControl32")) {
    if (!GetPropA(c, "F4TabOld")) {
      const bool uni = IsWindowUnicode(c);
      WNDPROC old = reinterpret_cast<WNDPROC>(uni ? GetWindowLongPtrW(c, GWLP_WNDPROC) : GetWindowLongPtrA(c, GWLP_WNDPROC));
      SetPropA(c, "F4TabOld", reinterpret_cast<HANDLE>(old));
      // the tab paints its whole body, so it must never paint over the controls that sit on top of it
      SetWindowLongA(c, GWL_STYLE, GetWindowLongA(c, GWL_STYLE) | WS_CLIPSIBLINGS);
      SetWindowPos(c, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
      if (uni) SetWindowLongPtrW(c, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(tab_proc)); else SetWindowLongPtrA(c, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(tab_proc));
    }
    InvalidateRect(c, nullptr, TRUE);
    return;
  }
  style_control(c, S().th.dark);
  if (!lstrcmpiA(cls, "SysListView32")) {
    const LRESULT ex = SendMessageA(c, LVM_GETEXTENDEDLISTVIEWSTYLE, 0, 0);
    if (S().th.dark && (ex & LVS_EX_GRIDLINES)) { SetPropA(c, "F4Grid", reinterpret_cast<HANDLE>(1)); SendMessageA(c, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_GRIDLINES, 0); }
    else if (!S().th.dark && GetPropA(c, "F4Grid")) { RemovePropA(c, "F4Grid"); SendMessageA(c, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_GRIDLINES, LVS_EX_GRIDLINES); }
    if (HWND hd = reinterpret_cast<HWND>(SendMessageA(c, LVM_GETHEADER, 0, 0))) InvalidateRect(hd, nullptr, TRUE);
  }
}
inline BOOL CALLBACK style_child_cb(HWND c, LPARAM) { style_child(c); return TRUE; }
inline void sweep(HWND top) { EnumChildWindows(top, style_child_cb, 0); }

inline void refresh(HWND h) {
  const State& s = S();
  if (GetClassLongPtrA(h, GCLP_HBRBACKGROUND)) SetClassLongPtrA(h, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(s.bg));
  dark_caption(h, s.th.dark);
  sweep(h);
  RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

inline void broadcast() {
  struct Ctx { static BOOL CALLBACK cb(HWND w, LPARAM) { if (GetPropA(w, "F4Skin")) SendMessageA(w, msg(), 0, 0); return TRUE; } };
  EnumWindows(Ctx::cb, 0);
}

inline LRESULT call_orig(HWND h, UINT m, WPARAM w, LPARAM l) {
  WNDPROC o = reinterpret_cast<WNDPROC>(GetPropA(h, "F4SkinOld"));
  return IsWindowUnicode(h) ? CallWindowProcW(o, h, m, w, l) : CallWindowProcA(o, h, m, w, l);
}
inline bool sys_brush(LRESULT r) {
  const HBRUSH b = reinterpret_cast<HBRUSH>(r);
  return !b || b == GetSysColorBrush(COLOR_BTNFACE) || b == GetSysColorBrush(COLOR_WINDOW);
}

inline LRESULT CALLBACK skin_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == msg()) { load(); refresh(h); return 0; }
  switch (m) {
    case WM_CTLCOLORSTATIC: case WM_CTLCOLORBTN: case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX: {
      const LRESULT r = call_orig(h, m, w, l);
      if (!sys_brush(r)) return r;  // the module chose its own colours
      HDC dc = reinterpret_cast<HDC>(w);
      const State& s = S();
      const bool ed = m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX;
      const COLORREF cur = GetTextColor(dc);
      if (cur == GetSysColor(COLOR_WINDOWTEXT) || cur == GetSysColor(COLOR_BTNTEXT)) SetTextColor(dc, s.th.text);
      SetBkColor(dc, ed ? s.th.fld : s.th.bg0);
      return reinterpret_cast<LRESULT>(ed ? s.fld : s.bg);
    }
    case WM_DRAWITEM: {
      const DRAWITEMSTRUCT* d = reinterpret_cast<const DRAWITEMSTRUCT*>(l);
      if (d && d->CtlType == ODT_BUTTON) {
        if (HANDLE tag = GetPropA(d->hwndItem, "F4Btn")) { draw_button(d, S().th.bg0, reinterpret_cast<INT_PTR>(tag) == 2); return TRUE; }
      }
      break;
    }
    case WM_NOTIFY: {
      NMHDR* nh = reinterpret_cast<NMHDR*>(l);
      if (nh && nh->code == NM_CUSTOMDRAW) {
        char cls[40] = {};
        GetClassNameA(nh->hwndFrom, cls, sizeof cls);
        LRESULT out = 0;
        if (!lstrcmpiA(cls, "msctls_trackbar32") && trackbar_draw(reinterpret_cast<NMCUSTOMDRAW*>(l), S().th.bg0, out)) return out;
        if (!lstrcmpiA(cls, "SysHeader32") && header_draw(reinterpret_cast<NMCUSTOMDRAW*>(l), out)) return out;
      }
      break;
    }
    case 0x91: {  // WM_UAHDRAWMENU: the menu bar background
      if (!GetMenu(h)) break;
      UahMenu* um = reinterpret_cast<UahMenu*>(l);
      MENUBARINFO mbi{sizeof mbi};
      if (!GetMenuBarInfo(h, OBJID_MENU, 0, &mbi)) break;
      RECT wr, rc = mbi.rcBar;
      GetWindowRect(h, &wr);
      OffsetRect(&rc, -wr.left, -wr.top);
      fill(um->hdc, rc, S().th.bg0);
      return 1;
    }
    case 0x92: {  // WM_UAHDRAWMENUITEM
      if (!GetMenu(h)) break;
      UahDrawItem* di = reinterpret_cast<UahDrawItem*>(l);
      char buf[256] = {};
      MENUITEMINFOA mii{};
      mii.cbSize = sizeof mii;
      mii.fMask = MIIM_STRING;
      mii.dwTypeData = buf;
      mii.cch = 255;
      GetMenuItemInfoA(di->um.hmenu, static_cast<UINT>(di->umi.pos), TRUE, &mii);
      const Theme& t = S().th;
      const bool hot = (di->dis.itemState & (ODS_HOTLIGHT | ODS_SELECTED)) != 0;
      fill(di->um.hdc, di->dis.rcItem, hot ? t.btn0 : t.bg0);
      SetBkMode(di->um.hdc, TRANSPARENT);
      SetTextColor(di->um.hdc, t.text);
      DWORD fl = DT_CENTER | DT_SINGLELINE | DT_VCENTER;
      if (di->dis.itemState & ODS_NOACCEL) fl |= DT_HIDEPREFIX;
      DrawTextA(di->um.hdc, buf, -1, &di->dis.rcItem, fl);
      return 1;
    }
    case WM_NCPAINT: case WM_NCACTIVATE: {
      const LRESULT r = call_orig(h, m, w, l);
      menubar_line(h);
      return r;
    }
    case WM_SYSCOMMAND:
      if ((w & 0xFFF0) == 0xF4A0) { open_appearance(h); return 0; }
      break;
    case WM_PARENTNOTIFY:
      if (LOWORD(w) == WM_CREATE && l) style_child(reinterpret_cast<HWND>(l));
      break;
    case WM_SHOWWINDOW: case WM_ACTIVATE:
      if (m == WM_ACTIVATE || w) sweep(h);
      break;
    case WM_NCDESTROY: {
      WNDPROC o = reinterpret_cast<WNDPROC>(GetPropA(h, "F4SkinOld"));
      if (IsWindowUnicode(h)) SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(o)); else SetWindowLongPtrA(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(o));
      const LRESULT r = IsWindowUnicode(h) ? CallWindowProcW(o, h, m, w, l) : CallWindowProcA(o, h, m, w, l);
      RemovePropA(h, "F4SkinOld");
      RemovePropA(h, "F4Skin");
      return r;
    }
    default: break;
  }
  return call_orig(h, m, w, l);
}

inline void skin(HWND h, const std::string& dir = {}) {
  if (!h || !IsWindow(h)) return;
  set_dir(dir);
  if (!GetPropA(h, "F4SkinOld")) {
    const bool uni = IsWindowUnicode(h);
    WNDPROC old = reinterpret_cast<WNDPROC>(uni ? GetWindowLongPtrW(h, GWLP_WNDPROC) : GetWindowLongPtrA(h, GWLP_WNDPROC));
    SetPropA(h, "F4SkinOld", reinterpret_cast<HANDLE>(old));
    SetPropA(h, "F4Skin", reinterpret_cast<HANDLE>(1));
    track(h);
    if (uni) SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(skin_proc)); else SetWindowLongPtrA(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(skin_proc));
    if (HMENU sm = GetSystemMenu(h, FALSE)) {
      AppendMenuA(sm, MF_SEPARATOR, 0, nullptr);
      AppendMenuA(sm, MF_STRING, 0xF4A0, "Appearance...");
    }
  }
  load();
  refresh(h);
}

// ---- the Appearance window (preset + custom colours) ---------------------------------------------------------------------
enum : int { A_PRESET = 3100, A_SW0, A_SW1, A_SW2, A_SW3, A_SW4, A_SW5, A_RESET, A_DONE };
inline HWND& appearance_win() { static HWND w = nullptr; return w; }

inline void appearance_changed() {
  S().rebuild();
  save();
  broadcast();
  if (HWND w = appearance_win()) {
    SendDlgItemMessageA(w, A_PRESET, CB_SETCURSEL, static_cast<WPARAM>(S().idx), 0);
    InvalidateRect(w, nullptr, TRUE);
  }
}

inline LRESULT CALLBACK appearance_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_DRAWITEM: {
      const DRAWITEMSTRUCT* d = reinterpret_cast<const DRAWITEMSTRUCT*>(l);
      const int id = static_cast<int>(d->CtlID);
      if (id >= A_SW0 && id <= A_SW5) {
        const Theme& t = S().th;
        const COLORREF c = role_color(S().base(), id - A_SW0);
        HDC dc = d->hDC;
        RECT r = d->rcItem;
        fill(dc, r, t.bg0);
        RECT b{r.left, r.top, r.right - 1, r.bottom - 1};
        HBRUSH sb = CreateSolidBrush(c);
        HPEN sp = CreatePen(PS_SOLID, 1, t.text);
        HGDIOBJ ob = SelectObject(dc, sb), op = SelectObject(dc, sp);
        RoundRect(dc, b.left, b.top, b.right, b.bottom, 8, 8);
        SelectObject(dc, ob); SelectObject(dc, op);
        DeleteObject(sb); DeleteObject(sp);
        char hex[16];
        std::snprintf(hex, sizeof hex, "#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, luma(c) > 140 ? RGB(0, 0, 0) : RGB(255, 255, 255));
        HGDIOBJ of = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
        DrawTextA(dc, hex, -1, &b, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of);
        return TRUE;
      }
      break;
    }
    case WM_COMMAND: {
      const int id = LOWORD(w), code = HIWORD(w);
      State& s = S();
      if (id == A_PRESET && code == CBN_SELCHANGE) {
        const int i = static_cast<int>(SendDlgItemMessageA(h, A_PRESET, CB_GETCURSEL, 0, 0));
        if (i >= 0) { s.idx = i; appearance_changed(); }
      } else if (id >= A_SW0 && id <= A_SW5 && code == BN_CLICKED) {
        static COLORREF custom[16];
        Base b = s.base();
        CHOOSECOLORA cc{};
        cc.lStructSize = sizeof cc; cc.hwndOwner = h; cc.rgbResult = role_color(b, id - A_SW0); cc.lpCustColors = custom; cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorA(&cc)) {
          set_role(b, id - A_SW0, cc.rgbResult);
          s.custom = b;
          s.idx = kCustom;
          appearance_changed();
        }
      } else if (id == A_RESET && code == BN_CLICKED) {
        s.custom = preset(0);
        s.idx = 0;
        appearance_changed();
      } else if (id == A_DONE && code == BN_CLICKED) {
        ShowWindow(h, SW_HIDE);
      }
      return 0;
    }
    case WM_CLOSE: ShowWindow(h, SW_HIDE); return 0;
    default: break;
  }
  return DefWindowProcA(h, m, w, l);
}

inline void open_appearance(HWND owner) {
  if (HWND w = appearance_win(); w && IsWindow(w)) { ShowWindow(w, SW_SHOW); SetForegroundWindow(w); return; }
  HINSTANCE inst = reinterpret_cast<HINSTANCE>(GetWindowLongPtrA(owner ? owner : GetDesktopWindow(), GWLP_HINSTANCE));
  HMODULE self = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&appearance_proc), &self);
  if (self) inst = self;
  WNDCLASSA wc{};
  wc.lpfnWndProc = appearance_proc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
  wc.lpszClassName = "Furnarchy4Appearance";
  RegisterClassA(&wc);
  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
  RECT rc{0, 0, 300, 296};
  AdjustWindowRectEx(&rc, style, FALSE, WS_EX_TOOLWINDOW);
  RECT sr{200, 150, 600, 400};
  if (owner) GetWindowRect(owner, &sr);
  HWND win = CreateWindowExA(WS_EX_TOOLWINDOW, wc.lpszClassName, "Furnarchy - appearance", style, sr.left + 40, sr.top + 40, rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, inst, nullptr);
  if (!win) return;
  appearance_win() = win;
  auto mk = [&](const char* cls, const char* t, DWORD st, int x, int y, int ww, int hh, int id) {
    HWND c = CreateWindowExA(0, cls, t, WS_CHILD | WS_VISIBLE | st, x, y, ww, hh, win, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageA(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return c;
  };
  mk("STATIC", "Theme", 0, 14, 17, 50, 16, -1);
  HWND combo = mk("COMBOBOX", "", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 70, 13, 216, 140, A_PRESET);
  for (int i = 0; i <= kCustom; ++i) SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(preset_name(i)));
  SendMessageA(combo, CB_SETCURSEL, static_cast<WPARAM>(S().idx), 0);
  mk("STATIC", "Click a colour to change it (this switches the theme to Custom). The theme is shared by all Furnarchy windows.", 0, 14, 44, 272, 30, -1);
  static const char* names[] = {"Background", "Panels", "Borders", "Accent", "Highlight", "Text"};
  for (int i = 0; i < 6; ++i) {
    mk("STATIC", names[i], 0, 14, 84 + i * 30 + 4, 90, 16, -1);
    mk("BUTTON", "", BS_OWNERDRAW | WS_TABSTOP, 110, 84 + i * 30, 176, 24, A_SW0 + i);
  }
  mk("BUTTON", "Reset to Crimson", BS_PUSHBUTTON | WS_TABSTOP, 14, 84 + 6 * 30 + 4, 160, 28, A_RESET);
  mk("BUTTON", "Done", BS_DEFPUSHBUTTON | WS_TABSTOP, 190, 84 + 6 * 30 + 4, 96, 28, A_DONE);
  skin(win);
  ShowWindow(win, SW_SHOW);
}

}  // namespace furn::ui
