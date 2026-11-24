#include "doctest.h"
#include "furn/protocol.hpp"

using namespace furn::protocol;

TEST_CASE("base95 round trips") {
  for (unsigned v : {0u, 1u, 94u, 95u, 9024u, 9025u, 857374u})
    for (unsigned d : {3u}) CHECK(decode_b95(encode_b95(v, d)) == v);
  CHECK(encode_b95(0, 1) == " ");
  CHECK(encode_b95(1, 2) == " !");
  CHECK(decode_b95_1('!') == 1u);
}

TEST_CASE("base220 round trips (little-endian)") {
  for (unsigned v : {0u, 1u, 219u, 220u, 48400u, 10648000u}) CHECK(decode_b220(encode_b220(v, 4)) == v);
  CHECK(encode_b220(1, 2) == std::string("\x24\x23", 2));  // 1 + 35, 0 + 35 (LSB first)
}

TEST_CASE("shortnames") {
  CHECK(make_shortname("Bad Dragon|") == "baddragon");
  CHECK(make_shortname("Ren\xE9" "e") == "renee");   // Latin-1 e-acute
  CHECK(make_shortname("A&amp;B") == "aampb");  // Furcadia quirk: literal "&amp;" is text
  CHECK(make_shortname("  ") == "");
  CHECK(make_shortname("x_y-z9") == "xyz9");
}

TEST_CASE("entity decoding") {
  const auto s = decode_entities("&lt;a&gt; &#65;&#x42; &bogus;");
  CHECK(s == U"<a> AB &bogus;");
}

TEST_CASE("line kinds") {
  CHECK(line_kind("(hello") == '(');
  CHECK(line_kind("") == '\0');
}
