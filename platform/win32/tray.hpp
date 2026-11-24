#pragma once
// Minimize the Furcadia client to the system tray: the window is hidden (and its taskbar button with it) and a notification-area
// icon brings it back. Works by subclassing the client's top-level window.
#include <windows.h>

namespace furn::win {

class TrayMinimizer {
 public:
  TrayMinimizer() = default;
  TrayMinimizer(const TrayMinimizer&) = delete;
  TrayMinimizer& operator=(const TrayMinimizer&) = delete;
  ~TrayMinimizer();

  /// Starts watching the client's top-level window. Call again with the same window is harmless; returns false if it can't.
  bool attach(HWND top);
  [[nodiscard]] bool attached() const { return top_ != nullptr; }

  /// When on, the minimize button sends the client to the tray.
  void set_enabled(bool on) { enabled_ = on; }
  [[nodiscard]] bool enabled() const { return enabled_; }

  /// Hides the client to the tray right now (whatever the setting is).
  bool minimize_now();
  void restore();
  [[nodiscard]] bool in_tray() const { return in_tray_; }

 private:
  static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
  LRESULT handle(HWND, UINT, WPARAM, LPARAM);
  void add_icon();
  void remove_icon();
  void detach();
  void show_menu();

  HWND top_ = nullptr;
  WNDPROC old_proc_ = nullptr;
  bool unicode_ = true;
  bool enabled_ = false;
  bool in_tray_ = false;
  UINT taskbar_created_ = 0;
};

}  // namespace furn::win
