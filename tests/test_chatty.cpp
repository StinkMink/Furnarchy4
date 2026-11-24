#include "doctest.h"

#include "../modules/chatty/chatty_logic.hpp"
#include "../modules/chatty/md_logic.hpp"

TEST_CASE("chatty: text the Format boxes insert") {
  CHECK(chatty::wrap('b', "hi") == "**hi**");
  CHECK(chatty::wrap('i', "hi") == "*hi*");
  CHECK(chatty::wrap('u', "hi") == "_hi_");
  CHECK(chatty::wrap('b', "") == "**text**");
  CHECK(chatty::link("words", "example.com") == "[words](http://example.com)");
  CHECK(chatty::link("", "https://a.b/c") == "[link](https://a.b/c)");
  // what gets inserted is what Markdown Chat turns into markup on its way out
  CHECK(mdchat::process(chatty::wrap('b', "hi"), false) == "<b>hi</b>");
  CHECK(mdchat::process(chatty::link("w", "a.b"), false) == "<a href=\"http://a.b\">w</a>");
}

TEST_CASE("chatty: player colours persist and apply") {
  std::vector<chatty::PlayerColor> v;
  chatty::set_player(v, "Bad Wolf", "red");
  chatty::set_player(v, "bad|wolf", "blue");  // same player: replaced
  chatty::set_player(v, "Xistri", "#112233");
  REQUIRE(v.size() == 2);
  CHECK(v[0].color == "blue");
  const auto back = chatty::parse_players(chatty::serialize_players(v));
  REQUIRE(back.size() == 2);
  CHECK(back[1].name == "Xistri");
  CHECK(back[1].color == "#112233");
  const std::string line = "(<name shortname='badwolf'>Bad Wolf</name>: hello there";
  const auto out = chatty::colorize_player(line, back);
  CHECK(out.find("<font color=\"#4488ff\">hello there</font>") != std::string::npos);
  CHECK(chatty::colorize_player("(<name shortname='x'>Nobody</name>: hi", back).empty());
  CHECK(chatty::colorize_player("(<font color='emote'><name shortname='xistri'>Xistri</name> waves</font>", back).find("#112233") != std::string::npos);
  CHECK(chatty::remove_player(v, "BAD WOLF"));
  CHECK_FALSE(chatty::remove_player(v, "nobody"));
  CHECK(v.size() == 1);
  CHECK(chatty::colour_names().size() > 10);
}
