#pragma once
// The local WebSocket server for the Spicetify Connect API extension: listens on 127.0.0.1 (loopback only) and keeps the latest track.
// One background thread; stop() joins it.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "spice_logic.hpp"

namespace amp {

class SpiceServer {
 public:
  SpiceServer() = default;
  SpiceServer(const SpiceServer&) = delete;
  SpiceServer& operator=(const SpiceServer&) = delete;
  ~SpiceServer() { stop(); }

  /// Returns "" on success, otherwise why it could not listen.
  std::string start(unsigned short port) {
    if (th_.joinable()) return {};
    WSADATA wd{};
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return "Winsock could not start";
    wsa_ = true;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return "could not create a socket";
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
      const int e = WSAGetLastError();
      closesocket(s);
      note("bind failed on port " + std::to_string(port) + ", error " + std::to_string(e));
      return "port " + std::to_string(port) + " is not available (error " + std::to_string(e) + "; another program may be using it)";
    }
    if (listen(s, 8) != 0) { closesocket(s); return "could not listen"; }
    listen_ = s;
    port_ = port;
    quit_ = false;
    have_ = false;
    clients_ = 0;
    msgs_ = 0;
    note("listening on 127.0.0.1:" + std::to_string(port));
    th_ = std::thread([this] { run(); });
    return {};
  }
  void stop() {
    if (th_.joinable()) {
      quit_ = true;
      th_.join();
    }
    if (listen_ != INVALID_SOCKET) { closesocket(listen_); listen_ = INVALID_SOCKET; }
    if (wsa_) { WSACleanup(); wsa_ = false; }
  }
  [[nodiscard]] bool running() const { return th_.joinable(); }
  /// Diagnostic lines produced since the last call (listener, connections, handshakes, first messages).
  std::vector<std::string> take_events() {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<std::string> v;
    v.swap(events_);
    return v;
  }
  [[nodiscard]] unsigned short port() const { return port_; }

  struct Snapshot {
    spice::Track track;
    bool have = false;      // a track has been received on a connection that is still open
    std::size_t clients = 0;  // WebSocket connections from the extension
  };
  Snapshot snapshot() {
    std::lock_guard<std::mutex> g(mu_);
    Snapshot s;
    s.track = track_;
    s.have = have_ && clients_ > 0;
    s.clients = clients_;
    return s;
  }

 private:
  struct Conn {
    SOCKET s = INVALID_SOCKET;
    std::string head;       // bytes before the upgrade completed
    bool ws = false;
    spice::FrameReader reader;
  };
  void note(const std::string& e) {
    std::lock_guard<std::mutex> g(mu_);
    if (events_.size() < 200) events_.push_back(e);
  }
  static void send_all(SOCKET s, const std::string& d) {
    std::size_t off = 0;
    while (off < d.size()) {
      const int n = send(s, d.data() + off, static_cast<int>(d.size() - off), 0);
      if (n <= 0) return;
      off += static_cast<std::size_t>(n);
    }
  }
  /// Handles bytes from one connection; returns false when it should be closed.
  bool pump(Conn& c, const char* d, std::size_t n) {
    if (!c.ws) {
      c.head.append(d, n);
      spice::Request rq;
      bool bad = false;
      const std::size_t used = spice::parse_request(c.head, rq, bad);
      if (bad) return false;
      if (used == 0) return true;
      bool up = false;
      send_all(c.s, spice::handshake_response(rq, up));
      note(std::string(up ? "WebSocket upgrade accepted" : "plain HTTP request (not a WebSocket upgrade)") + ": " + rq.method + " " + rq.path +
           " origin=[" + rq.header("origin") + "] ua=[" + rq.header("user-agent").substr(0, 80) + "]");
      if (!up) return false;
      c.ws = true;
      const std::string rest = c.head.substr(used);
      c.head.clear();
      if (!rest.empty()) c.reader.feed(rest.data(), rest.size());
    } else {
      c.reader.feed(d, n);
    }
    spice::Frame f;
    bool bad = false;
    while (c.reader.next(f, bad)) {
      if (f.op == 8) { send_all(c.s, spice::make_frame(8, "")); return false; }
      if (f.op == 9) { send_all(c.s, spice::make_frame(10, f.payload)); continue; }
      if (f.op != 1) { note("non-text frame, opcode " + std::to_string(f.op) + ", " + std::to_string(f.payload.size()) + " bytes"); continue; }
      spice::Track t;
      const bool ok = spice::extract_track(f.payload, t);
      if (msgs_ < 6) note(std::string("message ") + (ok ? "understood" : "NOT understood") + " (" + std::to_string(f.payload.size()) + " bytes): " + f.payload.substr(0, 400));
      ++msgs_;
      if (ok) {
        std::lock_guard<std::mutex> g(mu_);
        track_ = t;
        have_ = true;
      }
    }
    return !bad;
  }
  void run() {
    std::vector<Conn> conns;
    while (!quit_) {
      fd_set rd;
      FD_ZERO(&rd);
      FD_SET(listen_, &rd);
      for (const auto& c : conns) FD_SET(c.s, &rd);
      timeval tv{0, 100000};
      const int r = select(0, &rd, nullptr, nullptr, &tv);
      if (r > 0 && FD_ISSET(listen_, &rd)) {
        SOCKET c = accept(listen_, nullptr, nullptr);
        if (c != INVALID_SOCKET) {
          note("connection accepted");
          DWORD to = 1500;
          setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof to);
          if (conns.size() >= 8) { closesocket(conns.front().s); conns.erase(conns.begin()); }
          Conn nc;
          nc.s = c;
          conns.push_back(std::move(nc));
        }
      }
      if (r > 0) {
        for (std::size_t i = 0; i < conns.size();) {
          bool keep = true;
          if (FD_ISSET(conns[i].s, &rd)) {
            char buf[8192];
            const int n = recv(conns[i].s, buf, sizeof buf, 0);
            keep = n > 0 && pump(conns[i], buf, static_cast<std::size_t>(n));
          }
          if (!keep) { closesocket(conns[i].s); conns.erase(conns.begin() + static_cast<std::ptrdiff_t>(i)); } else ++i;
        }
      }
      std::size_t live = 0;
      for (const auto& c : conns) live += c.ws ? 1 : 0;
      std::lock_guard<std::mutex> g(mu_);
      clients_ = live;
    }
    for (auto& c : conns) closesocket(c.s);
  }

  std::thread th_;
  std::atomic<bool> quit_{false};
  SOCKET listen_ = INVALID_SOCKET;
  bool wsa_ = false;
  unsigned short port_ = spice::kDefaultPort;
  std::mutex mu_;
  spice::Track track_;
  bool have_ = false;
  std::size_t clients_ = 0;
  std::vector<std::string> events_;
  std::size_t msgs_ = 0;
};

}  // namespace amp
