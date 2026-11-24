#include <vector>
#include "furn/net_proxy.hpp"

#include <algorithm>
#include <utility>

#include "furn/text.hpp"

namespace furn {

NetProxy::NetProxy(Pipeline& inbound, Pipeline& outbound, Hooks hooks, NetProxyConfig cfg)
    : inbound_(inbound), outbound_(outbound), hooks_(std::move(hooks)), cfg_(cfg) {}

void NetProxy::set_state(NetState s) {
  if (state_ == s) return;
  state_ = s;
  if (hooks_.state_changed) hooks_.state_changed(s);
}

void NetProxy::reset() {
  in_server_.clear();
  in_other_.clear();
  in_lines_.clear();
  in_count_ = 0;
  in_final_.clear();
  out_client_.clear();
  out_other_.clear();
  out_lines_.clear();
  out_count_ = 0;
  out_final_.clear();
  socks_ = Socks::Done;
}

void NetProxy::begin_connect() {
  reset();
  set_state(NetState::Connecting);
}

void NetProxy::connect_finished(bool ok) {
  if (!ok) {
    closed();
    return;
  }
  // We may have connected to a SOCKS proxy; stay "negotiating" until real traffic starts.
  set_state(NetState::Negotiating);
}

void NetProxy::closed() {
  set_state(NetState::Disconnected);
  reset();
}

void NetProxy::session_confirmed() {
  if (state_ == NetState::Negotiating) set_state(NetState::Connected);
}

// ---------------------------------------------------------------------------------------
// Client-facing socket calls
// ---------------------------------------------------------------------------------------

ClientRecv NetProxy::client_recv(Transport& t, char* buf, std::size_t max) {
  if (state_ == NetState::Negotiating) {
    if (socks_ != Socks::Done) {
      // SOCKS handshake bytes pass through untouched (assumes each reply arrives in one piece).
      switch (socks_) {
        case Socks::V4Request: socks_ = Socks::Done; break;
        case Socks::V5Greeting: socks_ = Socks::V5ProxySelect; break;
        case Socks::V5Request: socks_ = Socks::Done; break;
        default: break;
      }
      const int r = t.read(buf, static_cast<int>(max));
      return {std::max(r, 0), r <= 0};
    }
    // A recv before any send means there is no proxy: we're in the real session now.
    set_state(NetState::Connected);
  }
  if (state_ != NetState::Connected) {
    const int r = t.read(buf, static_cast<int>(max));
    return {std::max(r, 0), r <= 0};
  }

  // Drain everything the server has sent.
  char chunk[512];
  for (;;) {
    const int r = t.read(chunk, sizeof(chunk));
    if (r <= 0) break;
    in_server_.push(std::string_view(chunk, static_cast<std::size_t>(r)));
    // Keep reading until the transport reports "nothing more": TLS transports rely on their last
    // real read having said WANT_READ so the client's SSL_get_error() sees a sane state.
  }
  while (auto line = in_server_.pop_line()) in_lines_.push_back({Origin::Wire, std::move(*line)});
  if (in_server_.take_overflow_flag() && hooks_.warn) hooks_.warn("A very long server line was split.");

  pump();  // Process what we just collected.

  if (in_final_.empty()) return {0, true};
  const std::string out = in_final_.pop(max);
  std::copy(out.begin(), out.end(), buf);
  return {static_cast<int>(out.size()), false};
}

int NetProxy::client_send(Transport& t, const char* buf, std::size_t size) {
  if (size != 0 && state_ == NetState::Negotiating) {
    switch (socks_) {
      case Socks::Done:  // Also the start value of the SOCKS state machine.
        if (buf[0] == 0x04) {
          socks_ = Socks::V4Request;
          return t.write(buf, static_cast<int>(size));
        }
        if (buf[0] == 0x05) {
          socks_ = Socks::V5Greeting;
          return t.write(buf, static_cast<int>(size));
        }
        break;
      case Socks::V5ProxySelect:
        socks_ = Socks::V5Request;
        return t.write(buf, static_cast<int>(size));
      default: break;
    }
    // Not a proxy handshake: this is the real session.
    set_state(NetState::Connected);
  }
  if (state_ != NetState::Connected) return t.write(buf, static_cast<int>(size));

  out_client_.push(std::string_view(buf, size));
  while (auto line = out_client_.pop_line()) out_lines_.push_back({Origin::Wire, std::move(*line)});
  pump();
  flush_outbound(t);
  return static_cast<int>(size);  // Always claim everything was sent.
}

// ---------------------------------------------------------------------------------------
// Injection
// ---------------------------------------------------------------------------------------

std::size_t NetProxy::inject_inbound_line(std::string_view line, Origin origin) {
  if (state_ >= NetState::Connected)
    in_lines_.push_back({origin, std::string(text::clip_line(line))});
  return inbound_line_count() - (state_ >= NetState::Connected ? 1 : 0);
}

std::size_t NetProxy::inject_outbound_line(std::string_view line, Origin origin) {
  if (state_ >= NetState::Connected)
    out_lines_.push_back({origin, std::string(text::clip_line(line))});
  return outbound_line_count() - (state_ >= NetState::Connected ? 1 : 0);
}

void NetProxy::inject_inbound_bytes(std::string_view bytes) {
  if (state_ < NetState::Connected) return;
  in_other_.push(bytes);
  while (auto line = in_other_.pop_line()) in_lines_.push_back({Origin::Generated, std::move(*line)});
}

void NetProxy::inject_outbound_bytes(std::string_view bytes) {
  if (state_ < NetState::Connected) return;
  out_other_.push(bytes);
  while (auto line = out_other_.pop_line()) out_lines_.push_back({Origin::Generated, std::move(*line)});
}

// ---------------------------------------------------------------------------------------
// Pumping
// ---------------------------------------------------------------------------------------

void NetProxy::pump() {
  // Lines queued while we run (e.g. by modules) are processed in the same call. A module that keeps injecting a line for every line it sees
  // could keep this loop going forever, so one call handles a limited number of lines; the rest stays queued (nothing is dropped) and is
  // handled when the client next asks (wake_client below).
  constexpr std::size_t kMaxLinesPerPump = 20000;
  std::size_t handled = 0;
  while (!in_lines_.empty() || !out_lines_.empty()) {
    if (handled >= kMaxLinesPerPump) {
      if (!deferred_warned_ && hooks_.warn) hooks_.warn("Warning: a module is queueing lines faster than they can be handled; the rest is handled a little later.");
      deferred_warned_ = true;
      if (hooks_.wake_client) hooks_.wake_client();
      return;
    }
    if (!in_lines_.empty()) {
      Queued q = std::move(in_lines_.front());
      in_lines_.pop_front();
      if (auto out = inbound_.process(std::move(q.text), q.origin, in_count_)) finalize_inbound(*out);
      ++in_count_;
      ++handled;
    }
    if (!out_lines_.empty()) {
      Queued q = std::move(out_lines_.front());
      out_lines_.pop_front();
      if (auto out = outbound_.process(std::move(q.text), q.origin, out_count_)) finalize_outbound(*out);
      ++out_count_;
      ++handled;
    }
  }
  deferred_warned_ = false;
}

void NetProxy::finalize_inbound(std::string_view line) {
  if (state_ < NetState::Connected) return;
  // Empty lines are significant to the MOTD, so they are kept.
  in_final_.push(text::clip_line(line));
  in_final_.push("\n");
  if (hooks_.wake_client) hooks_.wake_client();
}

void NetProxy::finalize_outbound(std::string_view line) {
  if (state_ < NetState::Connected) return;
  std::string_view clipped = text::clip_line(line);
  if (clipped.empty()) return;  // Empty outbound lines are discarded.
  if (clipped.size() > cfg_.max_outbound_line) {
    if (hooks_.warn) hooks_.warn("Warning: An outbound line was truncated because it was too long!");
    clipped = clipped.substr(0, cfg_.max_outbound_line);
  }
  out_final_.push(clipped);
  out_final_.push("\n");
}

bool NetProxy::flush_outbound(Transport& t) {
  while (!out_final_.empty()) {
    const std::string_view chunk = out_final_.peek(cfg_.send_chunk);
    const int w = t.write(chunk.data(), static_cast<int>(chunk.size()));
    if (w < 0) return false;
    if (w == 0) return true;  // Would block: try again on the next pump/tick.
    out_final_.consume(static_cast<std::size_t>(w));
  }
  return true;
}

}  // namespace furn
