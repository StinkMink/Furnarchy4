#include "toaster_logic.hpp"
#include "doctest.h"

using namespace toaster;
using furn::protocol::encode_b220;

TEST_CASE("toast_colors sets species 118 and keeps colours and gender") {
  const std::string t = "t0123456789ab" "c";  // 't' + 10 colours + gender 'a' + species 'b' + digo 'c'
  const auto r = toast_colors(t);
  REQUIRE(r.size() == 14);
  CHECK(r.substr(0, 12) == t.substr(0, 12));
  CHECK(static_cast<unsigned char>(r[12]) == 35 + 117);
  CHECK(static_cast<unsigned char>(r[13]) == 35);
  const std::string w = "w0123456789abcdefg";
  const auto q = toast_colors(w);
  REQUIRE(q.size() == 16);
  CHECK(q.substr(0, 14) == w.substr(0, 14));
  CHECK(static_cast<unsigned char>(q[14]) == 35 + 118);
  CHECK(static_cast<unsigned char>(q[15]) == 35);
  CHECK(toast_colors("zzz") == "zzz");
}

TEST_CASE("toaster rewrites colours, never frames") {
  const std::string create = "<" + encode_b220(77, 4) + encode_b220(10, 2) + encode_b220(12, 2) + encode_b220(23, 2) +
                             std::string(1, static_cast<char>(35 + 8)) + "Bad|Wolf" + "t0123456789ab" "c" + "!";
  auto none = [](unsigned) { return false; };
  auto yes_name = [](const std::string&) { return true; };
  auto r = rewrite(create, none, yes_name);
  REQUIRE(r);
  CHECK(r->substr(0, 12 + 8 + 12) == create.substr(0, 12 + 8 + 12));  // frame, name and the first colours untouched
  CHECK(static_cast<unsigned char>((*r)[12 + 8 + 12]) == 35 + 117);
  CHECK(r->back() == '!');
  CHECK_FALSE(rewrite(create, none, [](const std::string&) { return false; }));
  CHECK_FALSE(rewrite(*r, none, yes_name));  // idempotent

  auto isuid = [](unsigned u) { return u == 77; };
  const std::string move = "/" + encode_b220(77, 4) + encode_b220(11, 2) + encode_b220(12, 2) + encode_b220(25, 2);
  CHECK_FALSE(rewrite(move, isuid, yes_name));
  const std::string upd = "B" + encode_b220(77, 4) + encode_b220(25, 2) + "t0123456789ab" "c";
  auto u = rewrite(upd, isuid, [](const std::string&) { return false; });
  REQUIRE(u);
  CHECK(u->substr(0, 7) == upd.substr(0, 7));
  CHECK_FALSE(rewrite(upd, [](unsigned) { return false; }, yes_name));
}

TEST_CASE("toaster list persists by shortname") {
  List l;
  CHECK(l.add("Bad Wolf"));
  CHECK_FALSE(l.add("bad|wolf"));
  CHECK(l.has("BADWOLF"));
  List m;
  m.parse(l.serialize());
  CHECK(m.size() == 1);
  CHECK(m.remove("badwolf"));
  CHECK(m.size() == 0);
}

TEST_CASE("create line colours extract") {
  const std::string l = "<" + encode_b220(1, 4) + encode_b220(1, 2) + encode_b220(1, 2) + encode_b220(1, 2) +
                        std::string(1, static_cast<char>(35 + 3)) + "Bob" + "t0123456789abc" + "!";
  CHECK(create_line_colors(l) == "t0123456789abc");
}
