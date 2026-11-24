#include "doctest.h"
#include "furn/pipeline.hpp"
#include "furn/wire.hpp"

using namespace furn;

TEST_CASE("pipeline runs stages in order") {
  Pipeline p;
  std::string trace;
  p.add(Stage::World, [&](Line&) { trace += "W"; });
  p.add(Stage::Filters, [&](Line&) { trace += "F"; });
  p.add(Stage::ScriptsLate, [&](Line&) { trace += "L"; });
  p.add(Stage::Scripts, [&](Line&) { trace += "S"; });
  p.add(Stage::Modules, [&](Line&) { trace += "M"; });
  const auto out = p.process("x", Origin::Wire, 1);
  CHECK(out == "x");
  CHECK(trace == "FSMMMLW");  // modules stage runs Draft/Revising/Final
}

TEST_CASE("modules see draft, revising, final") {
  Pipeline p;
  std::vector<Revision> revs;
  p.add(Stage::Modules, [&](Line& l) { revs.push_back(l.revision); });
  (void)p.process("x", Origin::Wire, 1);
  REQUIRE(revs.size() == 3);
  CHECK(revs[0] == Revision::Draft);
  CHECK(revs[1] == Revision::Revising);
  CHECK(revs[2] == Revision::Final);
}

TEST_CASE("handlers can rewrite text") {
  Pipeline p;
  p.add(Stage::Filters, [](Line& l) { l.text += "!"; });
  p.add(Stage::World, [](Line& l) { l.text += "?"; });
  CHECK(p.process("hi", Origin::Wire, 1) == "hi!?");
}

TEST_CASE("cancel hides from the client") {
  Pipeline p;
  bool world = false;
  p.add(Stage::Scripts, [](Line& l) { l.cancel(); });
  p.add(Stage::World, [&](Line&) { world = true; });
  CHECK_FALSE(p.process("hi", Origin::Wire, 1).has_value());
  CHECK_FALSE(world);
}

TEST_CASE("hide flags skip only the named stage") {
  Pipeline p;
  bool modules = false, world = false;
  p.add(Stage::Filters, [](Line& l) { l.hide(Hide::Modules); });
  p.add(Stage::Modules, [&](Line&) { modules = true; });
  p.add(Stage::World, [&](Line&) { world = true; });
  CHECK(p.process("hi", Origin::Wire, 1) == "hi");
  CHECK_FALSE(modules);
  CHECK(world);
}

TEST_CASE("Hide::Client hides from the client but later stages still run") {
  Pipeline p;
  bool world = false;
  p.add(Stage::Filters, [](Line& l) { l.hide(Hide::Client); });
  p.add(Stage::World, [&](Line&) { world = true; });
  CHECK_FALSE(p.process("hi", Origin::Wire, 1).has_value());
  CHECK(world);
}

TEST_CASE("current() is set during processing only") {
  Pipeline p;
  Line* seen = nullptr;
  p.add(Stage::Filters, [&](Line&) { seen = p.current(); });
  CHECK(p.current() == nullptr);
  (void)p.process("x", Origin::Generated, 7);
  CHECK(seen != nullptr);
  CHECK(p.current() == nullptr);
}

TEST_CASE("handler removal") {
  Pipeline p;
  int n = 0;
  const auto id = p.add(Stage::Filters, [&](Line&) { ++n; });
  (void)p.process("x", Origin::Wire, 1);
  CHECK(p.remove(id));
  (void)p.process("x", Origin::Wire, 2);
  CHECK(n == 1);
  CHECK_FALSE(p.remove(id));
}

TEST_CASE("login password is masked for handlers and restored on the way out") {
  using namespace furn;
  std::string secret;
  const auto masked = wire::mask_login_password("connect Honey|Dipper hunter2 extra words", secret);
  REQUIRE(masked.has_value());
  CHECK(*masked == "connect Honey|Dipper ******** extra words");
  CHECK(secret == "hunter2");
  CHECK(wire::unmask_login_password(*masked, secret) == "connect Honey|Dipper hunter2 extra words");
  CHECK_FALSE(wire::mask_login_password("connect nopassword", secret).has_value());
  CHECK_FALSE(wire::mask_login_password("say hello", secret).has_value());
  CHECK(wire::unmask_login_password("connect Bob changed", "hunter2") == "connect Bob changed");  // only the mask is replaced

  Pipeline p;
  std::string seen, key;
  p.add(Stage::Filters, [&](Line& l) {
    if (const auto m = wire::mask_login_password(l.text, key)) l.text = *m;
  });
  p.add(Stage::Modules, [&](Line& l) { seen = l.text; });
  p.add(Stage::World, [&](Line& l) { l.hide(Hide::World); });  // even a handler that hides the line from later stages cannot keep the mask in
  p.set_finisher([&](std::string& t) { t = wire::unmask_login_password(t, key); });
  const auto out = p.process("connect Bob s3cr3t", Origin::Wire, 1);
  CHECK(seen == "connect Bob ********");
  REQUIRE(out.has_value());
  CHECK(*out == "connect Bob s3cr3t");
}
