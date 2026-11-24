#include "director_logic.hpp"
#include "doctest.h"

using namespace director;

TEST_CASE("director state listing") {
  const auto l = parse_state("A|hello|0\nA|keepalive|1\nR|2|keepalive\nX|junk\n");
  REQUIRE(l.available.size() == 2);
  CHECK(l.available[1].autorun);
  REQUIRE(l.running.size() == 1);
  CHECK(l.running[0].id == 2);
  CHECK(l.running[0].name == "keepalive");
}

TEST_CASE("dfrm forms parse like the Director spec") {
  const auto f = parse_form(
      "[Main]\nDesc=Does a thing\\nSecond line\n0=lbl\n1=go\n2=nm\n3=pick\n"
      "[Clbl]\nType=LABEL\nCaption=Nomad\nLocation=10,20,20,40\nSpecial=CENTER\n"
      "[Cgo]\nType=BUTTON\nCaption=Toggle\nLocation=28,20,100,20\nCommand=roam\n"
      "[Cnm]\nType=EDIT\nLocation=60,20,100,20\nCommand=online %2%\nHint=a name\n"
      "[Cpick]\nType=DROPLIST\nCaption=Say Hello,Say World\nCommand=echo Hello,echo World\nLocation=90,20,100,20\n");
  REQUIRE(f.controls.size() == 4);
  CHECK(f.desc == "Does a thing\nSecond line");
  CHECK(f.controls[0].type == Control::Type::Label);
  CHECK(f.controls[0].center);
  CHECK(f.controls[1].command == "roam");
  CHECK(f.controls[1].top == 28);
  CHECK(f.controls[2].hint == "a name");
  CHECK(f.controls[3].captions().size() == 2);
  CHECK(f.controls[3].commands()[1] == "echo World");
  CHECK(f.width() > 40);
}

TEST_CASE("dfrm command substitution") {
  CHECK(substitute("online %2%", {"a", "b", "Syphor Knight"}) == "online Syphor Knight");
  CHECK(substitute("100% sure", {}) == "100% sure");
  CHECK(substitute("x %9% y", {"a"}) == "x  y");
}
