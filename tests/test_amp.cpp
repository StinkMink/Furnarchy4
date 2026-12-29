#include "../modules/amp/winamp_logic.hpp"
#include "../modules/amp/discord_logic.hpp"
#include "doctest.h"

using namespace amp;

TEST_CASE("winamp title cleanup") {
  CHECK(clean_title(L"3. Artist - Song.mp3 - Winamp") == L"Artist - Song");
  CHECK(clean_title(L"Plain Title - Winamp") == L"Plain Title");
  CHECK(clean_title(L"2000. Not a number prefix") == L"Not a number prefix");
  CHECK(clean_title(L"") == L"");
}

TEST_CASE("winamp format strings") {
  CHECK(replace_tags("[#SM] \"<i>%song</i>\"", L"A & B <3") == "[#SM] \"<i>A &amp; B &lt;3</i>\"");
  CHECK(replace_tags("%song", L"café テ") == "caf\xe9 ?");
  CHECK(broadcast_line(":plays %song", L"X") == ":plays X");
  CHECK(broadcast_line("now %song", L"X") == "\"now X");
  CHECK(broadcast_line(":plays %song", L"").empty());
  CHECK(replace_tags("%song (%link)", L"X", L"https://open.spotify.com/track/abc") ==
        "X (https://open.spotify.com/track/abc)");
  CHECK(replace_tags("%song (%link)", L"X") == "X ()");  // no link known: %link is simply empty
  CHECK(broadcast_line(":plays %song - %link", L"X", L"https://open.spotify.com/track/abc") ==
        ":plays X - https://open.spotify.com/track/abc");
  CHECK(split_format("[#SM] %song (%link)") == std::pair<std::string, std::string>{"[#SM] ", ")"});
  // %songlink: the title itself becomes the clickable link, instead of printing the raw URL next to it.
  CHECK(replace_tags("Now Playing \"<i>%songlink</i>\"", L"A & B", L"https://open.spotify.com/track/abc") ==
        "Now Playing \"<i><a href=\"https://open.spotify.com/track/abc\">A &amp; B</a></i>\"");
  CHECK(replace_tags("Now Playing \"<i>%songlink</i>\"", L"A & B") ==
        "Now Playing \"<i>A &amp; B</i>\"");  // no link known: falls back to plain text, same as %song
  CHECK(split_format("[#SM] %songlink!") == std::pair<std::string, std::string>{"[#SM] ", "!"});
}

TEST_CASE("media sessions: choose the song") {
  Session a, b, c;
  CHECK(parse_session(L"S\tSpotify.exe\t4\tArtist\tTitle", a));
  CHECK(a.status == 4);
  CHECK(a.title == L"Title");
  CHECK_FALSE(parse_session(L"E", c));
  b = {L"308046B0AF4A39CB", L"Band", L"Song", 4, L"", L""};
  c = {L"vlc.exe", L"Other", L"Track", 4, L"", L""};
  CHECK(pick_song({b}, Source::Spotify) == L"Band - Song");
  CHECK(pick_song({c}, Source::Spotify).empty());
  CHECK(pick_song({c}, Source::AnyMedia) == L"Other - Track");
  CHECK(pick_song({c, b, a}, Source::Spotify) == L"Artist - Title");  // the Spotify app wins
  a.status = 5;  // paused
  CHECK(pick_song({a}, Source::AnyMedia).empty());
  CHECK(pick_song({}, Source::Spotify).empty());
}

TEST_CASE("tag format: what a stale tag looks like") {
  const auto [pre, post] = split_format(kDefaultTag);
  CHECK(pre == "[#SM] Now Playing \"<i>");
  CHECK(post == "</i>\"");
  CHECK(split_format("[#SM] on air").first == "[#SM] on air");
}

#include "../modules/amp/widget_logic.hpp"
TEST_CASE("widget settings round trip and are clamped") {
  amp::Widget w;
  w.title_font = "Arial";
  w.title_size = 22;
  w.vertical = true;
  w.bg_image = "C:\\a b\\card.png";
  w.bg_color = 0x112233;
  const auto back = amp::parse(amp::serialize(w));
  CHECK(back.title_font == "Arial");
  CHECK(back.title_size == 22);
  CHECK(back.vertical);
  CHECK(back.bg_image == "C:\\a b\\card.png");
  CHECK(back.bg_color == 0x112233u);
  const auto wild = amp::parse("title_size=9999\nwidth=1\nheight=99999\npadding=-5\n");
  CHECK(wild.title_size == 64);
  CHECK(wild.width == 120);
  CHECK(wild.height == 400);
  CHECK(wild.padding == 0);
  const auto l = amp::layout(w);
  CHECK(l.title.y < l.artist.y);
  CHECK(l.title.w == w.width - 2 * w.padding);
}

TEST_CASE("widget text position, album art and window state") {
  amp::Widget w;
  w.width = 300; w.height = 100; w.padding = 10;
  const auto plain = amp::layout(w, false);
  CHECK_FALSE(plain.has_art);
  CHECK(plain.title.x == 10);
  w.text_x = 25; w.text_y = -4;
  const auto moved = amp::layout(w, false);
  CHECK(moved.title.x == 35);
  CHECK(moved.title.y == plain.title.y - 4);
  w.text_x = 0; w.text_y = 0;
  const auto art = amp::layout(w, true);  // art on the left, text pushed to its right
  CHECK(art.has_art);
  CHECK(art.art.w == 80);
  CHECK(art.title.x == art.art.x + art.art.w + 10);
  w.art_right = true;
  const auto right = amp::layout(w, true);
  CHECK(right.art.x + right.art.w == w.width - 10);
  CHECK(right.title.x == 10);
  CHECK(right.title.x + right.title.w <= right.art.x);
  w.art_right = false; w.show_art = false;
  CHECK_FALSE(amp::layout(w, true).has_art);
  w.show_art = true; w.vertical = true; w.height = 200;
  const auto v = amp::layout(w, true);
  CHECK(v.art.y == 10);
  CHECK(v.title.y > v.art.y + v.art.h);
  // settings, window state and the older "vertical = centred" files
  amp::Widget s;
  s.align = 2; s.text_x = -7; s.art_size = 64; s.pinned = true; s.shown = true; s.win_x = -300; s.win_y = 40;
  const auto back = amp::parse(amp::serialize(s));
  CHECK(back.align == 2);
  CHECK(back.text_x == -7);
  CHECK(back.art_size == 64);
  CHECK(back.pinned);
  CHECK(back.shown);
  CHECK(back.win_x == -300);
  CHECK(amp::parse("vertical=1\n").align == 1);
  CHECK(amp::parse("align=9\ntext_x=9999\nart_size=3\n").align == 2);
  CHECK(amp::parse("art_size=3\n").art_size == 16);
  amp::Session sess;
  CHECK(amp::parse_session(L"S\tSpotify.exe\t4\tArtist\tTitle\tC:\\art.img", sess));
  CHECK(sess.art == L"C:\\art.img");
  CHECK(amp::parse_session(L"S\tSpotify.exe\t4\tArtist\tTitle", sess));
  CHECK(sess.art.empty());
}

TEST_CASE("amp: dragged art, text and close button positions") {
  amp::Widget w;
  const auto base = amp::layout(w, true);
  w.art_x = 10; w.art_y = -4; w.text_x = 6; w.artist_x = 3; w.artist_y = 2;
  const auto l = amp::layout(w, true);
  CHECK(l.art.x == base.art.x + 10);
  CHECK(l.art.y == base.art.y - 4);
  CHECK(l.title.x == base.title.x + 6);
  CHECK(l.artist.x == base.artist.x + 9);
  CHECK(l.artist.y == base.artist.y + 2);
  CHECK(l.has_close);
  CHECK(l.close.x == w.width - w.close_size - 4);
  w.close_x = 20; w.close_y = 30; w.close_size = 24; w.art_size = 100;
  const auto m = amp::layout(w, true);
  CHECK(m.close.x == 20);
  CHECK(m.close.y == 30);
  CHECK(m.close.w == 24);
  CHECK(m.art.w == 100);  // an explicit size is honoured
  w.close_show = false;
  CHECK_FALSE(amp::layout(w, true).has_close);
  const auto back = amp::parse(amp::serialize(w));
  CHECK(back.close_x == 20);
  CHECK(back.art_x == 10);
  CHECK(back.artist_y == 2);
  CHECK_FALSE(back.close_show);
}

TEST_CASE("discord gateway frames") {
  using namespace amp::discord;
  const char* update = R"({"t":"PRESENCE_UPDATE","s":7,"op":0,"d":{"user":{"id":"1234"},"status":"online","guild_id":"9","activities":[
    {"name":"Spotify","type":2,"details":"x"},
    {"name":"Elden \"Ring\" \u00e9\ud83d\ude00","type":0,"details":"Limgrave","state":"Exploring\nnow"}]}})";
  auto j = parse_json(update);
  REQUIRE(j);
  auto g = game_from_event(*j, "1234");
  REQUIRE(g);
  CHECK(g->name == L"Elden \"Ring\" \u00e9\xD83D\xDE00");
  CHECK(g->details == L"Limgrave");
  CHECK(g->state == L"Exploring now");
  CHECK_FALSE(game_from_event(*j, "999").has_value());  // somebody else
  // no Playing activity (only Listening / custom status): not playing
  auto j2 = parse_json(R"({"t":"PRESENCE_UPDATE","d":{"user":{"id":"1234"},"status":"online","activities":[{"name":"Spotify","type":2},{"name":"Custom Status","type":4,"state":"hi"}]}})");
  REQUIRE(j2);
  auto g2 = game_from_event(*j2, "1234");
  REQUIRE(g2);
  CHECK_FALSE(g2->playing());
  // going offline clears it even if stale activities are present
  auto j3 = parse_json(R"({"t":"PRESENCE_UPDATE","d":{"user":{"id":"1234"},"status":"offline","activities":[{"name":"Game","type":0}]}})");
  REQUIRE(j3);
  CHECK_FALSE(game_from_event(*j3, "1234")->playing());
  // initial state arrives inside GUILD_CREATE
  auto j4 = parse_json(R"({"t":"GUILD_CREATE","s":2,"op":0,"d":{"id":"9","presences":[{"user":{"id":"5"},"status":"online","activities":[]},{"user":{"id":"1234"},"status":"dnd","activities":[{"name":"Minecraft","type":0}]}]}})");
  REQUIRE(j4);
  auto g4 = game_from_event(*j4, "1234");
  REQUIRE(g4);
  CHECK(g4->name == L"Minecraft");
  CHECK_FALSE(game_from_event(*j4, "777").has_value());
  // other events say nothing
  auto j5 = parse_json(R"({"t":"READY","s":1,"op":0,"d":{"v":10}})");
  REQUIRE(j5);
  CHECK_FALSE(game_from_event(*j5, "1234").has_value());
  CHECK_FALSE(parse_json("{\"a\":").has_value());
  CHECK_FALSE(parse_json("").has_value());
  auto hello = parse_json(R"({"t":null,"s":null,"op":10,"d":{"heartbeat_interval":41250}})");
  REQUIRE(hello);
  CHECK(static_cast<int>(hello->get("op")->num) == 10);
  CHECK(static_cast<int>(hello->get("d")->get("heartbeat_interval")->num) == 41250);
}

TEST_CASE("discord tag wording") {
  amp::discord::Game g{L"Dungeons & Dragons", L"Level 3", L"<party>"};
  CHECK(amp::discord::replace_tags("[Playing %game]", g) == "[Playing Dungeons &amp; Dragons]");
  CHECK(amp::discord::replace_tags("%game - %details (%state) 100%", g) == "Dungeons &amp; Dragons - Level 3 (&lt;party&gt;) 100%");
  CHECK(amp::discord::replace_tags("%game", amp::discord::Game{L"caf\u00e9 \u30c6", L"", L""}) == "caf\xe9 ?");
  // nothing playing: nothing is shown
  CHECK(amp::discord::tag_text("[Playing %game]", amp::discord::Game{}).empty());
  CHECK(amp::discord::tag_text("", g).empty());
  CHECK(amp::discord::tag_text("[Playing %game]", g) == "[Playing Dungeons &amp; Dragons]");
  const auto [pre, post] = amp::discord::split_format("[#GM] playing <i>%game</i> %state!");
  CHECK(pre == "[#GM] playing <i>");
  CHECK(post == "!");
  const auto [p2, s2] = amp::discord::split_format("[Playing %game]");
  CHECK(p2 == "[Playing ");
  CHECK(s2 == "]");
}

TEST_CASE("discord local detection index and matching") {
  using namespace amp::discord;
  const auto j = parse_json(R"([
    {"id":"1","name":"Elden Ring","executables":[{"os":"win32","name":"eldenring.exe","is_launcher":false},{"os":"linux","name":"er","is_launcher":false}]},
    {"id":"2","name":"Some Shooter","executables":[{"os":"win32","name":"game/bin/x64/shooter.exe","is_launcher":false},{"os":"win32","name":"shooter_launcher.exe","is_launcher":true}]},
    {"id":"3","name":"Generic Thing","executables":[{"os":"win32","name":"game.exe","is_launcher":false}]},
    {"id":"4","name":"Caf\u00e9 Tycoon","executables":[{"os":"win32","name":">cafe.exe","is_launcher":false}]},
    {"id":"5","name":"Other Shooter","executables":[{"os":"win32","name":"bin/shooter.exe","is_launcher":false}]},
    {"id":"6","name":"No exes"}
  ])");
  REQUIRE(j);
  const DetectIndex idx = index_from_json(*j);
  CHECK_FALSE(idx.empty());
  CHECK(match_process(idx, "C:\\Games\\EldenRing\\ELDENRING.EXE")->name == "Elden Ring");
  CHECK(match_process(idx, "C:\\Games\\EldenRing\\ELDENRING.EXE")->key == "eldenring.exe");
  CHECK(match_process(idx, "D:\\x\\game\\bin\\x64\\shooter.exe")->name == "Some Shooter");  // the longer listed path wins
  CHECK(match_process(idx, "D:\\x\\bin\\shooter.exe")->name == "Other Shooter");
  CHECK_FALSE(match_process(idx, "D:\\x\\shooter.exe").has_value());                // a folder is required
  CHECK_FALSE(match_process(idx, "C:\\x\\shooter_launcher.exe").has_value());       // launchers are skipped
  CHECK_FALSE(match_process(idx, "C:\\x\\game.exe").has_value());                   // too generic on its own
  CHECK_FALSE(match_process(idx, "C:\\x\\er").has_value());                         // not a Windows program
  CHECK(match_process(idx, "C:\\x\\cafe.exe")->name == "Caf\xc3\xa9 Tycoon");
  CHECK_FALSE(match_process(idx, "C:\\x\\notepad.exe").has_value());
  // the cached text form gives the same answers
  const DetectIndex again = index_from_text(index_to_text(idx));
  CHECK(again.count == idx.count);
  CHECK(match_process(again, "C:\\Games\\EldenRing\\eldenring.exe")->name == "Elden Ring");
  CHECK(index_from_text("garbage").empty());
}

TEST_CASE("discord remembered game names") {
  using namespace amp::discord;
  NameMemory m;
  m.names["eldenring.exe"] = "Elden Ring (modded)";
  m.names["cafe.exe"] = "";
  const NameMemory back = NameMemory::parse(m.text());
  CHECK(back.has("eldenring.exe"));
  CHECK(back.names.at("eldenring.exe") == "Elden Ring (modded)");
  CHECK(back.has("cafe.exe"));
  CHECK(back.names.at("cafe.exe").empty());
  CHECK_FALSE(back.has("other.exe"));
  CHECK(NameMemory::parse("Bad Line\n\tno key\nFOO.EXE\tName\r\n").names.at("foo.exe") == "Name");
}

TEST_CASE("discord @game announcement") {
  using namespace amp::discord;
  const Game g{L"Elden Ring", L"", L""};
  CHECK(broadcast_line(":is playing %game.", g) == ":is playing Elden Ring.");
  CHECK(broadcast_line("I am playing %game", g) == "\"I am playing Elden Ring");
  CHECK(broadcast_line(":is playing %game.", Game{}).empty());  // no game: nothing is sent (the command says so privately)
  CHECK(broadcast_line("", g).empty());
}

#include "discord_extra_logic.hpp"

TEST_CASE("discord rpc: frames and activity json") {
  using namespace amp::discord;
  const std::string f = rpc_frame(1, "{\"a\":1}");
  REQUIRE(f.size() == 8 + 7);
  const auto p = parse_rpc_frame(f + "extra");
  REQUIRE(p);
  CHECK(p->op == 1);
  CHECK(p->json == "{\"a\":1}");
  CHECK(p->used == f.size());
  CHECK_FALSE(parse_rpc_frame(f.substr(0, 10)));
  CHECK(expand_presence("In %dream - as %character", {"The Den", "Fox", "", ""}) == "In The Den - as Fox");
  CHECK(expand_presence("%song - %dream", {"", "", "", ""}).empty());
  CHECK(expand_presence("Listening to %song", {"", "", "", ""}) == "Listening to");
  CHECK(clip_activity("a").empty());
  CHECK(clip_activity(std::string(300, 'x')).size() == 120);
  Activity a;
  a.details = "In The Den";
  a.state = "x";  // too short: left out
  a.start = 1700000000;
  a.large_image = "furcadia";
  const std::string j = set_activity_json(a, 42, "n1");
  CHECK(j == "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":42,\"activity\":{\"details\":\"In The Den\",\"timestamps\":{\"start\":1700000000},"
             "\"assets\":{\"large_image\":\"furcadia\"}}},\"nonce\":\"n1\"}");
  CHECK(app_id_ok("123456789012345678"));
  CHECK_FALSE(app_id_ok("abc"));
}

TEST_CASE("discord whispers: relay text and reply rules") {
  using namespace amp::discord;
  CHECK(relay_text("Bad_Wolf", "hi *there* @everyone") == "**Bad\\_Wolf** whispers: hi \\*there\\* @\xE2\x80\x8B" "everyone");
  std::vector<std::string> contacts;
  remember_contact(contacts, "Bad Wolf");
  remember_contact(contacts, "Fox");
  remember_contact(contacts, "bad wolf");  // same person: moves to the end, no duplicate
  REQUIRE(contacts.size() == 2);
  CHECK(contacts.back() == "bad wolf");

  auto r = parse_discord_message("hello", "", contacts);  // plain text -> the last whisperer
  REQUIRE(r.ok);
  CHECK(r.target == "bad wolf");
  CHECK(r.text == "hello");
  r = parse_discord_message("fox: over here", "", contacts);
  REQUIRE(r.ok);
  CHECK(r.target == "Fox");
  CHECK(r.text == "over here");
  r = parse_discord_message("Note: this is not a name", "", contacts);  // unknown name before a colon: just text for the last person
  REQUIRE(r.ok);
  CHECK(r.target == "bad wolf");
  CHECK(r.text == "Note: this is not a name");
  r = parse_discord_message("/w New Person: hi!", "", contacts);
  REQUIRE(r.ok);
  CHECK(r.target == "New Person");
  CHECK(r.text == "hi!");
  r = parse_discord_message("/w Newbie hello there", "", contacts);
  REQUIRE(r.ok);
  CHECK(r.target == "Newbie");
  CHECK(r.text == "hello there");
  remember_contact(contacts, "Roxy Cleo");  // a known two-word name, with no colon, shouldn't be cut at the first space
  r = parse_discord_message("/w Roxy Cleo hi there", "", contacts);
  REQUIRE(r.ok);
  CHECK(r.target == "Roxy Cleo");
  CHECK(r.text == "hi there");
  r = parse_discord_message("anything", "Fox", contacts);  // a Discord reply wins
  CHECK(r.target == "Fox");
  r = parse_discord_message("hello", "", {});
  CHECK_FALSE(r.ok);
  CHECK_FALSE(r.error.empty());
  CHECK_FALSE(parse_discord_message("/w Bad:", "", contacts).ok);
}
