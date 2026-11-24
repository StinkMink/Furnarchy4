#include <filesystem>
#include <fstream>

#include "doctest.h"
#include "furn/character.hpp"

using namespace furn::character;

TEST_CASE("character: parse and save keep unknown keys") {
  const std::string text =
      "V3.0 character\nColors=t$%&'()*+,-./\nName=Bad|Wolf\nPassword=secret pw\nDesc=hello there\nLogins=7\n"
      "AFKTime=300\nSomethingNew=x=y\nLastLogin=1700000000\n";
  const auto c = parse(text);
  REQUIRE(c);
  CHECK(c->name == "Bad|Wolf");
  CHECK(c->display_name() == "Bad Wolf");
  CHECK(c->password == "secret pw");
  CHECK(c->desc == "hello there");
  CHECK(c->logins == 7);
  CHECK(c->last_login == 1700000000);
  CHECK(c->extra_get("afktime") == "300");
  CHECK(c->extra_get("SomethingNew") == "x=y");
  const auto again = parse(serialize(*c));
  REQUIRE(again);
  CHECK(again->extra_get("SomethingNew") == "x=y");
  CHECK(again->colors == c->colors);
  CHECK_FALSE(parse("not a character\nName=x\n"));
  CHECK(parse("V1.6 character\r\nName=A\r\n")->name == "A");
}

TEST_CASE("character: colour codes") {
  const auto c = make_colors({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 1, 2, 3});
  CHECK(c.size() == 14);
  CHECK(c[0] == 't');
  CHECK(c[1] == 35);
  CHECK(c[2] == 36);
  CHECK(color_digits(c).size() == 13);
  CHECK(color_digits(c)[12] == 3);
  CHECK(colors_valid(c));
  CHECK_FALSE(colors_valid("short"));
  // old-style codes: characters are value + ' '
  const std::string old = std::string(1, ' ' + 1) + std::string(12, ' ');
  const auto n = normalize_colors(old);
  CHECK(n[0] == 't');
  CHECK(n.size() == 14);
  CHECK(n[1] == 36);
  CHECK(normalize_colors(c) == c);
}

TEST_CASE("character: login lines") {
  const auto cl = parse_connect("connect Bad|Wolf oldpw PWabc123 extra");
  REQUIRE(cl);
  CHECK(cl->name == "Bad|Wolf");
  CHECK(cl->password == "oldpw");
  CHECK(cl->rest.size() == 2);
  Character ch = blank("x.ini");
  ch.name = "Good|Dog";
  ch.password = "newpw";
  ch.desc = "A good dog";
  CHECK(rewrite_connect(*cl, ch) == "connect Good|Dog newpw PWabc123 extra");
  CHECK(color_line(ch).rfind("color t", 0) == 0);
  CHECK(desc_line(ch) == "desc A good dog");
  CHECK(redacted(*cl).find("oldpw") == std::string::npos);
  CHECK(redacted(*cl).find("5 chars") != std::string::npos);
  CHECK(same_name("Bad Wolf", "bad|wolf"));
  CHECK_FALSE(same_name("Bad Wolf", "badwolf2"));
  CHECK_FALSE(parse_connect("speech hi"));
  CHECK(parse_connect("connect OnlyName")->password.empty());
}

TEST_CASE("character: scan and find_ini_argument") {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / "furn_char_test";
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    Character a = blank(dir / "b.ini");
    a.name = "Zed";
    Character b = blank(dir / "a.ini");
    b.name = "Amy";
    CHECK(save(a));
    CHECK(save(b));
    std::ofstream(dir / "other.ini") << "[Settings]\nx=1\n";
    std::ofstream(dir / "note.txt") << "hi";
  }
  const auto list = scan({dir, dir / "missing"});
  REQUIRE(list.size() == 2);
  CHECK(list[0].name == "Amy");
  CHECK(list[1].name == "Zed");
  CHECK(list[0].extra_get("AFKTime").empty());
  CHECK(list[0].extra.size() == 8);
  CHECK(find_ini_argument({"-x", (dir / "a.ini").string()}).has_value());
  CHECK_FALSE(find_ini_argument({(dir / "other.ini").string()}).has_value());
  CHECK_FALSE(find_ini_argument({"nothing.ini"}).has_value());
  fs::remove_all(dir);
}

TEST_CASE("login handshake rewrites only what differs") {
  using namespace furn::character;
  Character c = blank("x.ini");
  c.name = "Alice";
  c.password = "secret";
  c.desc = "hello";
  c.colors = make_colors(std::vector<int>(13, 5));
  LoginHandshake h;
  CHECK(h.on_client_line("connect Bob pw MAC123").kind == LoginAction::Kind::None);
  h.set_target(c);
  const auto a = h.on_client_line("connect Bob pw MAC123");
  CHECK(a.kind == LoginAction::Kind::Replace);
  CHECK(a.text == "connect Alice secret MAC123");
  CHECK(a.note.find("secret") == std::string::npos);
  CHECK(a.note.find("pw") == std::string::npos);
  CHECK(h.on_client_line("connect Bob pw MAC123").note.empty());
  CHECK(h.on_client_line("connect Alice secret MAC123").kind == LoginAction::Kind::None);
  CHECK(h.on_client_line("desc other").text == "desc hello");
  CHECK(h.on_client_line("desc hello").kind == LoginAction::Kind::None);
  CHECK(h.on_client_line(color_line(c)).kind == LoginAction::Kind::None);
  CHECK(h.on_client_line("color tZZZ").text == color_line(c));
  CHECK(h.on_client_line("say hi").kind == LoginAction::Kind::None);
}

TEST_CASE("login handshake observes when the client got the INI itself") {
  using namespace furn::character;
  Character c = blank("x.ini");
  c.name = "Alice"; c.password = "secret"; c.desc = "hello";
  c.colors = make_colors(std::vector<int>(13, 5));
  LoginHandshake h;
  h.set_target(c, false);
  CHECK(h.on_client_line("connect Alice secret A B C").kind == LoginAction::Kind::None);
  CHECK(h.on_client_line("connect Bob secret A B C").kind == LoginAction::Kind::None);
  CHECK(h.on_client_line("color tXXXXXXXXXXXXXXXX").kind == LoginAction::Kind::None);
  CHECK(h.on_client_line("desc other").kind == LoginAction::Kind::None);
}
