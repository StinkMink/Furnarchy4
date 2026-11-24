#pragma once
// Lets modules add items to the client's player right-click menu.
//
// The 3.x client builds that popup from a resource menu and calls user32!TrackPopupMenu without TPM_RETURNCMD,
// so the choice arrives as a WM_COMMAND. We hook TrackPopupMenu in the client's IAT: while a player menu is
// pending (the SHOWPLAYERMENU hook told us the name) we append our items, track with TPM_RETURNCMD, remove our
// items again (the client re-uses the same HMENU), and either handle the choice or forward the client's own
// command as the WM_COMMAND it expected.
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace furn::win {

class PlayerMenuExt {
 public:
  static PlayerMenuExt& instance();
  /// Hooks TrackPopupMenu in `exe`. `on_command(id, player)` runs when one of our items is chosen.
  bool install(HMODULE exe, std::function<void(int, const std::string&)> on_command);
  [[nodiscard]] bool active() const noexcept { return active_; }

  int add(const std::string& label);
  void remove(int id);
  void check(int id, bool on);
  /// The client is about to show the player menu for `player`.
  void arm(const std::string& player);

  // Used by the hook.
  BOOL track(HMENU m, UINT flags, int x, int y, int reserved, HWND hwnd, const RECT* rc);

 private:
  struct Item { int id; std::string label; bool checked; };
  std::vector<Item> items_;
  int next_id_ = 1;
  bool active_ = false;
  std::string player_;
  DWORD armed_at_ = 0;
  std::function<void(int, const std::string&)> on_command_;
  using Fn = BOOL(WINAPI*)(HMENU, UINT, int, int, int, HWND, const RECT*);
  Fn real_ = nullptr;
};

}  // namespace furn::win
