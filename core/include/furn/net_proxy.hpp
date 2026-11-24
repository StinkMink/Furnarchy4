#pragma once
// NetProxy: the transparent man-in-the-middle between the Furcadia client and its main game
// socket. It owns the byte<->line framing, runs lines through the Pipeline, and hands the
// processed bytes back to the client. It is completely independent of Winsock: the Windows
// layer implements `Transport` (recv/send on the real socket) and feeds it the client's
// own recv()/send() calls. That makes the whole proxy unit-testable.
#include <cstddef>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "furn/line_buffer.hpp"
#include "furn/pipeline.hpp"

namespace furn {

enum class NetState { Disconnected, Connecting, Negotiating, Connected };

/// Abstraction over the real (already connected) socket.
class Transport {
 public:
  virtual ~Transport() = default;
  /// Reads up to `max` bytes. Returns >0 bytes read, 0 if none available right now,
  /// or -1 on a hard error / closed connection.
  virtual int read(char* buf, int max) = 0;
  /// Writes bytes. Returns bytes written (>=0; 0 means the socket would block) or -1 on error.
  virtual int write(const char* buf, int size) = 0;
};

struct NetProxyConfig {
  std::size_t send_chunk = 256;        ///< Max bytes handed to write() at once.
  std::size_t max_outbound_line = 4096;  ///< Longest line sent; Dice of Fate lines reach ~3980 bytes.
};

struct ClientRecv {
  int bytes = 0;           ///< Bytes placed in the client's buffer.
  bool would_block = false;///< Nothing to deliver right now (client should see WSAEWOULDBLOCK).
};

class NetProxy {
 public:
  struct Hooks {
    std::function<void(NetState)> state_changed;  ///< Connected/Disconnected notifications.
    std::function<void()> wake_client;            ///< Ask the client to call recv() again.
    std::function<void(std::string_view)> warn;   ///< User-visible warning text.
  };

  NetProxy(Pipeline& inbound, Pipeline& outbound, Hooks hooks, NetProxyConfig cfg = {});

  // ---- connection life cycle (driven by the Windows layer) ----------------------------
  void begin_connect();                 ///< The client started connecting the main socket.
  void connect_finished(bool ok);       ///< FD_CONNECT: ok -> negotiating (maybe SOCKS).
  void closed();                        ///< Socket closed / FD_CLOSE.
  void session_confirmed();             ///< Out-of-band proof we're past negotiation (screen load).
  [[nodiscard]] NetState state() const noexcept { return state_; }

  // ---- the client's own socket calls ---------------------------------------------------
  /// Client called recv(): drain the real socket, process lines, hand back finished bytes.
  ClientRecv client_recv(Transport& t, char* buf, std::size_t max);
  /// Client called send(): queue the bytes as outbound lines. Returns bytes "sent" (== size).
  /// May return `passthrough_size` > 0 handled via t if a SOCKS handshake is in progress.
  int client_send(Transport& t, const char* buf, std::size_t size);

  // ---- injection (modules/commands) -----------------------------------------------------
  /// Queue a line as if the server sent it. Returns its sequence number.
  std::size_t inject_inbound_line(std::string_view line, Origin origin = Origin::Generated);
  /// Queue a line as if the client sent it.
  std::size_t inject_outbound_line(std::string_view line, Origin origin = Origin::Generated);
  void inject_inbound_bytes(std::string_view bytes);
  void inject_outbound_bytes(std::string_view bytes);

  // ---- pumping ---------------------------------------------------------------------------
  /// Runs all queued lines through the pipelines. Call from the UI thread (a "batch").
  void pump();
  /// Tries to flush finalised outbound bytes to the socket. Never blocks; returns false
  /// on hard error. Call after pump() and on writable notifications / timer ticks.
  bool flush_outbound(Transport& t);
  [[nodiscard]] bool has_pending_outbound() const noexcept { return !out_final_.empty(); }
  [[nodiscard]] bool has_pending_inbound() const noexcept {
    return !in_final_.empty() || !in_lines_.empty() || !out_lines_.empty();
  }

  [[nodiscard]] std::size_t inbound_line_count() const noexcept { return in_count_ + in_lines_.size(); }
  [[nodiscard]] std::size_t outbound_line_count() const noexcept { return out_count_ + out_lines_.size(); }

 private:
  enum class Socks { Done, V4Request, V5Greeting, V5ProxySelect, V5Request };
  struct Queued {
    Origin origin;
    std::string text;
  };

  void set_state(NetState s);
  void reset();
  void finalize_inbound(std::string_view line);
  void finalize_outbound(std::string_view line);

  Pipeline& inbound_;
  Pipeline& outbound_;
  Hooks hooks_;
  NetProxyConfig cfg_;

  NetState state_ = NetState::Disconnected;
  Socks socks_ = Socks::Done;

  LineBuffer in_server_;   // raw bytes from the server
  LineBuffer in_other_;    // raw bytes injected as inbound
  bool deferred_warned_ = false;  // one warning per burst
  std::deque<Queued> in_lines_;
  std::size_t in_count_ = 0;
  ByteQueue in_final_;     // processed bytes waiting for the client's recv()

  LineBuffer out_client_;  // raw bytes from the client
  LineBuffer out_other_;   // raw bytes injected as outbound
  std::deque<Queued> out_lines_;
  std::size_t out_count_ = 0;
  ByteQueue out_final_;    // processed bytes waiting for the real socket
};

}  // namespace furn
