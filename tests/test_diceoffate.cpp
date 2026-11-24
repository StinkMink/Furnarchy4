#include "../modules/diceoffate/roll_logic.hpp"
#include "doctest.h"

using namespace diceoffate;

TEST_CASE("roll parse") {
  auto p = parse("roll 1d20=15 hello there");
  REQUIRE(p);
  CHECK(p->dice == "1d20");
  CHECK(p->outcome == "15");
  CHECK(p->message == "hello there");
  CHECK(parse("ROLL 2D6=Critical!")->outcome == "Critical!");
  CHECK(parse("roll 2d6=7")->message.empty());
  CHECK_FALSE(parse("roll 1d20"));
  CHECK_FALSE(parse("roll d20=5"));
  CHECK_FALSE(parse("rolling 1d20=5"));
  CHECK_FALSE(parse("hello"));
}

TEST_CASE("roll build hits the exact target length") {
  const auto p = *parse("roll 1d20=15 gg");
  const auto body = build(p, "Xistri", false);
  REQUIRE(body);
  CHECK(1 + body->size() == 3978 - 12);
  CHECK(body->rfind("roll 1d20 <a href=\"_", 0) == 0);
  CHECK(body->find("\"></a>gg & gets 15.") != std::string::npos);
  CHECK(body->substr(body->size() - 3) == "15.");
}

TEST_CASE("roll build refuses overlong input") {
  Parsed p{"1d20", "x", std::string(5000, 'a')};
  CHECK_FALSE(build(p, "Xistri"));
}

TEST_CASE("every roll is tagged [DoF] at the very end") {
  const auto p = *parse("roll 1d20=15 gg");
  const auto body = build(p, "Xistri");
  REQUIRE(body);
  CHECK(1 + body->size() == 3978 - 12);  // still exactly the target length
  CHECK(body->substr(body->size() - 6) == " [DoF]");
  CHECK(body->find("& gets 15. [DoF]") != std::string::npos);
  const auto bare = build(p, "Xistri", false);
  REQUIRE(bare);
  CHECK(bare->find("[DoF]") == std::string::npos);
}

TEST_CASE("ordinary launch.ini text never lifts the tag") {
  CHECK_FALSE(tag_waived(""));
  CHECK_FALSE(tag_waived("client=C:\\Furcadia\\Furcadia.exe\nminimize_to_tray=1\n"));
  CHECK_FALSE(tag_waived("DOF=0\nDOF=1\nDOF=12345\n# DOF=\n"));
}
