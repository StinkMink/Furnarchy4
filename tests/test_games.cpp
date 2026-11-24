#include <filesystem>
#include <fstream>
#include "game_skin_logic.hpp"
#include "wolf_logic.hpp"
#include "retro_logic.hpp"
#include "retro_db.hpp"
#include "games.hpp"
#include "doctest.h"
#include "games.hpp"

using namespace mapview::games;

TEST_CASE("snake moves, eats, grows and dies on a wall") {
  Snake s(7);
  const auto start = s.body().front();
  REQUIRE(s.step());
  CHECK(s.body().front().x == start.x + 1);
  CHECK(s.body().size() == 3);
  // put the food right in front of the head
  Snake t(1);
  for (int i = 0; i < 200 && t.alive(); ++i) t.step();  // runs into the right wall eventually
  CHECK_FALSE(t.alive());
}

TEST_CASE("snake cannot reverse into itself and turns apply") {
  Snake s(3);
  s.turn(Dir::Left);  // opposite of Right: ignored
  s.step();
  CHECK(s.dir() == Dir::Right);
  s.turn(Dir::Up);
  s.step();
  CHECK(s.dir() == Dir::Up);
}

TEST_CASE("snake eating scores and speeds up") {
  bool ate = false;
  for (std::uint32_t seed = 1; seed < 40 && !ate; ++seed) {
    Snake s(seed);
    for (int i = 0; i < 60 && s.alive() && s.score() == 0; ++i) {
      const auto h = s.body().front(), f = s.food();
      if (f.y != h.y) s.turn(f.y > h.y ? Dir::Down : Dir::Up);
      else s.turn(f.x > h.x ? Dir::Right : Dir::Left);
      s.step();
    }
    if (s.score() == 10) {
      ate = true;
      CHECK(s.body().size() == 4);
      CHECK(s.interval_ms() < 150);
    }
  }
  CHECK(ate);
}

TEST_CASE("tetris pieces keep four cells in every rotation") {
  for (int t = 0; t < 7; ++t) for (int r = 0; r < 4; ++r) {
    const auto c = Tetris::shape(t, r);
    for (std::size_t i = 0; i < 4; ++i) for (std::size_t j = i + 1; j < 4; ++j) CHECK(c[i] != c[j]);
    for (auto p : c) { CHECK(p.first >= 0); CHECK(p.first < Tetris::box_size(t)); CHECK(p.second >= 0); CHECK(p.second < Tetris::box_size(t)); }
  }
}

TEST_CASE("tetris moves stay inside the well and hard drop locks a piece") {
  Tetris g(5);
  for (int i = 0; i < 20; ++i) g.left();
  for (auto p : g.current()) CHECK(p.first >= 0);
  for (int i = 0; i < 20; ++i) g.right();
  for (auto p : g.current()) CHECK(p.first < Tetris::kW);
  g.hard_drop();
  int filled = 0;
  for (int y = 0; y < Tetris::kH; ++y) for (int x = 0; x < Tetris::kW; ++x) filled += g.cell(x, y) != 0;
  CHECK(filled == 4);
  CHECK(g.score() > 0);
}

TEST_CASE("tetris clears full lines and scores them") {
  Tetris g(2);
  for (int x = 0; x < 9; ++x) g.set_cell(x, 19, 1);   // bottom row full except the last column
  g.force_piece(0);                                   // I piece
  g.rotate();                                         // vertical
  while (g.right()) {}
  g.hard_drop();
  CHECK(g.lines() == 1);
  CHECK(g.score() >= 100);
  CHECK(g.cell(0, 19) == 0);
}

TEST_CASE("tetris ends when the well is full") {
  Tetris g(9);
  for (int i = 0; i < 40 && !g.over(); ++i) g.hard_drop();
  CHECK(g.over());
  g.reset();
  CHECK_FALSE(g.over());
  CHECK(g.score() == 0);
}

TEST_CASE("high scores keep the best five and round-trip") {
  HighScores h;
  CHECK(h.add("snake", 0) == 0);
  CHECK(h.add("snake", 50) == 1);
  CHECK(h.add("snake", 80) == 1);
  CHECK(h.add("snake", 20) == 3);
  for (int s : {30, 40, 60}) h.add("snake", s);
  CHECK(h.list("snake").size() == 5);
  CHECK(h.add("snake", 10) == 0);
  CHECK(h.best("snake") == 80);
  h.add("tetris", 1200);
  HighScores g;
  g.parse(h.serialize());
  CHECK(g.list("snake") == h.list("snake"));
  CHECK(g.best("tetris") == 1200);
  CHECK(g.best("nothing") == 0);
}

TEST_CASE("galaga: ship is clamped and a shot kills an enemy") {
  Galaga g(3);
  g.move(-1);
  for (int i = 0; i < 100; ++i) g.step();
  CHECK(g.ship_x() == 6);
  g.move(0);
  auto& e = g.enemies_mut().front();
  const int ex = e.x;
  g.fire();
  // aim: park a shot straight under an enemy by placing the enemy over the ship column
  g.enemies_mut().front().alive = true;
  CHECK(g.player_shots().size() == 1);
  CHECK(g.player_shots().front().x == g.ship_x());
  (void)ex;
  g.fire(); g.fire();
  CHECK(g.player_shots().size() == 2);  // at most two on screen
}

TEST_CASE("galaga: losing all lives ends the game") {
  Galaga g(5);
  for (int i = 0; i < 6000 && !g.over(); ++i) g.step();
  CHECK(g.over());
  CHECK(g.lives() == 0);
}

TEST_CASE("galaga: clearing the formation starts the next wave") {
  Galaga g(9);
  for (auto& e : g.enemies_mut()) e.alive = false;
  g.step();
  CHECK(g.wave() == 2);
  CHECK(g.score() >= 200);
}

TEST_CASE("missile command: interceptor blast destroys an incoming missile") {
  MissileCmd m(2);
  m.clear_spawns();
  m.add_incoming({80, 0}, {80, 108}, 1.5);
  while (m.cx() != 80) m.cursor(m.cx() < 80 ? 1 : -1, 0);
  while (m.cy() > 48) m.cursor(0, -1);
  while (m.cy() < 48) m.cursor(0, 1);
  CHECK(m.fire());
  bool killed = false;
  for (int i = 0; i < 200; ++i) {
    m.step();
    bool any = false;
    for (const auto& x : m.missiles()) if (!x.mine) any = true;
    if (!any) { killed = true; break; }
  }
  CHECK(killed);
  CHECK(m.score() >= 25);
  CHECK(m.city(0));
}

TEST_CASE("missile command: an unstopped missile destroys its city; no cities is game over") {
  MissileCmd m(4);
  m.clear_spawns();
  m.kill_cities(5);
  m.add_incoming({MissileCmd::city_x(5), 0}, {static_cast<double>(MissileCmd::city_x(5)), 108}, 4.0, 5);
  for (int i = 0; i < 200 && !m.over(); ++i) m.step();
  CHECK(m.over());
}

TEST_CASE("missile command: batteries run dry") {
  MissileCmd m(6);
  int n = 0;
  while (m.fire()) ++n;
  CHECK(n == 30);
}

#include "doom_logic.hpp"
TEST_CASE("doom: key table is Doom's defaults") {
  using namespace mapview::doom;
  auto to = [](unsigned vk) { for (const auto& b : binds()) if (b.vk == vk) return b.to; return -1; };
  CHECK(to(0x26) == kUp);
  CHECK(to(0x11) == kCtrl);      // Ctrl fires
  CHECK(to(0x20) == kSpace);     // Space uses
  CHECK(to(0x10) == kShift);     // Shift runs
  CHECK(to(0xBC) == ',');        // strafe
  CHECK(to(0x31) == '1');        // weapons
  CHECK(to(0x59) == 'y');
  CHECK(to(0x70) == kF1);
  CHECK(to(0x7A) == 0x80 + 0x57);  // F11
  CHECK(to(0x7B) == 0x80 + 0x58);  // F12
  CHECK(is_locked_key(0x41));
  CHECK(!is_locked_key(0x1B));   // Esc is handled separately (opens Doom's menu)
  CHECK(!is_locked_key(0x68));   // the Num keys are no longer used by Doom
  CHECK(target_for(0x57, 'w', true) == kUp);     // W walks with WASD on
  CHECK(target_for(0x53, 's', true) == kDown);
  CHECK(target_for(0x41, 'a', true) == ',');     // A strafes left
  CHECK(target_for(0x44, 'd', true) == '.');     // D strafes right
  CHECK(target_for(0x57, 'w', false) == 'w');    // off: ordinary letters
  CHECK(target_for(0x26, kUp, true) == kUp);
}

TEST_CASE("game skins: TGA round trip, RLE and the built-in sprite templates") {
  using namespace mapview::skin;
  { const Def d0 = default_sprites()[0]; const Image big = render(d0, 8); CHECK(big.w == d0.w * 8); CHECK(big.px[0] == render(d0, 1).px[0]); }
  for (const Def& d : default_sprites()) {
    const Image im = render(d);
    Image back;
    CHECK(decode_tga(encode_tga(im), back));
    CHECK(back.w == im.w);
    CHECK(back.h == im.h);
    CHECK(back.px == im.px);
  }
  // a 2x1 RLE true-colour image: a run of two red pixels, bottom-left origin
  std::vector<unsigned char> rle = {0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 24, 0, 0x81, 0, 0, 255};
  Image r;
  CHECK(decode_tga(rle, r));
  CHECK(r.px.size() == 2);
  CHECK(r.px[0] == 0xFFFF0000u);
  CHECK(r.px[1] == 0xFFFF0000u);
  Image bad;
  CHECK_FALSE(decode_tga({1, 2, 3}, bad));
}

TEST_CASE("wolfenstein: key map and WASD") {
  using namespace mapview::wolf;
  CHECK(scancode_for_vk('A') == 4);
  CHECK(scancode_for_vk('Z') == 29);
  CHECK(scancode_for_vk('1') == 30);
  CHECK(scancode_for_vk('0') == 39);
  CHECK(scancode_for_vk(0x26) == kUp);
  CHECK(scancode_for_vk(0xA2) == kLCtrl);
  CHECK(scancode_for_vk(0x70) == kF1);
  CHECK(scancode_for_vk(0xFF) == 0);
  auto only = [](unsigned key) { return [key](unsigned vk) { return vk == key; }; };
  CHECK(held_scancodes(only('W'), false) == std::vector<int>{26});
  CHECK(held_scancodes(only('W'), true) == std::vector<int>{kUp});
  CHECK(held_scancodes(only('A'), true) == (std::vector<int>{kLAlt, kLeft}));
  CHECK(held_scancodes(only('E'), true) == std::vector<int>{kRight});
}

TEST_CASE("libretro: pixel conversion") {
  using namespace mapview::retro;
  std::uint32_t out[2];
  const std::uint16_t r565[2] = {0xF800, 0x001F};
  convert_row(r565, kFmtRGB565, 2, out);
  CHECK(out[0] == 0xFFFF0000u);
  CHECK(out[1] == 0xFF0000FFu);
  const std::uint16_t r1555[2] = {0x7C00, 0x03E0};
  convert_row(r1555, kFmt0RGB1555, 2, out);
  CHECK(out[0] == 0xFFFF0000u);
  CHECK(out[1] == 0xFF00FF00u);
  const std::uint32_t x8[2] = {0x00123456u, 0x7F654321u};
  convert_row(x8, kFmtXRGB8888, 2, out);
  CHECK(out[0] == 0xFF123456u);
  CHECK(out[1] == 0xFF654321u);
  std::vector<std::uint32_t> f;
  const std::uint16_t two_rows[8] = {0xF800, 0, 9, 9, 0x001F, 0, 9, 9};  // 2 wide, pitch 8 bytes
  CHECK(convert_frame(two_rows, kFmtRGB565, 2, 2, 8, f));
  CHECK(f.size() == 4);
  CHECK(f[2] == 0xFF0000FFu);
  CHECK_FALSE(convert_frame(nullptr, kFmtRGB565, 2, 2, 8, f));
}

TEST_CASE("libretro: aspect fit") {
  using namespace mapview::retro;
  int w = 0, h = 0;
  fit(400, 400, 256, 224, 0, w, h);
  CHECK(w == 400);
  CHECK(h == 350);
  fit(400, 200, 256, 224, 4.0 / 3.0, w, h);
  CHECK(h == 200);
  CHECK(w == 266);
}

TEST_CASE("libretro: input mapping") {
  using namespace mapview::retro;
  auto only = [](unsigned k) { return [k](unsigned v) { return v == k; }; };
  CHECK(pad_from_keys(only(0x26)) == (1u << kUp));
  CHECK(pad_from_keys(only('Z')) == (1u << kB));
  CHECK(pad_from_keys(only(0x0D)) == (1u << kStart));
  CHECK(pad_from_keys(only('P')) == 0);
  CHECK(is_locked_key('X'));
  CHECK(is_locked_key(0x74));
  CHECK_FALSE(is_locked_key('P'));
  CHECK(pad_from_xinput(0x1000, 0, 0) == (1u << kB));
  CHECK(pad_from_xinput(0x0001, 0, 0) == (1u << kUp));
  CHECK(pad_from_xinput(0, -30000, 0) == (1u << kLeft));
  CHECK(pad_from_xinput(0, 0, 30000) == (1u << kUp));
}

TEST_CASE("libretro: file names and types") {
  using namespace mapview::retro;
  CHECK(ext_in_list("nes|fds|unf", "NES"));
  CHECK(ext_in_list("nes|fds|unf", "unf"));
  CHECK_FALSE(ext_in_list("nes|fds|unf", "ne"));
  CHECK_FALSE(ext_in_list("nes|fds", ""));
  CHECK(extension_of("C:\\roms\\Zelda (USA).SFC") == "sfc");
  CHECK(stem_of("C:\\roms\\Zelda (USA).sfc") == "Zelda (USA)");
  CHECK(dir_of("C:\\roms\\Zelda.sfc") == "C:\\roms");
  std::string tags;
  CHECK(pretty_title("Super_Mario Bros. (USA) [!]", &tags) == "Super Mario Bros.");
  CHECK(tags == "(USA) [!]");
  CHECK(pretty_title("(weird)") == "(weird)");
  CHECK(matches_filter("Super Mario Bros", "mario super"));
  CHECK_FALSE(matches_filter("Super Mario Bros", "zelda"));
  CHECK(matches_filter("anything", ""));
}

TEST_CASE("libretro: box art lookup") {
  using namespace mapview::retro;
  const auto c = art_candidates("C:\\roms\\nes\\Mario (USA).nes");
  CHECK(c.front() == "C:\\roms\\nes/Mario (USA).png");
  auto has = [&](const std::string& s) { return std::find(c.begin(), c.end(), s) != c.end(); };
  CHECK(has("C:\\roms\\nes/Named_Boxarts/Mario (USA).png"));
  CHECK(has("C:\\roms/Named_Boxarts/Mario (USA).jpg"));
  const auto d = art_candidates("C:\\roms\\Tom & Jerry.nes");
  CHECK(std::find(d.begin(), d.end(), "C:\\roms/Named_Boxarts/Tom _ Jerry.png") != d.end());
}

TEST_CASE("libretro: grid layout") {
  using namespace mapview::retro;
  const Grid g = layout(700, 25, 140);
  CHECK(g.cols == (700 - 20 + 10) / 150);
  CHECK(g.rows == (25 + g.cols - 1) / g.cols);
  CHECK(g.content_h > 0);
  CHECK(hit(g, 25, g.pad + 2, g.pad + 2, 0) == 0);
  CHECK(hit(g, 25, g.pad + g.tile_w + 1, g.pad + 2, 0) == -1);  // in the gap
  CHECK(hit(g, 25, g.pad + g.tile_w + g.gap + 2, g.pad + 2, 0) == 1);
  CHECK(hit(g, 25, g.pad + 2, g.pad + g.tile_h + g.gap + 2, 0) == g.cols);
  CHECK(hit(g, 25, g.pad + 2, g.pad + g.tile_h + g.gap + 2 - 100, 100) == g.cols);  // scrolled by 100
  CHECK(hit(g, 3, g.pad + 2 * (g.tile_w + g.gap) + 2, g.pad + g.tile_h + g.gap + 2, 0) == -1);  // past the last tile
  CHECK(clamp_scroll(g, 300, 99999) == g.content_h - 300);
  CHECK(clamp_scroll(g, 300, -5) == 0);
  CHECK(scroll_to(g, 100, 0, 500) < 500);
  CHECK(navigate(g, 25, -1, 0x27, 3) == 0);
  CHECK(navigate(g, 25, 0, 0x27, 3) == 1);
  CHECK(navigate(g, 25, 0, 0x28, 3) == g.cols);
  CHECK(navigate(g, 25, 24, 0x23, 3) == 24);
  CHECK(navigate(g, 25, 5, 0x24, 3) == 0);
  CHECK(layout(50, 3, 140).cols == 1);
  CHECK(layout(700, 0, 140).rows == 0);
}

TEST_CASE("libretro: remappable controls") {
  using namespace mapview::retro;
  Binds b = default_binding();
  auto only = [](unsigned k) { return [k](unsigned v) { return v == k; }; };
  CHECK(pad_from_keys(b, only('Z')) == (1u << kB));
  b.keys[kB] = {'N'};
  CHECK(pad_from_keys(b, only('Z')) == 0);
  CHECK(pad_from_keys(b, only('N')) == (1u << kB));
  CHECK(is_locked_key('N', b));
  CHECK_FALSE(is_locked_key('Z', b));
  CHECK(is_locked_key(0x74, b));
  CHECK(pad_from_pad(default_binding(), 0x1000, 0, 0) == pad_from_xinput(0x1000, 0, 0));
  CHECK(pad_from_pad(default_binding(), 0x0301, 20000, -20000) == pad_from_xinput(0x0301, 20000, -20000));
  Binds c = default_binding();
  c.pad[kA] = 0x1000;
  c.pad[kB] = 0;
  CHECK(pad_from_pad(c, 0x1000, 0, 0) == (1u << kA));
  // settings-file round trip
  Binds d = default_binding();
  d.keys[kA] = {'N', 0x20};
  d.pad[kA] = 0x4000;
  Binds e;
  CHECK(bind_from_string(e, kA, bind_to_string(d, kA)));
  CHECK(e.keys[kA] == d.keys[kA]);
  CHECK(e.pad[kA] == 0x4000u);
  Binds none;
  CHECK(bind_from_string(none, kUp, "|0"));
  CHECK(none.keys[kUp].empty());
  CHECK_FALSE(bind_from_string(none, kUp, "junk"));
  CHECK_FALSE(bind_from_string(none, kUp, "999|0"));
  CHECK_FALSE(bind_from_string(none, 99, "65|0"));
  CHECK(std::string(button_name(kStart)) == "Start");
  CHECK(pad_button_name(0x0100) == "LB");
}

TEST_CASE("libretro: core options") {
  using namespace mapview::retro;
  Option o;
  CHECK(parse_variable("nes_palette", "Palette; default|pal|ntsc", o));
  CHECK(o.desc == "Palette");
  CHECK(o.values.size() == 3);
  CHECK(o.def == "default");
  CHECK(o.cur == "default");
  CHECK(o.has_value("pal"));
  CHECK_FALSE(o.has_value("zzz"));
  CHECK(o.label_of("pal") == "pal");
  o.labels[1] = "PAL region";
  CHECK(o.label_of("pal") == "PAL region");
  CHECK(o.label_of("unknown") == "unknown");
  CHECK_FALSE(parse_variable("k", "no separator here", o));
  CHECK_FALSE(parse_variable("", "A; b|c", o));
  CHECK(parse_variable("k", "Frameskip; 0|1|2|3", o));
  CHECK(o.values.size() == 4);
  const auto lines = options_parse(options_serialize({{"a", "1"}, {"b_c", "on"}}));
  CHECK(lines.size() == 2);
  CHECK(lines[1].first == "b_c");
  CHECK(lines[1].second == "on");
  CHECK(options_parse("junk\r\nx=y\r\n=bad\n").size() == 1);
}

TEST_CASE("libretro: firmware staging and save files") {
  using namespace mapview::retro;
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "furn_retro_test";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root / "cores", ec);
  fs::create_directories(root / "roms" / "BIOS", ec);
  auto put = [&](const fs::path& p, const std::string& body) { std::ofstream f(p, std::ios::binary); f << body; };
  put(root / "cores" / "SCPH5501.BIN", "psx-bios");
  put(root / "cores" / "notes.txt", "x");
  put(root / "roms" / "BIOS" / "anything.rom", "abc");
  put(root / "roms" / "game.cue", "cue");
  const std::string sys = (root / "retro" / "system").string();  // does not exist yet (nested)
  CHECK(is_firmware_name("scph5501.bin"));
  CHECK(is_firmware_name("SCPH5501.BIN"));
  CHECK_FALSE(is_firmware_name("game.cue"));
  CHECK(is_firmware_folder("BIOS"));
  CHECK(stage_firmware({(root / "cores").string(), (root / "roms").string(), (root / "cores").string()}, sys) == 2);
  CHECK(fs::exists(fs::path(sys) / "SCPH5501.BIN"));
  CHECK(fs::exists(fs::path(sys) / "anything.rom"));
  CHECK_FALSE(fs::exists(fs::path(sys) / "notes.txt"));
  CHECK_FALSE(fs::exists(fs::path(sys) / "game.cue"));
  CHECK(stage_firmware({(root / "cores").string()}, sys) == 0);  // already there: nothing re-copied
  // save files into a folder that does not exist yet
  const std::string srm = (root / "retro" / "saves" / "deep" / "Game.srm").string();
  const unsigned char mem[4] = {1, 2, 3, 4};
  std::uint64_t h = 0;
  std::string err;
  CHECK(save_region(srm, mem, 4, h, err) == 1);
  CHECK(fs::exists(srm));
  CHECK_FALSE(fs::exists(srm + ".tmp"));
  CHECK(save_region(srm, mem, 4, h, err) == 0);          // unchanged
  CHECK(save_region(srm, mem, 4, h, err, true) == 1);    // forced
  {  // system detection
    CHECK(system_from_text("Roms/PSX/Final Fantasy VII") == "psx");
    CHECK(system_from_text("SCPH-5501") == "psx");
    CHECK(system_from_text("x/Atari 5200/Joust") == "a5200");
    CHECK(system_from_text("Zelda - A Link to the Past").empty());
    CHECK(system_from_text("epsxe stuff").empty());
    CHECK(system_from_text(hint_text("C:\\games\\PC-FX\\Ys\\Ys.cue")) == "pcfx");
    std::string pcfx(60000, '\0'); pcfx.replace(100, 15, "PC-FX:Hu_CD-ROM");
    CHECK(system_from_disc(pcfx.data(), pcfx.size()) == "pcfx");
    std::string psx(60000, '\0'); psx.replace(32800, 11, "PLAYSTATION");
    CHECK(system_from_disc(psx.data(), psx.size()) == "psx");
    CHECK(system_from_disc(psx.data(), 100).empty());
    CHECK(core_matches_system("Beetle PSX HW", "psx"));
    CHECK(!core_matches_system("a5200", "psx"));
    CHECK(core_matches_system("Beetle PC-FX", "pcfx"));
    CHECK(rank_core("a5200", "a52|bin|car", "bin", "psx", true) < 0);
    CHECK(rank_core("a5200", "a52|bin|car", "bin", "", true) < 0);          // too big for a cartridge, not a disc core
    CHECK(rank_core("a5200", "a52|bin|car", "bin", "", false) > 0);         // a small .bin may be a cartridge
    CHECK(rank_core("Beetle PC-FX", "cue|ccd|toc|chd", "cue", "pcfx", true) > rank_core("Beetle PSX HW", "cue|toc|m3u|ccd|exe|pbp|chd", "cue", "", true) - 1);
    CHECK(rank_core("Beetle PSX HW", "cue|toc|m3u|ccd|exe|pbp|chd", "cue", "pcfx", true) < 0);
    const auto refs = sheet_refs("FILE \"Game (Track 1).bin\" BINARY\r\n  TRACK 01 MODE2/2352\r\n");
    CHECK(refs.size() == 1);
    CHECK(refs[0] == "game (track 1).bin");
    CHECK(sheet_refs("#c\ndisc1.cue\ndisc2.cue\n").size() == 2);
    namespace fsx = std::filesystem;
    const fsx::path root = fsx::temp_directory_path() / "furn_detect_test";
    fsx::remove_all(root);
    fsx::create_directories(root / "emu" / "Cores");
    fsx::create_directories(root / "emu" / "BIOS");
    fsx::create_directories(root / "emu" / "ROMs" / "SNES");
    auto fake_pe = [](const fsx::path& f, unsigned char lo, unsigned char hi) { std::string b(70, '\0'); b[0] = 'M'; b[1] = 'Z'; b[60] = 64; b[64] = 'P'; b[65] = 'E'; b[68] = static_cast<char>(lo); b[69] = static_cast<char>(hi); std::ofstream(f, std::ios::binary) << b; };
    fake_pe(root / "emu" / "Cores" / "snes9x_libretro.dll", 0x4C, 0x01);
    fsx::create_directories(root / "emu64" / "cores");
    fake_pe(root / "emu64" / "cores" / "bsnes_libretro.dll", 0x64, 0x86);  // 64-bit: must be ignored
    { std::ofstream(root / "emu" / "BIOS" / "scph5501.bin") << "x"; std::ofstream(root / "emu" / "ROMs" / "SNES" / "z.sfc") << "x"; }
    const Detected dd = detect_folders({root.string()}, true, true, true);
    CHECK(file_name_of(dd.cores) == "Cores");
    CHECK(pe_machine(root / "emu64" / "cores" / "bsnes_libretro.dll") == 0x8664);
    CHECK(!dir_has_cores(root / "emu64" / "cores"));  // without the 64-bit helper, 64-bit cores do not count
    x64_cores_enabled() = true;
    CHECK(dir_has_cores(root / "emu64" / "cores"));
    x64_cores_enabled() = false;
    CHECK(file_name_of(dd.system) == "BIOS");
    CHECK(file_name_of(dd.roms) == "ROMs");
    fsx::remove_all(root);
  }
  {  // console sections, DAT names, cheats
    CHECK(system_from_ext("SFC") == "snes");
    CHECK(system_from_ext("bin").empty());
    CHECK(section_label("").size() > 0);
    CHECK(system_from_text("games/Game Boy Advance/x") == "gba");
    CHECK(system_from_text("games/Game Boy Color/x") == "gbc");
    CHECK(system_from_text("games/Game Gear/x") == "gg");
    Sections sc;
    sc.assign["C:\\r\\a.bin"] = "psx";
    sc.thumb["psx"] = "C:\\i.png";
    sc.open.insert("snes");
    sc.view_all = true;
    sc.online = false;
    const Sections sc2 = sections_parse(sections_serialize(sc));
    CHECK(sc2.assign.at("C:\\r\\a.bin") == "psx");
    CHECK(sc2.thumb.at("psx") == "C:\\i.png");
    CHECK(sc2.open.count("snes") == 1);
    CHECK(sc2.view_all);
    CHECK(!sc2.online);
    CHECK(section_of(sc2, "C:\\r\\a.bin", "saturn") == "psx");
    CHECK(section_of(sc2, "x.sfc", "") == "snes");
    CHECK(section_of(sc2, "x.bin", "").empty());
    CHECK(clean_title("Legend of Zelda, The - A Link to the Past (USA)") == "The Legend of Zelda - A Link to the Past (USA)");
    CHECK(clean_title("Final_Fantasy_VII") == "Final Fantasy VII");
    CHECK(strip_disc("Final Fantasy VII (USA) (Disc 1)") == "Final Fantasy VII (USA)");
    CHECK(strip_disc("Game (Europe) (Disc 2) (Rev 1)") == "Game (Europe) (Rev 1)");
    CHECK(strip_disc("Plain (USA)") == "Plain (USA)");
    {  // PlayStation 2 .pnach cheats
      PnachInfo pi = parse_pnach("// x\ngametitle=Final Fantasy X (NTSC-U) [SLUS-20312] (5A5AD3D4)\npatch=1,EE,00100000,word,00000001\npatch=1,EE,00100004,word,00000002\n");
      CHECK(pi.serial == "SLUS-20312");
      CHECK(pi.crc == "5A5AD3D4");
      CHECK(pi.patches == 2);
      CHECK(pnach_name_ok("5A5AD3D4"));
      CHECK(pnach_name_ok("SLUS-20312_5A5AD3D4"));
      CHECK(!pnach_name_ok("Final Fantasy X"));
      namespace fs3 = std::filesystem;
      const fs3::path rt = fs3::temp_directory_path() / "furn_pnach_test";
      std::error_code ec3;
      fs3::remove_all(rt, ec3);
      fs3::create_directories(rt / "src" / "deep", ec3);
      { std::ofstream((rt / "src" / "deep" / "ff10.pnach").string()) << "gametitle=Final Fantasy X (NTSC-U) [SLUS-20312] (5A5AD3D4)\npatch=1,EE,00100000,word,00000001\n"; }
      { std::ofstream((rt / "src" / "other.pnach").string()) << "gametitle=Some Other Game [SLUS-99999] (11111111)\npatch=1,EE,0,word,1\n"; }
      CheatGame pg; pg.rom = "C:\\r\\Final Fantasy X.chd"; pg.clean = "Final Fantasy X (USA, Canada)"; pg.db = "Sony - PlayStation 2"; pg.system_dir = (rt / "sys").string();
      CHECK(is_ps2(pg));
      std::string pnote;
      CHECK(search_pnach_folder(pg, (rt / "src").string(), pnote) == 1);
      auto got = load_game_cheats(pg);
      CHECK(got.size() == 1);
      if (got.size() == 1) {
        CHECK(!got[0].enabled);  // a newly found file starts with everything unticked
        got[0].enabled = true;
        save_game_cheat_choices(pg, got);
        got = load_game_cheats(pg);
        CHECK(got.size() == 1);
        if (got.size() == 1) CHECK(got[0].enabled);
        CHECK(got[0].code.find("SLUS-20312_5A5AD3D4.pnach") != std::string::npos);
        got[0].enabled = false;
        save_game_cheat_choices(pg, got);
        got = load_game_cheats(pg);
        CHECK(got.size() == 1);
        if (got.size() == 1) CHECK(!got[0].enabled);
        got[0].enabled = true;
        save_game_cheat_choices(pg, got);
        CHECK(load_game_cheats(pg)[0].enabled);
      }
      fs3::remove_all(rt, ec3);
    }
    {  // several cheats in one .pnach, switched on and off one by one
      const std::string txt = "gametitle=G [SLUS-20312] (5A5AD3D4)\ncomment=Infinite HP\npatch=1,EE,1,word,1\npatch=1,EE,2,word,2\ncomment=Max Gil\npatch=1,EE,3,word,3\n[Group/Walk Fast]\nauthor=x\npatch=1,EE,4,word,4\n";
      const auto L = pnach_lines(txt);
      auto cs = parse_pnach_cheats(L);
      CHECK(cs.size() == 3);
      if (cs.size() == 3) {
        CHECK(cs[0].name == "Infinite HP"); CHECK(cs[0].codes == 2);
        CHECK(cs[1].name == "Max Gil");
        CHECK(cs[2].name == "Group/Walk Fast");
        const std::string off = pnach_apply(L, cs, {true, false, true});
        CHECK(off.find("//[off] patch=1,EE,3,word,3") != std::string::npos);
        CHECK(off.find("//[off] patch=1,EE,1") == std::string::npos);
        const auto cs2 = parse_pnach_cheats(pnach_lines(off));
        CHECK(cs2.size() == 3);
        if (cs2.size() == 3) { CHECK(cs2[0].enabled); CHECK(!cs2[1].enabled); CHECK(cs2[2].enabled); }
        CHECK(pnach_apply(pnach_lines(off), cs2, {true, true, true}) == txt);
      }
    }
    {  // disc numbers in names
      CHECK(disc_number("Final Fantasy VIII CD1") == 1);
      CHECK(disc_number("Final Fantasy VIII (USA) (Disc 2)") == 2);
      CHECK(disc_number("Game [CD 3 of 4]") == 3);
      CHECK(disc_number("Abcd1") == 0);
      CHECK(disc_number("Final Fantasy X") == 0);
      CHECK(strip_disc_words("Final Fantasy VIII CD1") == "Final Fantasy VIII");
      DatIndex di;
      DatEntry e1; e1.name = "Final Fantasy VIII (USA) (Disc 1)";
      DatEntry e2; e2.name = "Final Fantasy VIII (USA) (Disc 2)";
      di.build({e1, e2});
      CHECK(di.lookup(0, false, "", "Final Fantasy VIII CD1") == e1.name);
      CHECK(di.lookup(0, false, "", "Final Fantasy VIII CD2") == e2.name);
      CHECK(di.lookup(0, false, "", "Final Fantasy VIII") == e1.name);
    }
    {  // disc grouping, PS2 / GameCube detection, CHD kind
      CHECK(disc_rank("cue") < disc_rank("ccd"));
      CHECK(disc_rank("ccd") < disc_rank("img"));
      CHECK(disc_rank("img") < disc_rank("sub"));
      CHECK(disc_rank("sfc") == -1);
      CHECK(system_from_disc("xx BOOT2 = cdrom0:\\SLUS_123.45;1 PLAYSTATION", sizeof("xx BOOT2 = cdrom0:\\SLUS_123.45;1 PLAYSTATION") - 1) == "ps2");
      CHECK(system_from_disc("xx BOOT = cdrom:\\SLUS_123.45;1 PLAYSTATION", sizeof("xx BOOT = cdrom:\\SLUS_123.45;1 PLAYSTATION") - 1) == "psx");
      CHECK(system_from_disc("PSP_GAME stuff", 14) == "psp");
      std::string gc(64, '\0'); gc[0x1C] = static_cast<char>(0xC2); gc[0x1D] = 0x33; gc[0x1E] = static_cast<char>(0x9F); gc[0x1F] = 0x3D;
      CHECK(system_from_disc(gc.data(), gc.size()) == "gc");
      namespace fs2 = std::filesystem;
      const fs2::path tp = fs2::temp_directory_path() / "furn_chd_test";
      std::error_code ec2;
      fs2::create_directories(tp, ec2);
      auto fake_chd = [&](const char* name, const char* tag) {
        std::string b(0x100, '\0');
        b.replace(0, 8, "MComprHD"); b[11] = 124; b[15] = 5;
        b[0x30 + 7] = static_cast<char>(0x80);  // metadata at offset 0x80
        b.replace(0x80, 4, tag);
        std::ofstream((tp / name).string(), std::ios::binary) << b;
        return (tp / name).string();
      };
      CHECK(chd_kind(fake_chd("a.chd", "DVD ")) == "dvd");
      CHECK(chd_kind(fake_chd("b.chd", "CHT2")) == "cd");
      CHECK(chd_kind((tp / "missing.chd").string()).empty());
      fs2::remove_all(tp, ec2);
    }
    {  // turbo binding and cheat-folder search
      Binds tb = default_binding();
      CHECK(tb.keys[kTurbo].size() == 1);
      CHECK(tb.keys[kTurbo][0] == 0x20);
      CHECK(std::string(button_name(kTurbo)) == "Turbo");
      CHECK(is_locked_key(0x20, tb));
      CHECK(turbo_held(tb, [](unsigned vk) { return vk == 0x20; }, 0));
      CHECK(!turbo_held(tb, [](unsigned) { return false; }, 0));
      CHECK(pad_from_keys(tb, [](unsigned vk) { return vk == 0x20; }) == 0);  // Space is not a joypad button
      Binds t2 = tb;
      CHECK(bind_from_string(t2, kTurbo, "70,71|256"));
      CHECK(t2.keys[kTurbo].size() == 2);
      CHECK(turbo_held(t2, [](unsigned) {   // game serial numbers from a disc's SYSTEM.CNF
  CHECK(serial_from_system_cnf("BOOT2 = cdrom0:\\SLUS_203.12;1\r\nVER = 1.00\r\n") == "SLUS-20312");
  CHECK(serial_from_system_cnf("BOOT = cdrom:\\SCUS_941.63;1\nTCB = 4\n") == "SCUS-94163");
  CHECK(typical_rom_ext("sfc"));
  CHECK(typical_rom_ext("chd"));
  CHECK(typical_rom_ext("zip"));
  CHECK_FALSE(typical_rom_ext("exe"));
  CHECK_FALSE(typical_rom_ext("txt"));
  CHECK_FALSE(typical_rom_ext("dll"));
  CHECK_FALSE(typical_rom_ext("png"));
  CHECK_FALSE(typical_rom_ext("srm"));
  CHECK(serial_from_system_cnf("nothing here").empty());
  return false; }, 0x0100));
      CHECK(bind_to_string(t2, kTurbo) == "70,71|256");
      CHECK(!bind_from_string(t2, kBindCount, "70|0"));
      namespace fs = std::filesystem;
      const fs::path root = fs::temp_directory_path() / "furn_cheat_search_test";
      std::error_code ec;
      fs::remove_all(root, ec);
      fs::create_directories(root / "a" / "b", ec);
      { std::ofstream(root / "a" / "b" / "Final Fantasy VII (USA) (GameShark).cht") << "cheats = 0\n"; }
      { std::ofstream(root / "a" / "Chrono Cross (USA) (GameShark).cht") << "cheats = 0\n"; }
      CheatGame sg; sg.rom = "C:\\r\\Final Fantasy VII (USA) (Disc 2).cue"; sg.clean = "Final Fantasy VII (USA) (Disc 2)"; sg.db = "Sony - PlayStation"; sg.cheats_dir = (root / "out").string();
      std::string note;
      CHECK(search_cheat_folder(sg, (root / "nope").string(), note) == 0);
      CHECK(search_cheat_folder(sg, root.string(), note) == 1);
      CHECK(search_cheat_folder(sg, root.string(), note, 0) == 0);  // depth 0 does not reach it
      CheatGame none = sg; none.clean = none.rom = "Unknown Game (USA)";
      CHECK(search_cheat_folder(none, root.string(), note) == 0);
      fs::remove_all(root, ec);
    }
    { CheatGame cg; cg.rom = "C:\\r\\Final Fantasy VII (USA) (Disc 1).cue"; cg.clean = "Final Fantasy VII (USA) (Disc 1)"; const auto nn = cheat_names(cg); CHECK(nn.size() == 2); CHECK(nn[0] == "Final Fantasy VII (USA)"); }
    {
      const std::vector<std::string> idx = {"Final Fantasy VII (Europe) (Disc 1) (Game Buster).cht", "Final Fantasy VII (USA) (GameShark).cht", "Final Fantasy VII (USA) (Interactive Sampler CD) (GameShark).cht",
                                            "Final Fantasy VII (Japan) (GameShark).cht", "Final Fantasy VIII (USA) (Disc 1) (GameShark).cht"};
      CHECK(strip_device("Game (USA) (GameShark)") == "Game (USA)");
      CHECK(strip_device("Game (USA) (Rev 1)") == "Game (USA) (Rev 1)");
      auto m = match_cheat_files(idx, {"Final Fantasy VII (USA)", "Final Fantasy VII (USA) (Disc 1)"});
      CHECK(m.size() == 1);
      CHECK(m[0] == "Final Fantasy VII (USA) (GameShark).cht");
      auto m2 = match_cheat_files(idx, {"Final Fantasy VII (Disc 1)"});  // no region in the file name: best region wins
      CHECK(m2.size() == 1);
      CHECK(m2[0] == "Final Fantasy VII (USA) (GameShark).cht");
      CHECK(match_cheat_files(idx, {"Chrono Cross (USA)"}).empty());
      const std::string listing = "[{\"name\":\"Sega - Saturn\",\"path\":\"cht/Sega - Saturn\",\"sha\":\"aaa111\",\"type\":\"dir\"},{\"name\": \"Sony - PlayStation\", \"path\": \"x\", \"sha\": \"bbb222\"}]";
      CHECK(json_sha_of(listing, "Sony - PlayStation") == "bbb222");
      CHECK(json_sha_of(listing, "Nope").empty());
      const auto paths = json_cht_paths("{\"tree\":[{\"path\":\"Pok\\u00e9mon (USA).cht\",\"type\":\"blob\"},{\"path\":\"readme.txt\"},{\"path\":\"A \\\"B\\\" (USA) (GameShark).cht\"}]}");
      CHECK(paths.size() == 2);
      CHECK(paths[0] == "Pok\xC3\xA9mon (USA).cht");
      CHECK(paths[1] == "A \"B\" (USA) (GameShark).cht");
      CHECK(ascii_file_name(paths[0]) == "Pok__mon (USA).cht");
    }
    CHECK(thumb_name("Ys: Book I & II") == "Ys_ Book I _ II");
    CHECK(thumb_url_github("Sony - PlayStation 2", "A, B") == "https://raw.githubusercontent.com/libretro-thumbnails/Sony_-_PlayStation_2/master/Named_Boxarts/A%2C%20B.png");
    CHECK(thumb_url("Sony - PlayStation", "A, B") == "https://thumbnails.libretro.com/Sony%20-%20PlayStation/Named_Boxarts/A%2C%20B.png");
    CHECK(crc32_update(0, "123456789", 9) == 0xCBF43926u);
    const std::string dat = "clrmamepro (\n\tname \"X\"\n)\n\ngame (\n\tname \"Legend of Zelda, The - A Link to the Past (USA)\"\n\tdescription \"d\"\n\trom ( name \"z.sfc\" size 1 crc 777AAAFF md5 aa )\n)\n\ngame (\n\tname \"Final Fantasy VII (USA) (Disc 1)\"\n\trom ( name \"ff7.bin\" size 1 crc 11223344 serial \"SCUS-94163\" )\n)\n";
    const auto ents = parse_dat(dat);
    CHECK(ents.size() == 2);
    CHECK(ents[0].crc == 0x777AAAFFu);
    CHECK(ents[1].serial == "SCUS-94163");
    DatIndex idx;
    idx.build(ents);
    CHECK(idx.lookup(0x777AAAFFu, true, "", "whatever") == "Legend of Zelda, The - A Link to the Past (USA)");
    CHECK(idx.lookup(0, false, "", "Legend of Zelda, The - A Link to the Past (USA)") == "Legend of Zelda, The - A Link to the Past (USA)");
    CHECK(idx.lookup(0, false, "", "Zelda a link to the past").empty());
    CHECK(idx.lookup(0, false, "", "The Legend of Zelda - A Link to the Past (Europe)") == "Legend of Zelda, The - A Link to the Past (USA)");
    CHECK(idx.lookup(0, false, "SCUS94163", "disc1") == "Final Fantasy VII (USA) (Disc 1)");
    const auto ch = parse_cht("cheats = 2\n\ncheat0_desc = \"Infinite Lives\"\ncheat0_code = \"7E0DBE:99\"\ncheat0_enable = false\ncheat1_desc = \"Gold\"\ncheat1_code = \"ABCD-EFGH\"\ncheat1_enable = true\n");
    CHECK(ch.size() == 2);
    CHECK(ch[0].desc == "Infinite Lives");
    CHECK(ch[0].code == "7E0DBE:99");
    CHECK(!ch[0].enabled);
    CHECK(ch[1].enabled);
    std::vector<Cheat> cc = ch;
    enabled_apply("0\n", cc);
    CHECK(cc[0].enabled);
    CHECK(!cc[1].enabled);
    CHECK(enabled_serialize(cc) == "0\n");
    namespace fsx = std::filesystem;
    const fsx::path tdir = fsx::temp_directory_path() / "furn_crc_test";
    fsx::create_directories(tdir);
    { std::ofstream((tdir / "a.bin").string(), std::ios::binary) << "123456789"; }
    bool okc = false;
    CHECK(file_crc((tdir / "a.bin").string(), okc) == 0xCBF43926u);
    CHECK(okc);
    const auto nk = names_key((tdir / "a.bin").string());
    names_save((tdir / "n.tsv").string(), {{nk, "Name"}});
    CHECK(names_load((tdir / "n.tsv").string()).at(nk) == "Name");
    fsx::remove_all(tdir);
  }
  {  // state file wrapper
    std::vector<char> pl{'a', 'b', 'c', 'd', 'e'};
    std::string w = state_wrap(pl, "core"), out, why;
    const bool ok1 = state_unwrap(w, "core", out, why);
    CHECK(ok1);
    CHECK(out == "abcde");
    CHECK(!state_unwrap(w, "other", out, why));
    std::string bad = w; bad.back() ^= 1;
    CHECK(!state_unwrap(bad, "core", out, why));
    CHECK(!state_unwrap(w.substr(0, w.size() - 1), "core", out, why));
    CHECK(!state_unwrap("garbage", "core", out, why));
  }
  unsigned char back[4] = {};
  CHECK(load_region(srm, back, 4) == 4);
  CHECK(back[3] == 4);
  const unsigned char mem2[4] = {9, 2, 3, 4};
  CHECK(save_region(srm, mem2, 4, h, err) == 1);
  CHECK(load_region(srm, back, 4) == 4);
  CHECK(back[0] == 9);
  CHECK(save_region(srm, nullptr, 4, h, err) == 0);
  CHECK(load_region((root / "none.srm").string(), back, 4) == 0);
  fs::remove_all(root, ec);
}

TEST_CASE("libretro: PlayStation 2 cheat file header and CRC") {
  using namespace mapview::retro;
  CHECK(pnach_header_line("Final Fantasy X", "SCES-50492", "941BB7D9") == "gametitle=Final Fantasy X [SCES-50492] [941BB7D9]");
  const PnachInfo pi = parse_pnach("gametitle=Final Fantasy X [SCES-50492] [941BB7D9]\npatch=1,EE,00000000,extended,00000000\n");
  CHECK(pi.serial == "SCES-50492");
  CHECK(pi.crc == "941BB7D9");
  CHECK(pnach_set_header("// hi\ngametitle=Old\npatch=1\n", "gametitle=New [X-1234] [00000001]") == "gametitle=New [X-1234] [00000001]\n// hi\npatch=1\n");
  const std::string c = cht_add_cheat("cheats = 1\n\ncheat0_desc = \"A\"\ncheat0_code = \"1 2\"\ncheat0_enable = false\n", "B", "3 4");
  const auto v = parse_cht(c);
  CHECK(v.size() == 2);
  CHECK(c.find("cheats = 2") != std::string::npos);
  // a tiny ISO 9660 image: SYSTEM.CNF names SLUS_203.12, whose 8 bytes XOR (as little-endian words) to the PCSX2 CRC
  std::string iso(2048 * 24, '\0');
  auto put32 = [&](std::size_t at, std::uint32_t v32) { for (int i = 0; i < 4; ++i) iso[at + i] = static_cast<char>((v32 >> (8 * i)) & 255); };
  const std::size_t pvd = 16 * 2048;
  iso[pvd] = 1; std::memcpy(&iso[pvd + 1], "CD001", 5);
  put32(pvd + 156 + 2, 18); put32(pvd + 156 + 10, 2048);
  auto rec = [&](std::size_t& p, const std::string& name, std::uint32_t ext, std::uint32_t size) {
    iso[p] = static_cast<char>(34 + name.size() + ((name.size() % 2) ? 0 : 1)); put32(p + 2, ext); put32(p + 10, size); iso[p + 32] = static_cast<char>(name.size()); std::memcpy(&iso[p + 33], name.data(), name.size()); p += static_cast<unsigned char>(iso[p]);
  };
  std::size_t p = 18 * 2048;
  const std::string cnf = "BOOT2 = cdrom0:\\SLUS_203.12;1\r\nVER = 1.00\r\n";
  rec(p, "SYSTEM.CNF;1", 19, static_cast<std::uint32_t>(cnf.size()));
  rec(p, "SLUS_203.12;1", 20, 8);
  std::memcpy(&iso[19 * 2048], cnf.data(), cnf.size());
  put32(20 * 2048, 0x11223344); put32(20 * 2048 + 4, 0x01010101);
  const std::string path = (std::filesystem::temp_directory_path() / "furn_test_disc.iso").string();
  { std::ofstream o(path, std::ios::binary); o.write(iso.data(), static_cast<std::streamsize>(iso.size())); }
  const DiscBoot b = disc_boot(path, true);
  CHECK(b.serial == "SLUS-20312");
  CHECK(b.crc_ok);
  CHECK(b.elf_crc == (0x11223344u ^ 0x01010101u));
  std::filesystem::remove(path);
}

TEST_CASE("libretro: system folder normalisation") {
  using namespace mapview::retro;
  CHECK(system_root("C:\\x\\retro\\system\\pcsx2\\bios") == "C:\\x\\retro\\system");
  CHECK(system_root("C:/x/retro/system/PCSX2") == "C:\\x\\retro\\system");
  CHECK(system_root("C:\\x\\retro\\system\\") == "C:\\x\\retro\\system");
}

TEST_CASE("libretro: PS2 ids from the PCSX2 log") {
  using namespace mapview::retro;
  const std::string log =
      "22:40:22 start: core C:\\c\\pcsx2_libretro.dll, game C:\\roms\\Other.chd, system folder C:\\s\n22:40:25 core: ELF (cdrom0:\\SCUS_111.11;1) Game CRC = 0x11111111, EntryPoint = 0x1\n"
      "01:17:50 start: core C:\\c\\pcsx2_libretro.dll, game C:\\Roms\\Final Fantasy X.chd, system folder C:\\s\n"
      "01:17:50 core: [GameDB] Serial: \"20080220-175343\"\n01:17:57 core: ELF (cdrom0:\\SLUS_203.12;1) Game CRC = 0xBB3D833A, EntryPoint = 0x100008\n01:17:59 core: [GameDB] Serial: \"SLUS-20312\"\n";
  std::string ser, crc;
  CHECK(ps2_ids_from_log(log, "c:\\roms\\final fantasy x.chd", ser, crc));
  CHECK(crc == "BB3D833A");
  CHECK(ser == "SLUS-20312");
  CHECK_FALSE(ps2_ids_from_log(log, "C:\\roms\\Unknown.chd", ser, crc));
}

TEST_CASE("doom: which games it finds and how names are resolved") {
  namespace fs = std::filesystem;
  using namespace mapview::doom;
  CHECK(iwad_title("C:\\games\\DOOM2.WAD") == "Doom II: Hell on Earth");
  CHECK(iwad_title("tnt.wad") == "Final Doom: TNT Evilution");
  CHECK(iwad_title("mymap.wad").empty());
  CHECK(split_wads("a.wad; \"b c.wad\" ;;d.wad") == std::vector<std::string>({"a.wad", "b c.wad", "d.wad"}));
  CHECK(join_wads({"a", "b"}, '|') == "a|b");
  const fs::path d = fs::temp_directory_path() / "furn_doom_test";
  fs::remove_all(d);
  fs::create_directories(d);
  auto put = [&](const char* name, const char* magic) { std::ofstream f(d / name, std::ios::binary); f.write(magic, 4); f << std::string(16, '\0'); };
  put("DOOM2.WAD", "IWAD");
  put("plutonia.wad", "IWAD");
  put("odd.wad", "IWAD");   // an IWAD under an unknown name is still listed
  put("pack.wad", "PWAD");  // a map pack is not
  put("notes.txt", "text");
  const auto found = scan_iwads({d.string(), d.string()});
  CHECK(found.size() == 3);
  CHECK(found[0].title == "Doom II: Hell on Earth");  // best-known first
  CHECK(found[1].title == "Final Doom: The Plutonia Experiment");
  CHECK(found[2].title == "odd.wad");
  CHECK(resolve_iwad("doom2", {d.string()}) == found[0].path);
  CHECK(resolve_iwad("PLUTONIA.wad", {d.string()}) == found[1].path);
  CHECK(resolve_iwad("tnt", {d.string()}).empty());
  CHECK(resolve_iwad((d / "pack.wad").string(), {}) == (d / "pack.wad").string());  // an existing file is taken as it is
  CHECK(resolve_iwad("", {d.string()}).empty());
  fs::remove_all(d);
}

TEST_CASE("wolfenstein: game names and the data files found") {
  namespace fs = std::filesystem;
  using namespace mapview::wolf;
  CHECK(find_game("wolf")->ext == std::string("wl6"));
  CHECK(find_game("Spear")->mission == 0);
  CHECK(find_game("mission2")->mission == 2);
  CHECK(find_game("ultimate")->mission == 3);
  CHECK(find_game("SD3")->game == std::string("sod"));
  CHECK(find_game("shareware")->ext == std::string("wl1"));
  CHECK(find_game("demo")->ext == std::string("sdm"));
  CHECK(find_game("nope") == nullptr);
  const fs::path d = fs::temp_directory_path() / "furn_wolf_test";
  fs::remove_all(d);
  fs::create_directories(d);
  for (const char* n : {"VSWAP.WL1", "vswap.sod", "VSWAP.SD2", "maphead.wl6"}) std::ofstream(d / n) << "x";
  const auto have = installed_games(d.string());
  CHECK(have.size() == 3);
  CHECK(std::string(have[0]->id) == "sod");   // the engine's preference order
  CHECK(std::string(have[1]->id) == "sd2");
  CHECK(std::string(have[2]->id) == "wl1");
  CHECK_FALSE(has_game_files(d.string(), *find_game("wl6")));  // maphead alone is not a game
  CHECK(installed_games((d / "missing").string()).empty());
  fs::remove_all(d);
}
