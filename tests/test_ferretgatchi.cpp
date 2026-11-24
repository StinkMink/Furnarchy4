#include <fstream>
#include <sstream>

#include "gatchi_logic.hpp"
#include "gatchi_pack.hpp"
#include "doctest.h"

using namespace gatchi;

TEST_CASE("gatchi: base64 and svg parsing") {
  CHECK(b64decode("aGVsbG8=") == std::vector<unsigned char>{'h', 'e', 'l', 'l', 'o'});
  CHECK(b64decode("aGV sbG8\n=") == std::vector<unsigned char>{'h', 'e', 'l', 'l', 'o'});
  const std::string svg =
      "<?xml version=\"1.0\"?><svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" width=\"20\" height=\"10\" viewBox=\"0 0 20 10\">"
      "<title>x</title><image x=\"1\" y=\"2\" width=\"18\" height=\"8\" xlink:href=\"data:image/png;base64,aGVsbG8=\"/>"
      "<image width=\"5\" height=\"5\" x=\"0\" y=\"0\" href='data:image/png;base64,aGk='/>"
      "<image href=\"http://example.com/a.png\"/></svg>";
  const auto p = parse_svg(svg);
  REQUIRE(p);
  CHECK(p->w == 20);
  CHECK(p->vh == 10);
  REQUIRE(p->images.size() == 2);  // the web image is ignored
  CHECK(p->images[0].x == 1);
  CHECK(p->images[0].w == 18);
  CHECK(p->images[0].mime == "image/png");
  CHECK(p->images[0].data.size() == 5);
  CHECK(p->images[1].data.size() == 2);
  CHECK_FALSE(parse_svg("not an svg"));
}

#ifdef FURN_GATCHI_ART_DIR
TEST_CASE("gatchi: the shipped art container decodes") {
  std::ifstream in(std::string(FURN_GATCHI_ART_DIR) + "/ferretgatchi.fga", std::ios::binary);
  REQUIRE(in.good());
  std::ostringstream ss;
  ss << in.rdbuf();
  std::map<std::string, std::string> m;
  REQUIRE(fga_read(ss.str(), m));
  for (const char* f : {"main window", "poop", "tamagotchi_sprite_sheet", "tamagotchi2_sprite_sheet", "tamagotchi3_rasterized", "tamagotchi4_rasterized",
                        "bunny_rasterized", "bunny2_rasterized", "bunny3_rasterized", "playing_and_sleeping_rasterized_fixed"}) {
    REQUIRE_MESSAGE(m.count(f) == 1, f);
    CHECK(m[f].size() > 8);
    CHECK(m[f][1] == 'P');  // PNG signature
  }
  std::string bad = ss.str(); bad[100] ^= 1;
  CHECK_FALSE(fga_read(bad, m));
}
#endif

TEST_CASE("gatchi: buttons and screen") {
  CHECK(button_at(393, 1066) == 0);
  CHECK(button_at(593, 1074) == 1);
  CHECK(button_at(794, 1061) == 2);
  CHECK(button_at(600, 600) == -1);
  CHECK(in_screen(600, 600));
  CHECK_FALSE(in_screen(100, 100));
}

TEST_CASE("gatchi: every clip uses real cells and the rows that exist") {
  for (Species sp : {Species::Ferret, Species::Bunny}) {
    for (int c = 0; c < kClipCount; ++c) {
      const ClipDef& d = clip_def(sp, static_cast<Clip>(c));
      CHECK_MESSAGE(!d.f.empty(), "clip " << c << " of species " << static_cast<int>(sp));
      for (const Frame& f : d.f) {
        CHECK(f.sheet >= 0);
        CHECK(f.sheet < kDuoSheet);
        CHECK((sp == Species::Ferret ? f.sheet <= 3 : f.sheet >= 4));
        CHECK(f.row >= 0);
        CHECK(f.row < 6);
        CHECK(f.col >= 0);
        CHECK(f.col < 8);
        CHECK(f.ms > 0);
      }
      if (d.spawn >= 0) CHECK(d.spawn < static_cast<int>(d.f.size()));
    }
  }
  // the sheets' known gaps and the left-facing frame are never used
  for (Species sp : {Species::Ferret, Species::Bunny})
    for (int c = 0; c < kClipCount; ++c)
      for (const Frame& f : clip_def(sp, static_cast<Clip>(c)).f)
        CHECK_FALSE((f.sheet == 1 && f.row == 5 && f.col == 7));  // faces left
  for (int k = 1; k < 7; ++k) {
    const DuoDef& d = duo_def(static_cast<DuoKind>(k));
    CHECK(!d.f.empty());
    for (const Frame& f : d.f) {
      CHECK(f.sheet == kDuoSheet);
      CHECK_FALSE((f.row == 3 && (f.col == 4 || f.col == 6 || f.col == 7)));  // empty cells
      CHECK_FALSE((f.row == 0 && (f.col == 2 || f.col == 4 || f.col == 5)));   // only one of the pair
    }
  }
}

TEST_CASE("gatchi: an egg hatches after two to ten minutes, and only while time is played") {
  Rng rng(7);
  for (int i = 0; i < 50; ++i) {
    Pet p;
    spawn(p, i % 2 ? Species::Bunny : Species::Ferret, rng);
    CHECK(p.hatch_s >= kHatchMin);
    CHECK(p.hatch_s <= kHatchMax);
    CHECK(p.stage == Stage::Egg);
  }
  Pet p;
  spawn(p, Species::Ferret, rng);
  const double need = p.hatch_s;
  Events ev;
  advance(p, need - 1, rng, ev);
  CHECK(p.stage == Stage::Egg);
  CHECK_FALSE(ev.hatching);
  advance(p, 2, rng, ev);
  CHECK(p.stage == Stage::Hatching);
  CHECK(ev.hatching);
}

TEST_CASE("gatchi: needs fall, and neglect never kills") {
  Rng rng(3);
  Pet p;
  spawn(p, Species::Ferret, rng);
  p.stage = Stage::Alive;
  Events ev;
  for (int i = 0; i < 20000; ++i) advance(p, 10, rng, ev);  // ~55 hours of neglect
  CHECK(p.fullness >= 0);
  CHECK(p.happiness >= 0);
  CHECK(p.clean >= 0);
  CHECK(p.alive());
  CHECK(p.sick);
  CHECK(p.age_s > 100000);
}

TEST_CASE("gatchi: bunnies get hungrier and poop far more than ferrets") {
  auto droppings_over = [](Species sp) {
    Rng rng(11);
    Pet p;
    spawn(p, sp, rng);
    p.stage = Stage::Alive;
    int n = 0;
    Events ev;
    for (int i = 0; i < 3 * 3600 / 5; ++i) {  // three hours, feeding whenever it can eat
      if (p.fullness < 60 && do_verb(p, Verb::Feed, rng) == Res::Ok) {}
      p.energy = 90;  // keep awake
      advance(p, 5, rng, ev);
      if (p.want_poop) { drop(p, 0.5, rng); ++n; p.droppings.clear(); p.clean = 100; }
    }
    return n;
  };
  const int f = droppings_over(Species::Ferret), b = droppings_over(Species::Bunny);
  CHECK(f >= 1);
  CHECK(b >= 2 * f);
  CHECK(params(Species::Bunny).dig_min == 360);
  CHECK(params(Species::Bunny).dig_max == 1080);
  // a bunny that has never been fed still goes every 6 to 18 minutes; a ferret that hasn't eaten does not
  Rng rng(21);
  Pet bun, fer;
  spawn(bun, Species::Bunny, rng);
  spawn(fer, Species::Ferret, rng);
  bun.stage = fer.stage = Stage::Alive;
  Events ev;
  std::vector<double> gaps;
  double t = 0, last = 0;
  for (int i = 0; i < 4 * 3600; ++i) {  // four hours, one-second steps, never fed, kept awake
    bun.energy = fer.energy = 90;
    bun.fullness = fer.fullness = 50;
    advance(bun, 1, rng, ev);
    advance(fer, 1, rng, ev);
    t += 1;
    if (bun.want_poop) { gaps.push_back(t - last); last = t; drop(bun, 0.5, rng); bun.droppings.clear(); }
    CHECK_FALSE(fer.want_poop);
  }
  REQUIRE(gaps.size() >= 15);
  for (double g : gaps) { CHECK(g >= 359); CHECK(g <= 1082); }
}

TEST_CASE("gatchi: the care commands") {
  Rng rng(5);
  Pet p;
  spawn(p, Species::Bunny, rng);
  CHECK(do_verb(p, Verb::Feed, rng) == Res::Egg);  // still an egg
  p.stage = Stage::Alive;
  p.fullness = 40;
  CHECK(do_verb(p, Verb::Feed, rng) == Res::Ok);
  CHECK(p.fullness == doctest::Approx(70));
  CHECK(p.digest_s == -1);  // a bunny's schedule doesn't depend on meals
  Pet fe;
  spawn(fe, Species::Ferret, rng);
  fe.stage = Stage::Alive;
  fe.fullness = 40;
  CHECK(do_verb(fe, Verb::Feed, rng) == Res::Ok);
  CHECK(fe.digest_s >= params(Species::Ferret).dig_min);  // a ferret's depends on its meals
  CHECK(fe.digest_s <= params(Species::Ferret).dig_max);
  p.fullness = 97;
  CHECK(do_verb(p, Verb::Feed, rng) == Res::Full);
  p.fullness = 10;
  CHECK(do_verb(p, Verb::Play, rng) == Res::Hungry);
  p.fullness = 80;
  p.happiness = 50;
  CHECK(do_verb(p, Verb::Play, rng) == Res::Ok);
  CHECK(p.happiness == doctest::Approx(65));
  p.happiness = 50;
  CHECK(do_verb(p, Verb::Pet, rng) == Res::Ok);
  CHECK(p.happiness == doctest::Approx(56));
  // droppings, @clean
  p.droppings = {0.3, 0.7};
  p.clean = 50;
  CHECK(do_verb(p, Verb::Clean, rng) == Res::Ok);
  CHECK(p.droppings.empty());
  CHECK(p.clean == doctest::Approx(90));
  p.clean = 100;
  CHECK(do_verb(p, Verb::Clean, rng) == Res::AlreadyClean);
  // @bath
  p.clean = 30;
  CHECK(do_verb(p, Verb::Bath, rng) == Res::Ok);
  CHECK(p.clean == doctest::Approx(100));
  CHECK(do_verb(p, Verb::Bath, rng) == Res::AlreadyClean);
  // @heal
  CHECK(do_verb(p, Verb::Heal, rng) == Res::Healthy);
  p.sick = true;
  CHECK(do_verb(p, Verb::Play, rng) == Res::Sick);
  CHECK(do_verb(p, Verb::Heal, rng) == Res::Ok);
  CHECK_FALSE(p.sick);
  // @sleep
  CHECK(do_verb(p, Verb::Sleep, rng) == Res::Ok);
  CHECK(p.asleep);
  CHECK(do_verb(p, Verb::Feed, rng) == Res::Asleep);
  CHECK(do_verb(p, Verb::Sleep, rng) == Res::Nothing);
  CHECK(do_verb(p, Verb::Wake, rng) == Res::Ok);
  CHECK_FALSE(p.asleep);
  CHECK(do_verb(p, Verb::Wake, rng) == Res::Awake);
}

TEST_CASE("gatchi: sleeping restores energy and a tired pet drops off by itself") {
  Rng rng(9);
  Pet p;
  spawn(p, Species::Ferret, rng);
  p.stage = Stage::Alive;
  Events ev;
  p.energy = 12.5;
  p.fullness = p.happiness = 100;
  bool slept = false, woke = false;
  for (int i = 0; i < 4000 && !woke; ++i) {
    Events e;
    advance(p, 2, rng, e);
    p.fullness = p.happiness = 100;
    slept |= e.fell_asleep;
    woke |= e.woke;
  }
  CHECK(slept);
  CHECK(woke);
  CHECK(p.energy >= 95);
  CHECK_FALSE(p.asleep);
}

TEST_CASE("gatchi: status text") {
  CHECK(std::string(hunger_word(95)) == "Full");
  CHECK(std::string(hunger_word(5)) == "Starving");
  CHECK(std::string(tired_word(90)) == "Rested");
  CHECK(std::string(tired_word(5)) == "Exhausted");
  CHECK(age_text(30) == "0m");
  CHECK(age_text(3600 * 5 + 120) == "5h 2m");
  CHECK(age_text(86400 * 2 + 3600 * 3 + 60 * 4) == "2d 3h 4m");
}

TEST_CASE("gatchi: a pet's animation keeps playing, walks, and leaves droppings at the tail") {
  World w;
  REQUIRE(w.hatch_new(Species::Ferret));
  CHECK_FALSE(w.hatch_new(Species::Ferret));  // only one of each
  CHECK(w.pet[0].stage == Stage::Egg);
  w.pet[0].hatch_s = 1;
  w.sim(2);  // hatching
  CHECK(w.pet[0].stage == Stage::Hatching);
  bool hatched = false;
  for (int i = 0; i < 400 && !hatched; ++i) hatched = w.step(50).hatched[0];
  CHECK(hatched);
  CHECK(w.pet[0].stage == Stage::Alive);
  // let it live for a while: it must always be on a valid frame and inside the screen
  for (int i = 0; i < 20000; ++i) {
    w.step(40);
    const Frame& f = anim_frame(w.anim[0], Species::Ferret);
    REQUIRE(f.sheet >= 0);
    REQUIRE(f.sheet <= 3);
    REQUIRE(w.anim[0].x >= kXMin - 1e-9);
    REQUIRE(w.anim[0].x <= kXMax + 1e-9);
    if (i % 500 == 0) { w.pet[0].energy = 90; w.pet[0].fullness = 80; w.pet[0].happiness = 80; }
  }
  // a dropping
  w.pet[0].asleep = false;
  w.pet[0].want_poop = true;
  const auto before = w.pet[0].droppings.size();
  for (int i = 0; i < 400 && w.pet[0].droppings.size() == before; ++i) w.step(50);
  CHECK(w.pet[0].droppings.size() == before + 1);
  CHECK_FALSE(w.pet[0].want_poop);
  w.act(Verb::Clean, -1);
  CHECK(w.pet[0].droppings.empty());
}

TEST_CASE("gatchi: both animals live together and meet up") {
  World w;
  w.hatch_new(Species::Ferret);
  w.hatch_new(Species::Bunny);
  CHECK_FALSE(w.hatch_new(Species::Bunny));
  for (auto& p : w.pet) { p.stage = Stage::Alive; p.happiness = 90; p.fullness = 70; p.energy = 90; }
  for (int i = 0; i < 2; ++i) anim_start(w.anim[i], Clip::Idle, w.pet[i], w.rng, 1);
  CHECK(w.act(Verb::Play, -1).find("play together") != std::string::npos);
  CHECK(w.duo.kind != DuoKind::None);
  bool playing = false;
  for (int i = 0; i < 2000 && w.duo.kind != DuoKind::None; ++i) {
    w.step(50);
    playing |= w.duo.playing;
    if (w.duo.playing) { CHECK(w.anim[0].hidden); CHECK(w.anim[1].hidden); }
  }
  CHECK(playing);
  CHECK(w.duo.kind == DuoKind::None);  // it ends and they carry on
  CHECK_FALSE(w.anim[0].hidden);
  // both asleep -> they snooze together, and waking one ends it
  w.act(Verb::Sleep, -1);
  for (int i = 0; i < 60; ++i) w.step(50);
  CHECK(w.duo.kind == DuoKind::Snooze);
  CHECK(w.duo.playing);
  for (int i = 0; i < 4000; ++i) w.step(50);  // loops, still asleep (energy is only restored by sim())
  CHECK(w.duo.kind == DuoKind::Snooze);
  w.act(Verb::Wake, 0);
  w.step(50);
  CHECK(w.duo.kind == DuoKind::None);
}

TEST_CASE("gatchi: commands name one pet or both") {
  World w;
  CHECK(w.act(Verb::Feed, -1).find("@ferret") != std::string::npos);  // none yet
  w.hatch_new(Species::Bunny);
  CHECK(w.act(Verb::Feed, 0).find("@ferret") != std::string::npos);
  CHECK(w.act(Verb::Feed, -1).find("egg") != std::string::npos);
  CHECK(w.release(Species::Bunny));
  CHECK_FALSE(w.pet[1].present());
  CHECK_FALSE(w.release(Species::Bunny));
}

TEST_CASE("gatchi: state is saved and restored, nothing catches up") {
  World w;
  w.hatch_new(Species::Ferret);
  w.hatch_new(Species::Bunny);
  w.pet[0].stage = Stage::Alive;
  w.pet[0].name = "Pip";
  w.pet[0].fullness = 41.5;
  w.pet[0].happiness = 12;
  w.pet[0].age_s = 5000;
  w.pet[0].droppings = {0.25, 0.6};
  w.pet[0].sick = true;
  w.pet[1].hatch_s = 77;
  w.win_x = 120; w.win_y = 80; w.win_w = 420; w.screen_bg = false;
  const std::string s = serialize(w);
  const World r = parse_state(s);
  CHECK(r.pet[0].alive());
  CHECK(r.pet[0].name == "Pip");
  CHECK(r.pet[0].fullness == doctest::Approx(41.5));
  CHECK(r.pet[0].happiness == doctest::Approx(12));
  CHECK(r.pet[0].age_s == doctest::Approx(5000));
  CHECK(r.pet[0].droppings.size() == 2);
  CHECK(r.pet[0].sick);
  CHECK(r.pet[1].stage == Stage::Egg);
  CHECK(r.pet[1].hatch_s == doctest::Approx(77));
  CHECK(r.win_x == 120);
  CHECK(r.win_w == 420);
  CHECK_FALSE(r.screen_bg);
  CHECK(parse_state("").screen_bg);  // the green backdrop is the default
  CHECK(serialize(r) == s);
  // junk is tolerated and clamped
  const World j = parse_state("ferret.stage=9\nbunny.stage=3\nbunny.fullness=500\nbunny.name=<b>x</b>\nwin_w=99999\nnonsense\n=\nferret.zzz=1\n");
  CHECK_FALSE(j.pet[0].present());
  CHECK(j.pet[1].fullness == 100);
  CHECK(j.pet[1].name == "bx/b");
  CHECK(j.win_w == 1600);
  CHECK_FALSE(parse_state("").any());
}

TEST_CASE("gatchi: pet names are cleaned") {
  CHECK(clean_name("  Fido  ") == "Fido");
  CHECK(clean_name("a<b>c") == "abc");
  CHECK(clean_name("12345678901234567890").size() == 16);
}
