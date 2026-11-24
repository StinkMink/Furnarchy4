#include "doctest.h"
#include "furn/protocol.hpp"
#include "furn/world.hpp"
#include "chatlog_logic.hpp"
#include "translate_logic.hpp"
#include "md_logic.hpp"
#include "notify_logic.hpp"

TEST_CASE("markdown: styles, colours and links") {
  CHECK(mdchat::process("**b** *i* _u_") == "<b>b</b> <i>i</i> <u>u</u>");
  CHECK(mdchat::process("{red:hi} {#ff8800:x} {bogus:no}") ==
        "<font color=\"#ff0000\">hi</font> <font color=\"#ff8800\">x</font> {bogus:no}");
  CHECK(mdchat::process("{red:hi}", false) == "{red:hi}");
  CHECK(mdchat::process("see [a_b*c](http://x.com/a_b_c*d*)") == "see <a href=\"http://x.com/a_b_c*d*\">a_b*c</a>");
  CHECK(mdchat::process("plain text") == "plain text");
}

TEST_CASE("markdown: line kinds") {
  CHECK(mdchat::process_line("\"**hey**") == "\"<b>hey</b>");
  CHECK(mdchat::process_line(":*waves*") == ":<i>waves</i>");
  CHECK(mdchat::process_line("wh bad|wolf *hi*") == "wh bad|wolf <i>hi</i>");
  CHECK(mdchat::process_line("desc **big**") == "desc <b>big</b>");
  CHECK(mdchat::process_line("m 7").empty());
}

TEST_CASE("notifier: pattern kinds") {
  CHECK(notifier::matches("Hello there!", "hello"));
  CHECK_FALSE(notifier::matches("othello", "hello"));
  CHECK(notifier::matches("good  morning all", "good morning"));
  CHECK(notifier::matches("anything goes here", "*goes*"));
  CHECK_FALSE(notifier::matches("anything goes here", "goes*"));
  CHECK(notifier::matches("a1b", "a?b"));
  CHECK(notifier::matches("My cat sat", "/c.t/"));
  CHECK_FALSE(notifier::matches("dog", "/c.t/"));
}

TEST_CASE("notifier: inbound lines") {
  const auto s = notifier::parse_inbound("(<name shortname='badwolf'>Bad Wolf</name>: hi <b>you</b>");
  REQUIRE(s);
  CHECK(s->sender == "Bad Wolf");
  CHECK(s->message == "hi you");
  const auto e = notifier::parse_inbound("(<font color='emote'><name shortname='x'>Xi</name> waves</font>");
  REQUIRE(e);
  CHECK(e->message == " waves");
  const auto r = notifier::parse_inbound(
      "(<font color='roll'><img src='fsh://system.fsh:101' alt='@roll' /><channel name='@roll' /> <name shortname='x'>Xi</name> rolls 1d20 & gets 5.</font>");
  REQUIRE(r);
  CHECK(r->message.rfind("rolls 1d20", 0) == 0);
  CHECK_FALSE(notifier::parse_inbound("(<font color='myspeech'>You say, \"hi\"</font>"));
}

TEST_CASE("world: avatars and camera") {
  using furn::protocol::encode_b220;
  furn::World w;
  const std::string name = "Bad|Wolf";
  const std::string create = "<" + encode_b220(77, 4) + encode_b220(10, 2) + encode_b220(20, 2) + encode_b220(5, 2) +
                             std::string(1, static_cast<char>(35 + name.size())) + name + "tAAAAAAAAAA" + encode_b220(0, 1);
  w.feed(create);
  REQUIRE(w.find_uid(77));
  CHECK(w.find_uid(77)->name == "Bad Wolf");
  CHECK(w.find_name("bad w", true));
  CHECK_FALSE(w.find_name("bad w", false));
  CHECK(w.find_name("BAD|WOLF", false));
  w.feed("/" + encode_b220(77, 4) + encode_b220(30, 2) + encode_b220(40, 2) + encode_b220(6, 2));
  CHECK(w.find_uid(77)->x == 30);
  CHECK(w.find_uid(77)->y == 40);
  CHECK(w.create_line(77).substr(0, 1) == "<");
  CHECK(w.create_line(77).substr(11) == create.substr(11));
  w.feed(furn::World::camera_line(123, 456));
  REQUIRE(w.camera());
  CHECK(w.camera()->first == 123);
  CHECK(w.camera()->second == 456);
  w.feed(")" + encode_b220(77, 4));
  CHECK_FALSE(w.find_uid(77));
}

TEST_CASE("markdown: colours the server renamed are restored") {
  CHECK(mdchat::restore_colors("(<name shortname='x'>Xi</name>: <narf color=\"#ff0000\">hi</font>") ==
        "(<name shortname='x'>Xi</name>: <font color=\"#ff0000\">hi</font>");
  CHECK(mdchat::restore_colors("(<name shortname='x'>Xi</name>: <narf href=x>").empty());
  CHECK(mdchat::restore_colors("no change").empty());
}

TEST_CASE("notifier: colours the whole message") {
  const std::string line = "(<name shortname='x'>Xi</name>: say hello to <b>hello</b> world";
  const auto chat = notifier::parse_inbound(line);
  REQUIRE(chat);
  const std::vector<notifier::Entry> e = {{"hello", "red", ""}, {"nope", "blue", ""}};
  const std::string out = notifier::colorize(line, *chat, e);
  CHECK(out == "(<name shortname='x'>Xi</name>: <font color=\"#ff0000\">say hello to <b>hello</b> world</font>");
  CHECK(notifier::colorize(line, *chat, {{"hello", "", ""}}).empty());
  CHECK(notifier::colorize(line, *chat, {{"hello", "notacolor", ""}}).empty());
  CHECK(notifier::resolve_color("#AbCdEf") == "#abcdef");
  CHECK(notifier::resolve_color("Green") == "#00aa00");
  const auto w = notifier::parse_inbound("(<font color='whisper'>[ <name shortname='b' src='whisper-from'>Bo</name> whispers, \"meet *me* now\" to you. ]</font>");
  REQUIRE(w);
  const std::string wl = "(<font color='whisper'>[ <name shortname='b' src='whisper-from'>Bo</name> whispers, \"meet now\" to you. ]</font>";
  const auto w2 = notifier::parse_inbound(wl);
  REQUIRE(w2);
  CHECK(notifier::colorize(wl, *w2, {{"meet", "green", ""}}).find("whispers, \"<font color=\"#00aa00\">meet now</font>\" to you.") != std::string::npos);
}

#include "../modules/outfits/outfit_logic.hpp"
TEST_CASE("outfits: store round trip and wear steps") {
  std::vector<outfits::Outfit> l = {{"Party", "a fancy dress", std::string("t\x23\x24\xFE", 4)}, {"plain", "", ""}};
  const auto back = outfits::parse(outfits::serialize(l));
  REQUIRE(back.size() == 2);
  CHECK(back[0].name == "Party");
  CHECK(back[0].text == "a fancy dress");
  CHECK(back[0].colors == l[0].colors);
  CHECK(back[1].colors.empty());
  CHECK(outfits::find(const_cast<std::vector<outfits::Outfit>&>(back), "PARTY"));
  const auto steps = outfits::wear_steps(back[0]);
  REQUIRE(steps.size() == 2);
  CHECK(steps[0] == "desc a fancy dress");
  CHECK(steps[1].rfind("chcol t", 0) == 0);
  CHECK(outfits::wear_steps(back[1]).empty());
  CHECK(outfits::one_line("  a \r\n b\t c ") == "a b c");
  CHECK(outfits::valid_trigger("party"));
  CHECK_FALSE(outfits::valid_trigger("two words"));
}

#include "../modules/dreamloc/dream_logic.hpp"
TEST_CASE("dreamloc: label, clear, reset and camera lines") {
  // x=40 -> chars (40+32*95+32)=3112 -> 32+32 ... build with the inverse of b95x2
  const auto enc = [](int v) { v += 0xC00; std::string s(2, ' '); s[0] = static_cast<char>(v / 95); s[1] = static_cast<char>(v % 95); return s; };
  const std::string line = "]s" + enc(40) + enc(25) + "1 Cool|Place A nice caption";
  const auto d = dreamloc::parse_dream(line);
  REQUIRE(d);
  CHECK(d->x == 40);
  CHECK(d->y == 25);
  CHECK(d->name == "Cool|Place");
  CHECK(d->caption == "A nice caption");
  CHECK(dreamloc::make_url(*d) == "furc://Cool|Place:A nice caption");
  CHECK(dreamloc::location_text(*d) == "(80,25)");
  CHECK(dreamloc::spaced(d->name) == "Cool Place");
  CHECK(dreamloc::parse_dream("]s" + enc(1) + enc(2) + "1 Solo")->caption.empty());
  CHECK(dreamloc::parse_dream("]s" + enc(1) + enc(2) + "1Solo")->name == "Solo");
  CHECK(dreamloc::parse_dream("]s" + enc(1) + enc(2) + "1Solo A caption")->caption == "A caption");
  CHECK(dreamloc::parse_dream("]s" + enc(1) + enc(2) + "Old|Style")->name == "Old|Style");
  CHECK(dreamloc::parse_clear("]t" + enc(40) + enc(25)) == d->coords);
  CHECK(dreamloc::is_reset(";map.map"));
  CHECK(dreamloc::is_reset("]q Some|Dream 12345"));
  CHECK_FALSE(dreamloc::is_reset("]s abc"));
  CHECK(furn::World::is_map_change("]ccmarbled.pcx"));
  CHECK_FALSE(furn::World::is_map_change("]q td1404037676 1404037676"));
  CHECK_FALSE(furn::World::is_map_change("]c"));
  CHECK_FALSE(furn::World::is_map_change("]!+AO"));
  const auto cam = dreamloc::parse_camera("@" + enc(7) + enc(9) + enc(1) + enc(1));
  REQUIRE(cam);
  CHECK(cam->x == 7);
  CHECK(cam->y == 9);
}

TEST_CASE("dreamloc: compass geometry") {
  const auto same = dreamloc::compute({10, 10}, {10, 10});
  CHECK_FALSE(same.valid);
  const auto east = dreamloc::compute({20, 10}, {10, 10});
  REQUIRE(east.valid);
  CHECK(east.ux > 0.99);
  CHECK(std::abs(east.uy) < 0.2);
  CHECK(east.distance == std::lround(std::sqrt(620.0 * 620 + 8.0 * 8) / 32 + 0.5));
  const auto south = dreamloc::compute({10, 50}, {10, 10});
  CHECK(south.uy > 0.99);
  const auto fav = dreamloc::parse_favorites(dreamloc::serialize({{"Hub", "furc://hub"}, {"B", "furc://b:c"}}));
  REQUIRE(fav.size() == 2);
  CHECK(fav[1].url == "furc://b:c");
}

#include "furn/desc_tags.hpp"
TEST_CASE("desc tags: base learned from the server loses stale tags and gets re-published") {
  furn::DescTags t;
  const auto id = t.add();
  t.set_strip(id, "[#SM] Now Playing \"<i>", "</i>\"");
  CHECK_FALSE(t.set(id, "[#SM] Now Playing \"<i>New Song</i>\"").has_value());  // no base yet: nothing to send
  CHECK(t.has_tags());
  const auto line = t.learn_base("Just a mouse [#SM] Now Playing \"<i>Old Song</i>\" [18]");
  REQUIRE(line);
  CHECK(*line == "desc Just a mouse [18] [#SM] Now Playing \"<i>New Song</i>\"");
  CHECK_FALSE(t.learn_base("something else").has_value());  // only learned once
  CHECK(t.base() == "Just a mouse [18]");
}

TEST_CASE("world forgets avatars when the map changes") {
  furn::World w;
  w.feed(std::string("<") + std::string("\x23\x23\x23\x24", 4) + "#%#%##" + "\x23" + "Bob");  // not a valid create; just must not crash
  w.reset();
  CHECK(w.avatars().empty());
  CHECK_FALSE(w.camera().has_value());
}

TEST_CASE("chatlog: classify and format chat lines") {
  using namespace chatlog;
  auto say = classify("(<name shortname='badwolf'>Bad Wolf</name>: hello &amp; <b>hi</b>", "Me");
  REQUIRE(say);
  CHECK(format(*say, "") == "Bad Wolf: hello & hi");
  auto emote = classify("(<font color='emote'><name shortname='x'>Fox</name> waves.</font>", "Me");
  REQUIRE(emote);
  CHECK(format(*emote, "") == "* Fox waves.");
  auto wh = classify("(<font color='whisper'>[ <name shortname='badwolf' src='whisper-from'>Bad|Wolf</name> whispers, \"psst\" to you. ]</font>", "Me");
  REQUIRE(wh);
  CHECK(wh->kind == Kind::Whisper);
  CHECK(format(*wh, "12:00:00") == "[12:00:00] (whisper) Bad Wolf: psst");
  auto mine = classify("(You say, \"hi there\"", "Me");
  REQUIRE(mine);
  CHECK(format(*mine, "") == "Me: hi there");
  auto sys = classify("(<font color='success'>Welcome!</font>", "Me");
  REQUIRE(sys);
  CHECK(format(*sys, "") == "-- Welcome!");
  CHECK_FALSE(classify("]q x 1", "Me"));
}

TEST_CASE("chatlog: file names and dream detection") {
  using namespace chatlog;
  CHECK(sanitize("Bad|Dream: \"2\"?") == "Bad Dream_ _2__");
  CHECK(sanitize("   ") == "unknown dream");
  CHECK(log_path("L", Mode::Day, "x", "2026-01-02").generic_string() == "L/2026-01-02.log");
  CHECK(log_path("L", Mode::Dream, "My|Dream", "2026-01-02").generic_string() == "L/My Dream.log");
  CHECK(log_path("L", Mode::DreamDay, "My|Dream", "2026-01-02").generic_string() == "L/My Dream/2026-01-02.log");
  const auto d = parse_dream("]q The|Den 4455");
  REQUIRE(d);
  CHECK(d->first == "The Den");
  CHECK(d->second == "4455");
  CHECK(parse_dream("]q The|Den abc")->second == "abc");  // the id is whatever comes last
  CHECK_FALSE(parse_dream("]q x"));
  CHECK(parse_mode("BOTH") == Mode::DreamDay);
  CHECK(is_temp_dream("td2824599586"));
  CHECK_FALSE(is_temp_dream("pmfurn"));
  CHECK_FALSE(is_temp_dream("td"));
  CHECK(q_key("]q pmfurn 2859204865 modern") == "pmfurn");
  CHECK(q_key("hello").empty());
  CHECK(parse_dream_owner("(You enter the dream of Xistri.)") == std::optional<std::string>("Xistri"));
  CHECK(parse_dream_owner("(<font color='success'>One player in the dream of Bad|Wolf .</font>") == std::optional<std::string>("Bad Wolf"));
  CHECK_FALSE(parse_dream_owner("(Share this dream with your friends.)"));
  CHECK(parse_dream_owner("You enter the dream of Xistri.") == std::optional<std::string>("Xistri"));
  CHECK(parse_dream_owner("<font color='success'>(You enter the dream of Xistri.)</font>") == std::optional<std::string>("Xistri"));
  CHECK_FALSE(parse_dream_owner("(<name shortname='a'>Al</name>: you enter the dream of mine"));
  CHECK_FALSE(parse_dream_owner("Al: You enter the dream of Bob."));
  CHECK(parse_dream_owner("(23:15:25) (You enter the dream of Xistri.)") == std::optional<std::string>("Xistri"));
}

TEST_CASE("translate: requests and replies") {
  using namespace translate;
  const auto d = build_request(Service::DeepL, "KEY:fx", true, "Hi \"you\"\n", "en");
  CHECK(d.host == "api-free.deepl.com");
  CHECK(d.headers.find("Authorization: DeepL-Auth-Key KEY:fx") != std::string::npos);
  CHECK(d.body == "{\"text\":[\"Hi \\\"you\\\"\\n\"],\"target_lang\":\"EN-US\"}");
  CHECK(build_request(Service::DeepL, "K", false, "x", "pt").host == "api.deepl.com");
  const auto g = build_request(Service::Google, "GK", true, "x", "de");
  CHECK(g.path == "/language/translate/v2");
  CHECK(g.headers.find("X-Goog-Api-Key: GK") != std::string::npos);
  CHECK(g.path.find("GK") == std::string::npos);
  CHECK(g.body == "{\"q\":\"x\",\"target\":\"de\",\"format\":\"text\"}");

  const auto r = parse_response(Service::DeepL, 200, R"({"translations":[{"detected_source_language":"DE","text":"Hello \u00e9 \ud83d\ude00 \"q\""}]})");
  REQUIRE(r.ok);
  CHECK(r.detected == "de");
  CHECK(r.text == "Hello \xC3\xA9 \xF0\x9F\x98\x80 \"q\"");
  const auto gr = parse_response(Service::Google, 200, R"({"data":{"translations":[{"translatedText":"Hallo","detectedSourceLanguage":"en"}]}})");
  REQUIRE(gr.ok);
  CHECK(gr.text == "Hallo");
  CHECK(gr.detected == "en");
  CHECK_FALSE(parse_response(Service::DeepL, 403, "{}").ok);
  CHECK(parse_response(Service::DeepL, 456, "").error.find("quota") != std::string::npos);
  CHECK(parse_response(Service::DeepL, 0, "").error.find("reach") != std::string::npos);
}

TEST_CASE("translate: languages and text conversion") {
  using namespace translate;
  CHECK(normalize_lang("EN-us") == "en");
  CHECK(normalize_lang("German") == "de");
  CHECK(normalize_lang("xx").empty());
  CHECK(deepl_target("ja") == "JA");
  CHECK(to_chat_markup("a<b> \xC3\xA9 \xE2\x82\xAC") == "a&lt;b&gt; &#233; &#8364;");
  CHECK(to_latin1("caf\xC3\xA9 \xE2\x82\xAC\n") == "caf\xE9 ? ");
  CHECK(worth_translating("hi"));
  CHECK_FALSE(worth_translating("12 :)"));
}

TEST_CASE("chatlog: a player dream keeps the owner's name when its folder is announced afterwards") {
  using namespace chatlog;
  DreamTracker t;
  CHECK(t.on_owner("Hotel California", 1000));
  CHECK(t.current() == "Hotel California's dream");
  CHECK_FALSE(t.on_owner("Hotel California", 1100));  // the line is sent twice
  CHECK_FALSE(t.on_q("td123", 5000));                 // folder after the owner: same visit, name kept
  CHECK(t.current() == "Hotel California's dream");
  CHECK(t.on_q("td999", 60000) == false);             // a folder with no owner yet
  CHECK(t.current().empty());
  CHECK(t.on_q("td123", 90000));                      // back again: the folder remembers its owner
  CHECK(t.current() == "Hotel California's dream");
  CHECK(t.on_q("pmfurn", 100000));
  CHECK(t.current() == "pmfurn");
}

#include "../modules/dreambot/dreambot_logic.hpp"
TEST_CASE("dreambot: staff whispers, names and greetings") {
  using namespace dreambot;
  const auto c = parse_staff_command("Ban Bad|Wolf spamming");
  REQUIRE(c);
  CHECK(c->verb == "ban");
  const auto nr = split_name_reason(c->arg);
  CHECK(nr.name == "Bad Wolf");
  CHECK(nr.reason == "spamming");
  const auto nr2 = split_name_reason("Bad Wolf: rude to guests");
  CHECK(nr2.name == "Bad Wolf");
  CHECK(nr2.reason == "rude to guests");
  const auto q = split_name_reason("\"Elenaril Liarie\" test");
  CHECK(q.name == "Elenaril Liarie");
  CHECK(q.reason == "test");
  CHECK(split_name_reason("\"Elenaril Liarie\"").reason.empty());
  CHECK(split_name_reason("Elenaril|Liarie test").name == "Elenaril Liarie");
  CHECK(split_name_reason("\"Elenaril Liarie\": rude").reason == "rude");
  CHECK(parse_staff_command("ban \"Elenaril Liarie\" test")->arg == "\"Elenaril Liarie\" test");
  CHECK(parse_staff_command("unban Fox")->verb == "unban");
  CHECK(parse_staff_command("banlist")->verb == "banlist");
  CHECK_FALSE(parse_staff_command("banana split"));
  CHECK_FALSE(parse_staff_command("hello"));
  CHECK(wire_name("Bad  Wolf") == "Bad|Wolf");
  CHECK(expand_greeting("Hi {name}, welcome to {dream}, I am {me}", "Fox", "", "Bot") == "Hi Fox, welcome to the dream, I am Bot");
  const auto names = parse_current_players("(Current players: <name shortname='a'>Al</name>, <name shortname='b'>Bo Bo</name>.");
  REQUIRE(names);
  CHECK(names->size() == 2);
  CHECK((*names)[1] == "Bo Bo");
  CHECK_FALSE(parse_current_players("(something else"));
  CHECK(parse_join_request("Fox wants to join you.", "(<name shortname='fox'>Fox</name> wants to join you.").value_or("") == "Fox");
  CHECK_FALSE(parse_join_request("Fox has joined you.", "(<name shortname='fox'>Fox</name> has joined you."));
  CHECK_FALSE(parse_join_request("Fox joins you.", "(<name shortname='fox'>Fox</name> joins you."));
  CHECK_FALSE(parse_join_request("You summoned Fox to join you.", "(You summoned <name shortname='fox'>Fox</name> to join you."));
}

#include "furn/desc_tags.hpp"
TEST_CASE("long description replaces the login desc line only") {
  furn::DescTags t;
  const auto tag = t.add();
  t.set_long("the long text that is far beyond the client's own limit");
  CHECK(*t.on_outbound("desc short one") == "desc the long text that is far beyond the client's own limit");
  CHECK(t.base() == "the long text that is far beyond the client's own limit");
  // an explicit change in the client wins
  CHECK(*t.on_outbound("chdesc typed now") == "chdesc typed now");
  // tags stay appended
  (void)t.set(tag, "[tag]");
  CHECK(*t.apply_base("outfit text") == "desc outfit text [tag]");
  // applying the long text again, then clearing it puts the client's own back
  CHECK(*t.apply_long_now() == "desc the long text that is far beyond the client's own limit [tag]");
  t.set_long("");
  CHECK(*t.apply_long_now() == "desc typed now [tag]");
}
TEST_CASE("long description before the description is known does nothing yet") {
  furn::DescTags t;
  t.set_long("abc");
  CHECK_FALSE(t.apply_long_now().has_value());
  CHECK_FALSE(t.apply_base("x").has_value());
  CHECK(*t.on_outbound("desc short") == "desc abc");
}
TEST_CASE("outfits: long description file handling") {
  CHECK(outfits::normalize_long("\xEF\xBB\xBF  one  \r\n\r\n two\nthree  ") == "one two three");
  CHECK(outfits::normalize_long("\n\n") == "");
  // long dashes and curly quotes would turn into "@" in the game
  CHECK(outfits::normalize_long("more\xE2\x80\x94" "and \xE2\x80\x9C" "quoted\xE2\x80\x9D \xE2\x80\x98" "x\xE2\x80\x99 a\xE2\x80\x93" "b\xE2\x80\xA6") == "more--and \"quoted\" 'x' a-b...");
  CHECK(outfits::normalize_long("a\x97" "b\x93q\x94") == "a--b\"q\"");   // the same text saved as ANSI
  CHECK(outfits::normalize_long("caf\xC3\xA9" " \xE4\xB8\xAD") == "caf\xE9" " ?");
  {
    std::string big;
    for (int i = 0; i < 400; ++i) big += "word ";
    std::string why;
    const auto cut = outfits::limit_long(big, &why);
    CHECK(why == "words");
    std::size_t w = 0;
    for (std::size_t i = 0; i < cut.size(); ++i) if (cut[i] == ' ') ++w;
    CHECK(w == outfits::kMaxWords - 1);
    CHECK(outfits::limit_long("short text", &why) == "short text");
    CHECK(why.empty());
    std::string longwords;
    for (int i = 0; i < 100; ++i) longwords += "abcdefghijklmnopqrst ";
    CHECK(outfits::limit_long(longwords, &why).size() <= outfits::kMaxChars);
    CHECK(why == "characters");
  }
  CHECK(outfits::long_file_name("Mr. Fox") == "mr__fox.txt");
  CHECK(outfits::long_file_name("") == "unknown.txt");
}
