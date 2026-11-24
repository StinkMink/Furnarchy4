#include <regex>

#include "doctest.h"
#include "furn/script_util.hpp"

using namespace scripts;

TEST_CASE("netScan extracts typed fields") {
  auto r = net_scan("]f%K%3c%*c", "]ft0123456789" "xyz" "Bob");
  REQUIRE(r);
  REQUIRE(r->size() == 3);
  CHECK(std::get<std::string>((*r)[0]) == "t0123456789");
  CHECK(std::get<std::string>((*r)[1]) == "xyz");
  CHECK(std::get<std::string>((*r)[2]) == "Bob");
  CHECK_FALSE(net_scan("]f%K", "]g....."));
  auto n = net_scan("(%2n%N", "(!\"" "#");
  REQUIRE(n);
  CHECK(std::get<int>((*n)[0]) == 1 * 95 + 2);  // '!'=1, '"'=2 in base 95
  auto s = net_scan("%s|%%", std::string(1, static_cast<char>(35 + 3)) + "abc|%");
  REQUIRE(s);
  CHECK(std::get<std::string>((*s)[0]) == "abc");
}

TEST_CASE("parseChat recognises speech, emote, shout, whisper") {
  auto c = parse_chat("(<name shortname='badwolf'>Bad Wolf</name>: hi there");
  REQUIRE(c);
  CHECK(c->type == kSpeech); CHECK(c->from == "Bad Wolf"); CHECK(c->from_short == "badwolf"); CHECK(c->message == "hi there");
  auto e = parse_chat("(<font color='emote'><name shortname='badwolf'>Bad Wolf</name> waves.</font>");
  REQUIRE(e);
  CHECK(e->type == kEmote); CHECK(e->message == "waves.");
  auto sh = parse_chat("(<font color='shout'><name shortname='x'>X</name> shouts: HEY</font>");
  REQUIRE(sh);
  CHECK(sh->type == kShout); CHECK(sh->message == "HEY");
  CHECK_FALSE(parse_chat("not chat"));
}

TEST_CASE("case folding without icase") {
  std::regex re(fold_case("hello (wor[a-c]d)"), std::regex::ECMAScript);
  std::smatch m;
  const std::string s = "Say HELLO WorBd!";
  CHECK(std::regex_search(s, m, re));
  CHECK(m[1] == "WorBd");
  CHECK(std::regex_search(std::string("a1"), std::regex(fold_case("A\\d"))));
}

TEST_CASE("strTokArgs and entities") {
  const auto v = tok_args("one \"two words\" 'three four' five\\ six");
  REQUIRE(v.size() == 4);
  CHECK(v[1] == "two words");
  CHECK(v[3] == "five six");
  CHECK(ascii_to_latin("a &amp; b &lt;&#65;&gt;") == "a & b <A>");
}

TEST_CASE("colour code species get/set") {
  const std::string t = "t0123456789ab" "c";
  CHECK(scripts::colour_species(t) == static_cast<unsigned char>('b') - 35 + 1);
  const auto k = scripts::colour_set_species(t, 105);
  CHECK(k.size() == 14);
  CHECK(k.substr(0, 12) == t.substr(0, 12));
  CHECK(scripts::colour_species(k) == 105);
  const std::string w = "w0123456789abcde";
  const auto q = scripts::colour_set_species(w, 300);
  CHECK(q.size() == 16);
  CHECK(scripts::colour_species(q) == 300);
  CHECK(scripts::colour_set_species("xyz", 5) == "xyz");
  CHECK(scripts::colour_set_species(t, 0) == t);
}
