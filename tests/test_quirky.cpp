#include "quirk_logic.hpp"
#include "doctest.h"

using namespace quirky;

TEST_CASE("quirk parsing: names, words, swaps, bad lines") {
  const auto q = parse("My Pirate!.txt",
                       "# comment\nname: Pirate\nabout: arr\nword: hello = ahoy\nswap: /ing$/i = in'\ntext: /good night/i = sweet dreams\n"
                       "stutter: 30\ncase: weird\nnonsense\nmaybe-end: 25 = Arr!\nswap: ( = broken\n");
  CHECK(q.id == "mypirate");
  CHECK(q.name == "Pirate");
  CHECK(q.words.at("hello") == "ahoy");
  CHECK(q.swaps.size() == 1);
  CHECK(q.texts.size() == 1);
  CHECK(q.stutter == 30);
  CHECK(q.end.size() == 1);
  CHECK(q.bad == 3);  // bad case value, a line with no colon, an uncompilable pattern
}

TEST_CASE("words keep their capital and punctuation") {
  const auto q = parse("p", "word: hello = ahoy\nword: you = ye\n");
  Rng r;
  CHECK(apply(q, "Hello you!", r) == "Ahoy ye!");
}

TEST_CASE("swap is case sensitive unless /i, patterns see single words") {
  const auto q = parse("p", "swap: ly$ = ly~\nswap: /ing$/i = in'\n");
  Rng r;
  CHECK(apply(q, "really Singing", r) == "really~ Singin'");
}

TEST_CASE("text rules see the whole message, links and symbols are left alone") {
  const auto q = parse("p", "swap: a = 4\ntext: /good night/i = good night, sweet dreams\n");
  Rng r;
  CHECK(apply(q, "Good night http://a.com *a*", r) == "good night, sweet dreams http://a.com *a*");
  CHECK(apply(q, "a banana", r) == "4 b4n4n4");
}

TEST_CASE("case modes") {
  Rng r;
  CHECK(apply(parse("p", "case: upper\n"), "hi there", r) == "HI THERE");
  CHECK(apply(parse("p", "case: lower\n"), "HI There", r) == "hi there");
  CHECK(apply(parse("p", "case: mock\n"), "hello", r) == "hElLo");
}

TEST_CASE("reverse: text and words") {
  Rng r;
  CHECK(apply(parse("p", "reverse: text\n"), "Say hello", r) == "olleh yaS");
  CHECK(apply(parse("p", "reverse: words\n"), "Say hello!", r) == "yaS olleh!");
}

TEST_CASE("start and end text with chances") {
  Rng r;
  CHECK(apply(parse("p", "start: Yarr\nend: yo-ho-ho\n"), "hi", r) == "Yarr hi yo-ho-ho");
  CHECK(apply(parse("p", "maybe-end: 0 = never\n"), "hi", r) == "hi");
  CHECK(apply(parse("p", "maybe-start: 100 = always\n"), "hi", r) == "always hi");
}

TEST_CASE("stutter and stretch only touch long enough words") {
  Rng r;
  CHECK(apply(parse("p", "stutter: 100\n"), "hi hello", r) == "hi h-hello");
  CHECK(apply(parse("p", "stretch: 100\n"), "so sooner", r) == "so sooneer");
}

TEST_CASE("split_line recognises speech, shout, emote and whispers") {
  CHECK(split_line("\"hello").kind == '"');
  CHECK(split_line("\"hello").body == "hello");
  CHECK(split_line(":waves").kind == ':');
  const auto w = split_line("wh %badwolf hi there");
  CHECK(w.kind == 'w');
  CHECK(w.head == "wh %badwolf ");
  CHECK(w.body == "hi there");
  CHECK(split_line("m 7").kind == 0);
}

TEST_CASE("apply_marked changes only the braced part") {
  Rng r;
  const auto q = parse("p", "word: hello = ahoy\n");
  bool m = false;
  CHECK(apply_marked(q, "hello {hello} hello", r, m) == "hello ahoy hello");
  CHECK(m);
  CHECK(apply_marked(q, "hello {hello", r, m) == "hello ahoy");
  CHECK(apply_marked(q, "hello", r, m) == "hello");
  CHECK(!m);
}
