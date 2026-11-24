#include "player_menu.hpp"

#include <algorithm>

#include "iat.hpp"

namespace furn::win {

namespace {
constexpr UINT kBase = 0xF600;  // WM_COMMAND ids we use; far above anything the client's resource menu defines
BOOL WINAPI hk_track(HMENU m, UINT flags, int x, int y, int r, HWND hwnd, const RECT* rc) {
  return PlayerMenuExt::instance().track(m, flags, x, y, r, hwnd, rc);
}
}  // namespace

PlayerMenuExt& PlayerMenuExt::instance() {
  static PlayerMenuExt p;
  return p;
}

bool PlayerMenuExt::install(HMODULE exe, std::function<void(int, const std::string&)> on_command) {
  on_command_ = std::move(on_command);
  void* prev = hook_import(exe, "user32.dll", "TrackPopupMenu", reinterpret_cast<void*>(&hk_track));
  if (!prev) return false;
  real_ = reinterpret_cast<Fn>(prev);
  active_ = true;
  return true;
}

int PlayerMenuExt::add(const std::string& label) {
  if (!active_) return 0;
  items_.push_back({next_id_, label, false});
  return next_id_++;
}
void PlayerMenuExt::remove(int id) {
  items_.erase(std::remove_if(items_.begin(), items_.end(), [id](const Item& i) { return i.id == id; }), items_.end());
}
void PlayerMenuExt::check(int id, bool on) {
  for (auto& i : items_) if (i.id == id) i.checked = on;
}
void PlayerMenuExt::arm(const std::string& player) {
  player_ = player;
  armed_at_ = GetTickCount();
}

BOOL PlayerMenuExt::track(HMENU m, UINT flags, int x, int y, int reserved, HWND hwnd, const RECT* rc) {
  const bool ours = !items_.empty() && armed_at_ && GetTickCount() - armed_at_ < 2000 && m && !(flags & TPM_RETURNCMD);
  if (!ours) return real_(m, flags, x, y, reserved, hwnd, rc);
  armed_at_ = 0;  // one popup per arm
  const int before = GetMenuItemCount(m);
  AppendMenuA(m, MF_SEPARATOR, 0, nullptr);
  for (const auto& it : items_)
    AppendMenuA(m, MF_STRING | (it.checked ? MF_CHECKED : 0), kBase + static_cast<UINT>(it.id), it.label.c_str());
  const BOOL cmd = real_(m, flags | TPM_RETURNCMD, x, y, reserved, hwnd, rc);
  // Take our items (and the separator) out again: the client re-uses this HMENU for the next right-click.
  for (const auto& it : items_) RemoveMenu(m, kBase + static_cast<UINT>(it.id), MF_BYCOMMAND);
  const int now = GetMenuItemCount(m);
  if (now > before) RemoveMenu(m, static_cast<UINT>(before), MF_BYPOSITION);
  const auto id = static_cast<UINT>(cmd);
  if (id >= kBase && id < kBase + 0x400) {
    const int mine = static_cast<int>(id - kBase);
    const std::string who = player_;
    if (on_command_) on_command_(mine, who);
  } else if (id) {
    // The client expected the system to post this itself.
    PostMessageA(hwnd, WM_COMMAND, MAKEWPARAM(id, 0), 0);
  }
  return 0;
}

}  // namespace furn::win
