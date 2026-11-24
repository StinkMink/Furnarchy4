#include <string>

#include "doctest.h"
#include "furn/net_proxy.hpp"

using namespace furn;

namespace {
struct FakeTransport : Transport {
  std::string to_read;     // bytes the "server" sends
  std::string written;     // bytes the proxy wrote to the "server"
  int write_limit = -1;    // max bytes accepted per write (-1 = unlimited, 0 = blocked)
  bool fail_read = false;
  int read(char* buf, int max) override {
    if (fail_read) return -1;
    const int n = static_cast<int>(std::min<std::size_t>(to_read.size(), static_cast<std::size_t>(max)));
    to_read.copy(buf, static_cast<std::size_t>(n));
    to_read.erase(0, static_cast<std::size_t>(n));
    return n;
  }
  int write(const char* buf, int size) override {
    int n = size;
    if (write_limit >= 0) n = std::min(size, write_limit);
    written.append(buf, static_cast<std::size_t>(n));
    return n;
  }
};

struct Rig {
  Pipeline in, out;
  std::vector<NetState> states;
  int wakes = 0;
  std::string warnings;
  NetProxy proxy;
  Rig()
      : proxy(in, out,
              {[this](NetState s) { states.push_back(s); }, [this] { ++wakes; },
               [this](std::string_view w) { warnings += w; }}) {
    proxy.begin_connect();
    proxy.connect_finished(true);
    proxy.session_confirmed();
  }
  std::string recv_all(FakeTransport& t) {
    char buf[4096];
    const auto r = proxy.client_recv(t, buf, sizeof buf);
    return std::string(buf, static_cast<std::size_t>(r.bytes));
  }
};
}  // namespace

TEST_CASE("inbound lines pass through unchanged by default") {
  Rig r;
  FakeTransport t;
  t.to_read = "line one\nline two\n";
  CHECK(r.recv_all(t) == "line one\nline two\n");
}

TEST_CASE("inbound partial lines are held until complete") {
  Rig r;
  FakeTransport t;
  t.to_read = "par";
  char buf[64];
  const auto first = r.proxy.client_recv(t, buf, sizeof buf);
  CHECK(first.bytes == 0);
  CHECK(first.would_block);
  t.to_read = "tial\n";
  CHECK(r.recv_all(t) == "partial\n");
}

TEST_CASE("inbound handler can rewrite and hide") {
  Rig r;
  r.in.add(Stage::Filters, [](Line& l) {
    if (l.text == "secret") l.cancel();
    else if (l.text == "hello") l.text = "HELLO";
  });
  FakeTransport t;
  t.to_read = "hello\nsecret\nbye\n";
  CHECK(r.recv_all(t) == "HELLO\nbye\n");
}

TEST_CASE("client recv honours small buffers") {
  Rig r;
  FakeTransport t;
  t.to_read = "abcdef\n";
  char buf[3];
  std::string got;
  for (int i = 0; i < 10; ++i) {
    const auto res = r.proxy.client_recv(t, buf, sizeof buf);
    if (res.bytes <= 0) break;
    got.append(buf, static_cast<std::size_t>(res.bytes));
  }
  CHECK(got == "abcdef\n");
}

TEST_CASE("injected inbound lines reach the client") {
  Rig r;
  FakeTransport t;
  r.proxy.inject_inbound_line("(hi from a module");
  r.proxy.pump();
  CHECK(r.recv_all(t) == "(hi from a module\n");
}

TEST_CASE("outbound lines are claimed, processed and flushed") {
  Rig r;
  FakeTransport t;
  r.out.add(Stage::Filters, [](Line& l) {
    if (l.text == "block") l.cancel();
    else l.text += "!";
  });
  const std::string msg = "speak\nblock\nkeep\n";
  CHECK(r.proxy.client_send(t, msg.data(), msg.size()) == static_cast<int>(msg.size()));
  // client_send() pumps and flushes immediately when the socket accepts data.
  CHECK(r.proxy.flush_outbound(t));
  CHECK(t.written == "speak!\nkeep!\n");
  CHECK_FALSE(r.proxy.has_pending_outbound());
}

TEST_CASE("outbound flush never blocks and resumes") {
  Rig r;
  FakeTransport t;
  t.write_limit = 0;
  r.proxy.inject_outbound_line("abc");
  r.proxy.pump();
  CHECK(r.proxy.flush_outbound(t));
  CHECK(t.written.empty());
  CHECK(r.proxy.has_pending_outbound());
  t.write_limit = 2;
  for (int i = 0; i < 5; ++i) CHECK(r.proxy.flush_outbound(t));
  CHECK(t.written == "abc\n");
}

TEST_CASE("outbound chunking respects send_chunk") {
  Pipeline in, out;
  NetProxyConfig cfg;
  cfg.send_chunk = 4;
  NetProxy p(in, out, {}, cfg);
  p.begin_connect();
  p.connect_finished(true);
  p.session_confirmed();
  struct Counting : Transport {
    std::vector<int> sizes;
    std::string data;
    int read(char*, int) override { return 0; }
    int write(const char* b, int n) override { sizes.push_back(n); data.append(b, static_cast<std::size_t>(n)); return n; }
  } t;
  p.inject_outbound_line("0123456789");
  p.pump();
  while (p.has_pending_outbound()) CHECK(p.flush_outbound(t));
  CHECK(t.data == "0123456789\n");
  for (int n : t.sizes) CHECK(n <= 4);
}

TEST_CASE("sequence numbers increase per direction") {
  Rig r;
  std::vector<std::size_t> nums;
  r.in.add(Stage::Filters, [&](Line& l) { nums.push_back(l.number); });
  FakeTransport t;
  t.to_read = "a\nb\nc\n";
  (void)r.recv_all(t);
  REQUIRE(nums.size() == 3);
  CHECK(nums[0] < nums[1]);
  CHECK(nums[1] < nums[2]);
}

TEST_CASE("state machine notifications") {
  Rig r;
  CHECK(r.proxy.state() == NetState::Connected);
  r.proxy.closed();
  CHECK(r.proxy.state() == NetState::Disconnected);
  CHECK_FALSE(r.states.empty());
  CHECK(r.states.back() == NetState::Disconnected);
}

TEST_CASE("read error yields no data") {
  Rig r;
  FakeTransport t;
  t.fail_read = true;
  char buf[8];
  const auto res = r.proxy.client_recv(t, buf, sizeof buf);
  CHECK(res.bytes <= 0);
}

TEST_CASE("a flood of injected lines is handled in slices without dropping any") {
  Rig r;
  FakeTransport t;
  const std::size_t total = 45000;
  for (std::size_t i = 0; i < total; ++i) r.proxy.inject_inbound_line("x", Origin::Generated);
  r.proxy.pump();
  CHECK(r.proxy.has_pending_inbound());  // one pump handles a limited number
  CHECK_FALSE(r.warnings.empty());
  CHECK(r.wakes > 0);
  std::size_t got = 0;
  std::string chunk;
  for (int guard = 0; guard < 100 && (r.proxy.has_pending_inbound() || got < total * 2); ++guard) {
    char buf[1 << 16];
    const auto res = r.proxy.client_recv(t, buf, sizeof buf);
    got += static_cast<std::size_t>(res.bytes);
    if (res.bytes == 0 && !r.proxy.has_pending_inbound()) break;
  }
  CHECK(got == total * 2);  // "x\n" per line
}
