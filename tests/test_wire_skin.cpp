#include "doctest.h"
#include "furn/desc_tags.hpp"
#include "furn/icon_bar.hpp"
#include "furn/wire.hpp"

using namespace furn;

TEST_CASE("inbound whisper (yiffurc pattern)") {
  const auto w = wire::parse_inbound_whisper(
      "(<font color='whisper'>[ <name shortname='badwolf' src='whisper-from'>Bad|Wolf</name> whispers, \"hi, \"there\"\" to you. ]</font>");
  REQUIRE(w.has_value());
  CHECK(w->from_short == "badwolf");
  CHECK(w->from_name == "Bad|Wolf");
  CHECK(w->message == "hi, \"there\"");
  CHECK_FALSE(wire::parse_inbound_whisper("(<b>x</b>: hello").has_value());
  CHECK_FALSE(wire::parse_inbound_whisper("(<font color='whisper'>[ <name shortname='a' src='whisper-from'>A</name> whispers, \"x\" to you. ]").has_value());
}

TEST_CASE("whisper echo") {
  const auto e = wire::parse_whisper_echo(
      "(<font color='whisper'>[ You whisper \"yo\" to <name shortname='bob' forced src='whisper-to'>Bob</name>. ]</font>");
  REQUIRE(e.has_value());
  CHECK(e->to_short == "bob");
  CHECK(e->to_name == "Bob");
  CHECK(e->message == "yo");
}

TEST_CASE("desc and login lines") {
  CHECK(wire::parse_desc_line("desc hello there")->text == "hello there");
  CHECK(wire::parse_desc_line("chdesc x")->change);
  CHECK_FALSE(wire::parse_desc_line("descr").has_value());
  CHECK(wire::encode_desc("a b") == "desc a b");
  CHECK(wire::parse_login_name("connect Bad|Wolf secretpw PWabc").value() == "Bad|Wolf");
  CHECK_FALSE(wire::parse_login_name("wh a b").has_value());
  CHECK(wire::display_name("Bad|Wolf") == "Bad Wolf");
  CHECK(wire::encode_whisper("%badwolf", "hi") == "wh %badwolf hi");
}

TEST_CASE("desc tags: base unknown until the client sends desc") {
  DescTags t;
  const auto id = t.add();
  CHECK_FALSE(t.set(id, "[AFF]").has_value());  // nothing to send yet
  const auto rewritten = t.on_outbound("desc I am a wolf");
  REQUIRE(rewritten.has_value());
  CHECK(*rewritten == "desc I am a wolf [AFF]");
  CHECK(t.base() == "I am a wolf");
}

TEST_CASE("desc tags: updates and removal resend the description") {
  DescTags t;
  (void)t.on_outbound("desc Fluffy");
  const auto a = t.add();
  const auto b = t.add();
  CHECK(t.set(a, "[A]") == "desc Fluffy [A]");
  CHECK(t.set(b, "[B]") == "desc Fluffy [A] [B]");
  CHECK_FALSE(t.set(b, "[B]").has_value());  // unchanged
  CHECK(t.set(a, "") == "desc Fluffy [B]");
  CHECK(t.remove(b) == "desc Fluffy");
  CHECK_FALSE(t.remove(b).has_value());
  CHECK(t.set(a, "x\ny") == "desc Fluffy x y");
}

TEST_CASE("desc tags: learning the base drops a trailing server-added picture (digo decoration)") {
  // Matches a real capture: the server's own "look at yourself" rendering ends with a purchased item's
  // auto-added <img .../> tag the player never typed. Folding that into base_ and resending it made the
  // server rewrite it to a non-rendering "<nar>" marker and append a duplicate - this must never happen.
  DescTags t;
  const auto id = t.add();
  CHECK_FALSE(t.set(id, "[AFF]").has_value());
  const auto rewritten =
      t.learn_base("A wolf in a cloak. <img src='http://apollo.furcadia.com/cache/610000113.png' alt='Foxen' />");
  REQUIRE(rewritten.has_value());
  CHECK(*rewritten == "desc A wolf in a cloak. [AFF]");
  CHECK(t.base() == "A wolf in a cloak.");
}

TEST_CASE("desc tags: chdesc keeps its verb") {
  DescTags t;
  const auto id = t.add();
  (void)t.set(id, "[T]");
  CHECK(t.on_outbound("chdesc New") == "chdesc New [T]");
}

TEST_CASE("icon bar layout") {
  IconBarStyle s;
  IconBarLayout l(s, 3);
  REQUIRE(l.icons().size() == 3);
  CHECK(l.icons()[0] == Rect{4, 4, 32, 32});
  CHECK(l.icons()[1].x == 4 + 32 + 4);
  CHECK(l.width() == 4 * 2 + 3 * 32 + 2 * 4);
  CHECK(l.hit_test(5, 5) == 0u);
  CHECK(l.hit_test(4 + 36 + 1, 10) == 1u);
  CHECK_FALSE(l.hit_test(4 + 32 + 1, 10).has_value());  // in the gap
  CHECK_FALSE(l.hit_test(-1, -1).has_value());
  const Rect p = l.place(800, 600);
  CHECK(p.x == 800 - l.width() - s.margin_x);
  CHECK(p.y == s.margin_y);
}

TEST_CASE("icon bar wraps and anchors") {
  IconBarStyle s;
  s.columns = 2;
  s.anchor = Anchor::BottomLeft;
  IconBarLayout l(s, 5);
  CHECK(l.icons()[2].y == 4 + 36);  // third icon on the second row
  CHECK(l.icons()[2].x == 4);
  CHECK(l.width() == 4 * 2 + 2 * 32 + 4);
  const Rect p = l.place(500, 400);
  CHECK(p.x == s.margin_x);
  CHECK(p.y == 400 - l.height() - s.margin_y);
  CHECK(IconBarLayout(s, 0).width() == 0);
}

TEST_CASE("icon bar style from ini") {
  const auto s = IconBarStyle::from_ini_text("anchor=BottomLeft\nicon=48\ncolumns=3\nopacity=9999\nmargin_x=-5\n");
  CHECK(s.anchor == Anchor::BottomLeft);
  CHECK(s.icon == 48);
  CHECK(s.columns == 3);
  CHECK(s.opacity == 255);
  CHECK(s.margin_x == 0);
  CHECK(IconBarStyle::from_ini_text("").anchor == Anchor::TopRight);
}

TEST_CASE("generated icons") {
  CHECK(default_icon_letters("AFK") == "A");
  CHECK(default_icon_letters("Idle Hands") == "IH");
  CHECK(default_icon_letters("  ") == "?");
  CHECK(default_icon_color("Hello") == default_icon_color("hello"));
  CHECK(default_icon_color("Hello") != default_icon_color("World"));
  CHECK(default_icon_color("x") <= 0xFFFFFFu);
}

#include <fstream>
#include <iterator>

#include "furn/tga.hpp"

TEST_CASE("tga decoder: synthetic raw and RLE, bottom-up") {
  // 2x1, 32bpp, bottom-up: pixels B,G,R,A
  std::vector<std::uint8_t> raw = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 32, 8,
                                   1, 2, 3, 4, 5, 6, 7, 8};
  auto img = furn::decode_tga(raw);
  REQUIRE(img);
  CHECK(img->w == 2);
  CHECK(img->rgba[0] == 3);  // R of first pixel
  CHECK(img->rgba[3] == 4);
  std::vector<std::uint8_t> rle = {0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 32, 8,
                                   0x81, 9, 8, 7, 6};
  auto r = furn::decode_tga(rle);
  REQUIRE(r);
  CHECK(r->rgba[4] == 7);
  CHECK_FALSE(furn::decode_tga(std::vector<std::uint8_t>{1, 2, 3}));
}

TEST_CASE("tga decoder: real fat skin images") {
  const std::string dir = std::string(FURN_TEST_DATA_DIR) + "/../skins/fat/";
  struct E { const char* f; int w, h; } expect[] = {{"icon.tga", 96, 72}, {"bar_m.tga", 59, 100}, {"glow.tga", 44, 44}};
  for (const auto& e : expect) {
    std::ifstream in(dir + e.f, std::ios::binary);
    REQUIRE(in.good());
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    auto img = furn::decode_tga(bytes);
    REQUIRE(img);
    CHECK(img->w == e.w);
    CHECK(img->h == e.h);
  }
}
