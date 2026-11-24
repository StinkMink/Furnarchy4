#include "ar_logic.hpp"
#include "doctest.h"

using namespace autoresp;

TEST_CASE("autoresp glob") {
  CHECK(glob_match("hel*", "Hello there"));
  CHECK(glob_match("h?llo", "HELLO"));
  CHECK_FALSE(glob_match("hello", "hello there"));
  CHECK(glob_match("*", ""));
  Rule r; r.pattern = "brb";
  CHECK(rule_matches(r, "ok BRB soon"));
  CHECK_FALSE(rule_matches(r, "back"));
}

TEST_CASE("autoresp rules parse and round-trip") {
  Settings s;
  parse_rules(s, "# c\nwhisper | hi* | Hello %name!\n-say! | *food* | Pizza\nbogus line\nnope | x | y\n");
  REQUIRE(s.rules.size() == 2);
  CHECK(s.rules[0].scope == Scope::Whisper);
  CHECK_FALSE(s.rules[1].enabled);
  CHECK(s.rules[1].say_back);
  Settings t;
  parse_rules(t, serialize_rules(s));
  REQUIRE(t.rules.size() == 2);
  CHECK(t.rules[1].reply == "Pizza");
}

TEST_CASE("autoresp replies once per cooldown, never to self, with global cap") {
  Settings s;
  parse_rules(s, "whisper | hi* | Hello %name (%short): %message");
  s.cooldown_sec = 60;
  s.global_per_minute = 2;
  Core c(s);
  auto r = c.on_message(Scope::Whisper, "Bad Wolf", "badwolf", "hi there", "Me", 1000);
  REQUIRE(r);
  CHECK(r->text == "Hello Bad Wolf (badwolf): hi there");
  CHECK_FALSE(c.on_message(Scope::Whisper, "Bad Wolf", "badwolf", "hi again", "Me", 2000));
  CHECK(c.on_message(Scope::Whisper, "Bad Wolf", "badwolf", "hi again", "Me", 62000));
  CHECK_FALSE(c.on_message(Scope::Say, "Other", "other", "hi", "Me", 63000));          // wrong scope
  CHECK_FALSE(c.on_message(Scope::Whisper, "Me", "me", "hi", "me", 63000));             // self
  CHECK(c.on_message(Scope::Whisper, "Other", "other", "hi", "Me", 63500));
  CHECK_FALSE(c.on_message(Scope::Whisper, "Third", "third", "hi", "Me", 64000));       // 2/minute cap
  s.enabled = false;
  CHECK_FALSE(c.on_message(Scope::Whisper, "Fourth", "fourth", "hi", "Me", 200000));
}
