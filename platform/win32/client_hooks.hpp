#pragma once
// Installs the in-process patches on Furcadia.exe described by a ClientProfile.
#include <windows.h>

#include <functional>
#include <string>

#include "furn/client_profile.hpp"

namespace furn::win {

struct ClientHookCallbacks {
  /// A line is about to enter the chat box. Return nullptr to swallow it, or the text to use.
  std::function<const char*(const char*)> chatbox;
  /// The player context menu is opening for `name`.
  std::function<void(const char*)> player_menu;
};

class ClientHooks {
 public:
  /// Installs everything the profile supports. Each step verifies the expected bytes first and is
  /// skipped (with a reason in `report`) when the code is not what we expect.
  bool install(const ClientProfile& profile, ClientHookCallbacks callbacks, std::string* report);
  /// Off by default. When on, '|' in chat text is shown literally, but the client then also shows player names as "Honey|Dipper".
  void set_allow_pipes(bool on) { allow_pipes_ = on; }
  [[nodiscard]] bool chatbox_hooked() const noexcept { return chatbox_hooked_; }
  [[nodiscard]] bool menu_hooked() const noexcept { return menu_hooked_; }

  /// Shows `text` in the chat box using the client's own helper. False if unavailable.
  bool push_sysmsg(const char* text) const;

 private:
  ClientProfile profile_;
  bool chatbox_hooked_ = false;
  bool menu_hooked_ = false;
  bool allow_pipes_ = false;
};

}  // namespace furn::win
