#include <map>
#include "socket_hooks.hpp"

#include "iat.hpp"
#include "win_util.hpp"

namespace furn::win {

namespace {

constexpr const char* kDll = "wsock32.dll";

class WinTransport final : public Transport {
 public:
  SOCKET sock = INVALID_SOCKET;
  bool peer_closed = false;
  int last_error = 0;

  int (WSAAPI* real_recv)(SOCKET, char*, int, int) = nullptr;
  int (WSAAPI* real_send)(SOCKET, const char*, int, int) = nullptr;

  int read(char* buf, int max) override {
    const int r = real_recv(sock, buf, max, 0);
    if (r > 0) return r;
    if (r == 0) {
      peer_closed = true;
      return -1;
    }
    const int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) return 0;
    last_error = err;
    return -1;
  }
  int write(const char* buf, int size) override {
    if (size == 0) return 0;
    const int r = real_send(sock, buf, size, 0);
    if (r >= 0) return r;
    const int err = WSAGetLastError();
    if (err == WSAEWOULDBLOCK) return 0;
    last_error = err;
    return -1;
  }
};

// Furcadia 3.x sends "starttls" and then upgrades the game socket with OpenSSL (ssleay32.dll).
// After that the client's own recv()/send() are never called for the game socket; it calls
// SSL_read()/SSL_write() with *plaintext* buffers. Those are the points we hook, and this transport
// lets the same NetProxy work on top of them.
using SslIoFn = int(__cdecl*)(void*, void*, int);
using SslGetFdFn = int(__cdecl*)(const void*);
using SslGetErrorFn = int(__cdecl*)(const void*, int);

class TlsTransport final : public Transport {
 public:
  void* ssl = nullptr;
  bool active = false;
  bool peer_closed = false;
  SslIoFn real_read = nullptr;
  SslIoFn real_write = nullptr;
  SslGetErrorFn get_error = nullptr;

  int classify(int ret) {
    const int err = get_error ? get_error(ssl, ret) : 1;
    if (err == 2 /*WANT_READ*/ || err == 3 /*WANT_WRITE*/) return 0;
    if (err == 6 /*ZERO_RETURN*/) peer_closed = true;
    return -1;
  }
  int read(char* buf, int max) override {
    const int r = real_read(ssl, buf, max);
    return r > 0 ? r : classify(r);
  }
  int write(const char* buf, int size) override {
    if (size == 0) return 0;
    const int r = real_write(ssl, const_cast<char*>(buf), size);
    return r > 0 ? r : classify(r);
  }
};

bool is_game_port(unsigned short port) {
  switch (port) {  // lightbringer's published listening ports (+ the 650x family)
    case 6500: case 6501: case 6502: case 6503: case 5000: case 2300: case 22: case 21: return true;
    default: return false;
  }
}

struct State {
  TlsTransport tls;
  SslGetFdFn ssl_get_fd = nullptr;
  int ssl_logged = 0;
  bool tracked_known_port = false;
  int sends_logged = 0;
  int recvs_logged = 0;
  NetProxy* proxy = nullptr;
  WinTransport transport;
  struct Sel { HWND wnd; UINT msg; };
  std::map<SOCKET, Sel> selects;  // WSAAsyncSelect calls seen per socket (the client usually calls it BEFORE connect)
  HWND notify_wnd = nullptr;
  UINT notify_msg = 0;

  int (WSAAPI* real_connect)(SOCKET, const sockaddr*, int) = nullptr;
  int (WSAAPI* real_close)(SOCKET) = nullptr;
  int (WSAAPI* real_select)(SOCKET, HWND, u_int, long) = nullptr;
};
State g;

Transport& active_transport() {
  return g.tls.active ? static_cast<Transport&>(g.tls) : static_cast<Transport&>(g.transport);
}

bool is_game_ssl(void* ssl) {
  if (g.tls.active) return ssl == g.tls.ssl;
  if (!g.ssl_get_fd || g.transport.sock == INVALID_SOCKET) return false;
  return static_cast<SOCKET>(g.ssl_get_fd(ssl)) == g.transport.sock;
}

int __cdecl hk_ssl_read(void* ssl, void* buf, int len) {
  if (!is_game_ssl(ssl)) return g.tls.real_read(ssl, buf, len);
  if (!g.tls.active) {
    g.tls.active = true;
    g.tls.ssl = ssl;
    g.tls.peer_closed = false;
    log("TLS upgrade detected: plaintext now flows through SSL_read/SSL_write");
  }
  const ClientRecv r = g.proxy->client_recv(g.tls, static_cast<char*>(buf), static_cast<std::size_t>(len));
  if (g.ssl_logged < 6) { ++g.ssl_logged; log("SSL_read -> " + std::to_string(r.bytes) + " bytes to client"); }
  if (r.bytes > 0) return r.bytes;
  if (g.tls.peer_closed) return 0;
  return -1;  // the last real SSL_read said WANT_READ, which is what SSL_get_error() will report
}

int __cdecl hk_ssl_write(void* ssl, const void* buf, int len) {
  if (!is_game_ssl(ssl)) return g.tls.real_write(ssl, const_cast<void*>(buf), len);
  if (!g.tls.active) {
    g.tls.active = true;
    g.tls.ssl = ssl;
    g.tls.peer_closed = false;
    log("TLS upgrade detected (on write)");
  }
  if (g.ssl_logged < 12) {
    ++g.ssl_logged;
    log("SSL_write: len " + std::to_string(len) + " first byte " +
        std::to_string(len > 0 ? static_cast<unsigned>(static_cast<const unsigned char*>(buf)[0]) : 0u));
  }
  const int r = g.proxy->client_send(g.tls, static_cast<const char*>(buf), static_cast<std::size_t>(len));
  return r;
}

int WSAAPI hk_connect(SOCKET s, const sockaddr* addr, int len) {
  const int r = g.real_connect(s, addr, len);
  const int saved = WSAGetLastError();
  const bool pending = r == SOCKET_ERROR && saved == WSAEWOULDBLOCK;
  if (r == 0 || pending) {
    unsigned short port = 0;
    if (addr && addr->sa_family == AF_INET && len >= static_cast<int>(sizeof(sockaddr_in)))
      port = ntohs(reinterpret_cast<const sockaddr_in*>(addr)->sin_port);
    const bool known = is_game_port(port);
    log("connect: socket " + std::to_string(static_cast<unsigned long long>(s)) + " port " + std::to_string(port) +
        (known ? " (game port)" : ""));
    // The client may open other sockets; prefer one on a known game port, otherwise take the first.
    const bool take = g.transport.sock == INVALID_SOCKET || (known && !g.tracked_known_port);
    if (take) {
      g.transport.sock = s;
      g.transport.peer_closed = false;
      g.transport.last_error = 0;
      g.tracked_known_port = known;
      g.tls.active = false;
      g.tls.ssl = nullptr;
      if (const auto it = g.selects.find(s); it != g.selects.end()) {
        g.notify_wnd = it->second.wnd;
        g.notify_msg = it->second.msg;
        log("notify window taken from the earlier WSAAsyncSelect on this socket");
      }
      g.proxy->begin_connect();
      g.proxy->connect_finished(true);
      log("tracking socket " + std::to_string(static_cast<unsigned long long>(s)) + " as the game socket");
    }
  }
  WSASetLastError(saved);
  return r;
}

int WSAAPI hk_close(SOCKET s) {
  g.selects.erase(s);
  if (s == g.transport.sock) {
    g.transport.sock = INVALID_SOCKET;
    g.tracked_known_port = false;
    g.tls.active = false;
    g.tls.ssl = nullptr;
    log("game socket closed");
    g.proxy->closed();
  }
  return g.real_close(s);
}

int WSAAPI hk_select(SOCKET s, HWND hwnd, u_int msg, long events) {
  if (hwnd && msg) g.selects[s] = {hwnd, msg};
  else g.selects.erase(s);
  if (s == g.transport.sock && hwnd && msg) {
    g.notify_wnd = hwnd;
    g.notify_msg = msg;
  }
  return g.real_select(s, hwnd, msg, events);
}

int WSAAPI hk_recv(SOCKET s, char* buf, int len, int flags) {
  if (s != g.transport.sock || flags != 0 || g.proxy->state() < NetState::Connected)
    return g.transport.real_recv(s, buf, len, flags);
  const ClientRecv r = g.proxy->client_recv(g.transport, buf, static_cast<std::size_t>(len));
  if (r.bytes > 0) return r.bytes;
  if (g.transport.peer_closed) return 0;
  if (g.transport.last_error) {
    WSASetLastError(g.transport.last_error);
    return SOCKET_ERROR;
  }
  WSASetLastError(WSAEWOULDBLOCK);
  return SOCKET_ERROR;
}

int WSAAPI hk_send(SOCKET s, const char* buf, int len, int flags) {
  if (g.sends_logged < 12) {
    ++g.sends_logged;
    log("send(): socket " + std::to_string(static_cast<unsigned long long>(s)) + (s == g.transport.sock ? " [game]" : " [other]") +
        " len " + std::to_string(len) + " flags " + std::to_string(flags) + " first byte " +
        std::to_string(len > 0 ? static_cast<unsigned>(static_cast<unsigned char>(buf[0])) : 0u));
  }
  if (s != g.transport.sock || flags != 0) return g.transport.real_send(s, buf, len, flags);
  const int r = g.proxy->client_send(g.transport, buf, static_cast<std::size_t>(len));
  if (r < 0 && g.transport.last_error) WSASetLastError(g.transport.last_error);
  return r;
}

}  // namespace

bool SocketHooks::install(HMODULE exe, NetProxy& proxy) {
  g.proxy = &proxy;
  g.transport.sock = INVALID_SOCKET;
  g.real_close = reinterpret_cast<decltype(g.real_close)>(hook_import_ordinal(exe, kDll, 3, reinterpret_cast<void*>(&hk_close)));
  g.real_connect = reinterpret_cast<decltype(g.real_connect)>(hook_import_ordinal(exe, kDll, 4, reinterpret_cast<void*>(&hk_connect)));
  g.transport.real_recv = reinterpret_cast<decltype(g.transport.real_recv)>(hook_import_ordinal(exe, kDll, 16, reinterpret_cast<void*>(&hk_recv)));
  g.transport.real_send = reinterpret_cast<decltype(g.transport.real_send)>(hook_import_ordinal(exe, kDll, 19, reinterpret_cast<void*>(&hk_send)));
  g.real_select = reinterpret_cast<decltype(g.real_select)>(hook_import_ordinal(exe, kDll, 101, reinterpret_cast<void*>(&hk_select)));
  // OpenSSL imports are by ordinal, so find the real functions by name in ssleay32.dll and patch
  // every IAT slot of the exe that points at them.
  if (HMODULE ssl_dll = GetModuleHandleW(L"ssleay32.dll")) {
    auto fn = [&](const char* n) { return reinterpret_cast<void*>(GetProcAddress(ssl_dll, n)); };
    g.tls.real_read = reinterpret_cast<SslIoFn>(fn("SSL_read"));
    g.tls.real_write = reinterpret_cast<SslIoFn>(fn("SSL_write"));
    g.tls.get_error = reinterpret_cast<SslGetErrorFn>(fn("SSL_get_error"));
    g.ssl_get_fd = reinterpret_cast<SslGetFdFn>(fn("SSL_get_fd"));
    if (g.tls.real_read && g.tls.real_write && g.tls.get_error && g.ssl_get_fd) {
      const int nr = hook_import_by_value(exe, reinterpret_cast<void*>(g.tls.real_read), reinterpret_cast<void*>(&hk_ssl_read));
      const int nw = hook_import_by_value(exe, reinterpret_cast<void*>(g.tls.real_write), reinterpret_cast<void*>(&hk_ssl_write));
      log("SSL hooks: SSL_read slots patched " + std::to_string(nr) + ", SSL_write slots patched " + std::to_string(nw));
    } else {
      log("SSL hooks: ssleay32.dll found but SSL_read/SSL_write/SSL_get_error/SSL_get_fd not all exported");
    }
  } else {
    log("SSL hooks: ssleay32.dll is not loaded");
  }
  const bool ok = g.real_close && g.real_connect && g.transport.real_recv && g.transport.real_send && g.real_select;
  if (!ok) log("socket hooks: one or more WSOCK32 imports were not found");
  return ok;
}

void SocketHooks::wake_client() {
  static bool warned = false;
  if (!g.notify_wnd && !warned) { warned = true; log("wake_client: no WSAAsyncSelect window known; injected text waits for real traffic"); }
  if (g.notify_wnd && g.transport.sock != INVALID_SOCKET)
    PostMessageA(g.notify_wnd, g.notify_msg, static_cast<WPARAM>(g.transport.sock), MAKELPARAM(FD_READ, 0));
}

void SocketHooks::flush() {
  if (g.proxy && g.transport.sock != INVALID_SOCKET && g.proxy->has_pending_outbound())
    g.proxy->flush_outbound(active_transport());
}

bool SocketHooks::connected() const noexcept {
  return g.transport.sock != INVALID_SOCKET && g.proxy && g.proxy->state() == NetState::Connected;
}

HWND SocketHooks::client_window() const noexcept { return g.notify_wnd; }

SocketHooks& socket_hooks() {
  static SocketHooks* h = new SocketHooks;  // leaked on purpose (see Runtime::instance)
  return *h;
}

}  // namespace furn::win
