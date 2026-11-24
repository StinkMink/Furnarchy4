#include <algorithm>
#include "../modules/autoresponder/idle_logic.hpp"
#include "doctest.h"

using namespace idlehands;

namespace {
struct Fake : Sink {
  std::vector<std::string> spoken, sent, cmds, tags;
  void speak(const std::string& m) override { spoken.push_back(m); }
  void send_line(const std::string& l) override { sent.push_back(l); }
  void run_command(const std::string& c) override { cmds.push_back(c); }
  void set_desctag(const std::string& t) override { tags.push_back(t); }
};
}  // namespace

TEST_CASE("tag_substitute") {
  CHECK(tag_substitute("%d/%h/%m/%s", 90061) == "1/1/1/1");
  CHECK(tag_substitute("%H %M %S", 7200) == "2 120 7200");
  CHECK(tag_substitute("Hi %player (%idlemsg) 100%", 0, "Bob", "nap") == "Hi Bob (nap) 100%");
}

TEST_CASE("to_seconds and short_name") {
  CHECK(to_seconds({"30"}) == 30);
  CHECK(to_seconds({"1", "30"}) == 90);
  CHECK(to_seconds({"1", "0", "0"}) == 3600);
  CHECK(short_name("Bad|Wolf X") == "badwolfx");
}

TEST_CASE("settings round trip") {
  Settings a;
  a.auto_idle_sec = 42;
  a.blacklist = {"Foo", "Bar Baz"};
  a.blacklist_invert = true;
  a.away_msg = "gone away";
  Settings b;
  b.parse_options(a.serialize_options());
  b.parse_profile(a.serialize_profile());
  CHECK(b.auto_idle_sec == 42);
  CHECK(b.blacklist == a.blacklist);
  CHECK(b.blacklist_invert);
  CHECK(b.away_msg == "gone away");
}

TEST_CASE("afk, auto-reply, activity") {
  Settings s;
  Fake f;
  IdleCore c(s, f);
  c.set_enabled(true, 0);
  CHECK(c.command({"afk", "lunch"}, 1000));
  CHECK(c.away());
  CHECK(c.idle_message() == "lunch");
  REQUIRE_FALSE(f.tags.empty());
  CHECK(f.cmds.empty());  // no default enter command any more; the announcement is spoken instead

  c.on_whisper_in("badwolf", "Bad Wolf", 2000);
  REQUIRE(f.sent.size() == 1);
  CHECK(f.sent[0] == "wh %badwolf Sorry, Bad Wolf, I'm currently away!");
  c.on_whisper_in("badwolf", "Bad Wolf", 3000);
  CHECK(f.sent.size() == 1);
  c.tick(5000, 0);
  c.tick(5000 + kReplyTtlMs + 1, 0);  // TTL expires -> may reply again
  c.on_whisper_in("badwolf", "Bad Wolf", 5000 + kReplyTtlMs + 2);
  CHECK(f.sent.size() >= 2);

  c.on_input(9000);  // key presses and the like do not bring you back
  c.tick(9500, 9400);
  CHECK(c.away());
  c.on_message_sent(10000);
  CHECK_FALSE(c.away());
  CHECK(f.tags.back().empty());
  CHECK(f.spoken.size() >= 2);  // you are now away / no longer away, and the time-away report
  CHECK(f.spoken.back().rfind("You were away for", 0) == 0);
}

TEST_CASE("blacklist normal and inverted") {
  Settings s;
  s.blacklist = {"Pest"};
  Fake f;
  IdleCore c(s, f);
  c.set_enabled(true, 0);
  c.command({"afk"}, 0);
  c.on_whisper_in("pest", "Pest", 10);
  CHECK(f.sent.empty());
  c.on_whisper_in("friend", "Friend", 10);
  CHECK(f.sent.size() == 1);
  s.blacklist_invert = true;
  c.on_whisper_in("pest", "Pest", 20);
  CHECK(f.sent.size() == 2);
}

TEST_CASE("auto idle, keepalive and locks") {
  Settings s;
  s.auto_idle_sec = 10;
  Fake f;
  IdleCore c(s, f);
  c.set_enabled(true, 1);
  for (std::int64_t t = 1000; t <= 9000; t += 1000) c.tick(t, 0);
  CHECK_FALSE(c.away());
  c.tick(12000, 0);
  CHECK(c.away());
  CHECK(c.idle_message() == kDefaultIdleMsg);

  c.command({"afflock"}, 13000);
  c.on_message_sent(14000);
  CHECK(c.away());  // locked
  c.command({"affunlock"}, 15000);
  c.on_message_sent(16000);
  CHECK_FALSE(c.away());

  Fake g;
  IdleCore k(s, g);
  k.set_enabled(true, 1);
  k.tick(1000, 1000);
  k.tick(1000 + kKeepAliveMs + 10, 1000 + kKeepAliveMs);
  CHECK(std::count(g.sent.begin(), g.sent.end(), "iamhere") == 1);
}

TEST_CASE("disabled core does nothing") {
  Settings s;
  Fake f;
  IdleCore c(s, f);
  CHECK(c.command({"afk"}, 0));
  CHECK_FALSE(c.away());
  c.on_whisper_in("x", "X", 1);
  CHECK(f.sent.empty());
}

TEST_CASE("the time-away report measures the whole away period") {
  Settings s;
  Fake f;
  IdleCore c(s, f);
  c.set_enabled(true, 0);
  c.command({"afk"}, 100000);
  c.on_input(300000);  // activity while away does not restart the clock
  c.tick(400000, 350000);
  c.command({"afk", "lunch"}, 500000);  // changing the reason does not either
  f.spoken.clear();
  c.command({"afk"}, 100000 + 11 * 60 * 1000 + 5000);
  REQUIRE(f.spoken.size() == 2);
  CHECK(f.spoken[0] == "You are no longer away.");
  CHECK(f.spoken[1] == "You were away for 0 days, 0 hours, 11 minutes, and 5 seconds.");

  c.command({"afk"}, 2000000);
  f.spoken.clear();
  c.on_message_sent(2000000 + 90000);  // coming back by sending a message
  REQUIRE(f.spoken.size() == 2);
  CHECK(f.spoken[1] == "You were away for 0 days, 0 hours, 1 minutes, and 30 seconds.");
}

TEST_CASE("going away is announced to the player, and the timer is in seconds") {
  Settings s;
  s.auto_idle_sec = 30;  // seconds, not minutes
  Fake f;
  IdleCore c(s, f);
  c.set_enabled(true, 1000);
  c.tick(1000, 0);
  c.tick(1000 + 29000, 0);
  CHECK_FALSE(c.away());                       // 29 s: not yet
  CHECK(f.spoken.empty());
  c.tick(1000 + 31000, 0);
  CHECK(c.away());                             // 31 s: away
  REQUIRE(f.spoken.size() == 1);
  CHECK(f.spoken[0].rfind("You are now away", 0) == 0);
  c.command({"afk"}, 100000);                  // back
  CHECK(f.spoken[1] == "You are no longer away.");
  f.spoken.clear();
  c.command({"afk", "lunch"}, 200000);
  REQUIRE(f.spoken.size() == 1);
  CHECK(f.spoken[0].find("lunch") != std::string::npos);
  CHECK(f.cmds.empty());                       // no leftover "echo" commands
}

TEST_CASE("idle times can be typed with units") {
  CHECK(to_seconds({"90"}) == 90);
  CHECK(to_seconds({"1", "30"}) == 90);
  CHECK(to_seconds({"30s"}) == 30);
  CHECK(to_seconds({"5m"}) == 300);
  CHECK(to_seconds({"1h", "5m"}) == 3900);
  CHECK(to_seconds({"2m", "10"}) == 130);
  Settings s;
  s.parse_options("enter=echo 'Entering away mode.'\nexit=echo 'Exiting away mode.'\nenter=run it\n");
  REQUIRE(s.enter_commands.size() == 1);
  CHECK(s.enter_commands[0] == "run it");
  CHECK(s.exit_commands.empty());
}
