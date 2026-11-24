#include "tray.hpp"

#include <shellapi.h>

#include <string>

namespace furn::win {
namespace {
constexpr UINT kTrayMsg = WM_APP + 0x51;
constexpr UINT kTrayId = 1;
constexpr UINT kCmdRestore = 1, kCmdClose = 2;
TrayMinimizer* g_tray = nullptr;  // one client window per process
}  // namespace

TrayMinimizer::~TrayMinimizer() {
  // The process is ending (or the DLL is going away): put the window back if it is hidden, and drop the icon.
  if (in_tray_ && top_ && IsWindow(top_)) ShowWindow(top_, SW_SHOW);
  remove_icon();
  detach();
}

bool TrayMinimizer::attach(HWND top) {
  if (top_ == top) return true;
  if (!top || !IsWindow(top) || top_) return false;
  unicode_ = IsWindowUnicode(top) != FALSE;
  taskbar_created_ = RegisterWindowMessageW(L"TaskbarCreated");
  g_tray = this;
  top_ = top;
  old_proc_ = reinterpret_cast<WNDPROC>(unicode_ ? SetWindowLongPtrW(top, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&TrayMinimizer::proc))
                                                 : SetWindowLongPtrA(top, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&TrayMinimizer::proc)));
  if (!old_proc_) { top_ = nullptr; g_tray = nullptr; return false; }
  return true;
}

void TrayMinimizer::detach() {
  if (!top_ || !old_proc_) return;
  if (IsWindow(top_)) {
    // Only unhook if nobody subclassed after us; otherwise leave our (harmless, forwarding) proc in place.
    const LONG_PTR cur = unicode_ ? GetWindowLongPtrW(top_, GWLP_WNDPROC) : GetWindowLongPtrA(top_, GWLP_WNDPROC);
    if (cur == reinterpret_cast<LONG_PTR>(&TrayMinimizer::proc)) {
      if (unicode_) SetWindowLongPtrW(top_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old_proc_));
      else SetWindowLongPtrA(top_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(old_proc_));
      g_tray = nullptr;
    }
  }
  top_ = nullptr;
  old_proc_ = nullptr;
}

LRESULT CALLBACK TrayMinimizer::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  TrayMinimizer* self = g_tray;
  if (!self || !self->old_proc_) return DefWindowProcW(h, m, w, l);
  return self->handle(h, m, w, l);
}

LRESULT TrayMinimizer::handle(HWND h, UINT m, WPARAM w, LPARAM l) {
  const auto forward = [&] { return unicode_ ? CallWindowProcW(old_proc_, h, m, w, l) : CallWindowProcA(old_proc_, h, m, w, l); };
  if (m == WM_SYSCOMMAND && (w & 0xFFF0) == SC_MINIMIZE && enabled_ && !in_tray_) {
    minimize_now();
    return 0;
  }
  if (m == kTrayMsg) {
    switch (LOWORD(l)) {
      case WM_LBUTTONUP: case WM_LBUTTONDBLCLK: case 0x400 /* NIN_SELECT */: case 0x401 /* NIN_KEYSELECT */: restore(); break;
      case WM_RBUTTONUP: case WM_CONTEXTMENU: show_menu(); break;
      default: break;
    }
    return 0;
  }
  if (taskbar_created_ && m == taskbar_created_ && in_tray_) add_icon();  // Explorer restarted: its icons are gone
  if (m == WM_CLOSE || m == WM_DESTROY) {
    remove_icon();
    in_tray_ = false;
  }
  if (m == WM_NCDESTROY) {
    const LRESULT r = forward();
    detach();
    return r;
  }
  return forward();
}

void TrayMinimizer::add_icon() {
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof nid;
  nid.hWnd = top_;
  nid.uID = kTrayId;
  nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
  nid.uCallbackMessage = kTrayMsg;
  HICON icon = reinterpret_cast<HICON>(SendMessageW(top_, WM_GETICON, ICON_SMALL, 0));
  if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(top_, GCLP_HICONSM));
  if (!icon) icon = reinterpret_cast<HICON>(GetClassLongPtrW(top_, GCLP_HICON));
  if (!icon) icon = LoadIconW(nullptr, IDI_APPLICATION);
  nid.hIcon = icon;
  wchar_t title[128] = {};
  GetWindowTextW(top_, title, 127);
  wcsncpy(nid.szTip, title[0] ? title : L"Furcadia", 127);
  if (!Shell_NotifyIconW(NIM_ADD, &nid)) Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayMinimizer::remove_icon() {
  if (!top_) return;
  NOTIFYICONDATAW nid{};
  nid.cbSize = sizeof nid;
  nid.hWnd = top_;
  nid.uID = kTrayId;
  Shell_NotifyIconW(NIM_DELETE, &nid);
}

bool TrayMinimizer::minimize_now() {
  if (!top_ || !IsWindow(top_)) return false;
  if (in_tray_) return true;
  add_icon();
  in_tray_ = true;
  ShowWindow(top_, SW_HIDE);  // hides the taskbar button and the windows the client owns
  return true;
}

void TrayMinimizer::restore() {
  if (!top_ || !IsWindow(top_)) return;
  remove_icon();
  in_tray_ = false;
  ShowWindow(top_, SW_SHOW);
  if (IsIconic(top_)) ShowWindow(top_, SW_RESTORE);
  SetForegroundWindow(top_);
}

void TrayMinimizer::show_menu() {
  HMENU menu = CreatePopupMenu();
  AppendMenuW(menu, MF_STRING, kCmdRestore, L"Restore");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kCmdClose, L"Close Furcadia");
  SetMenuDefaultItem(menu, kCmdRestore, FALSE);
  POINT pt{};
  GetCursorPos(&pt);
  SetForegroundWindow(top_);  // so the menu closes when the user clicks elsewhere
  const UINT cmd = static_cast<UINT>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, top_, nullptr));
  PostMessageW(top_, WM_NULL, 0, 0);
  DestroyMenu(menu);
  if (cmd == kCmdRestore) restore();
  else if (cmd == kCmdClose) {
    restore();
    PostMessageW(top_, WM_CLOSE, 0, 0);
  }
}

}  // namespace furn::win
