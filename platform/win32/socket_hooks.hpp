#pragma once
// Winsock IAT hooks that feed the portable NetProxy. Furcadia 3.x imports WSOCK32 by ordinal
// (3 closesocket, 4 connect, 16 recv, 19 send, 101 WSAAsyncSelect).
#include <winsock2.h>
#include <windows.h>

#include "furn/net_proxy.hpp"

namespace furn::win {

class SocketHooks {
 public:
  /// Installs the hooks into the main executable's import table. `proxy` must outlive the hooks.
  bool install(HMODULE exe, NetProxy& proxy);
  /// Asks the client to call recv() again (posts FD_READ to its socket window).
  void wake_client();
  /// Flushes any queued outbound bytes without blocking (call from the timer).
  void flush();
  [[nodiscard]] bool connected() const noexcept;
  /// The client window that receives socket notifications (its main window), or null.
  [[nodiscard]] HWND client_window() const noexcept;
};

SocketHooks& socket_hooks();

}  // namespace furn::win
