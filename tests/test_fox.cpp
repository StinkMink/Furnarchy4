#include "furn/character.hpp"
#include <string>

#include "furn/character.hpp"
#include "doctest.h"
#include "furn/fox.hpp"

namespace {
const std::uint8_t kTinyFox[] = {93,0,0,1,0,101,0,0,0,0,0,0,0,0,0,104,145,127,195,121,49,68,180,241,173,28,53,109,50,195,101,100,198,193,59,129,22,252,21,53,84,114,119,219,125,218,208,247,169,89,224,162,248,252,249,72,218,193,240,85,60,8,153,224,23,184,171,229,186,176,195,180,108,142,46,57,117,159,78,149,238,43,45,44,111,36,255,253,104,16,0,93,0,0,1,0,24,0,0,0,0,0,0,0,0,127,175,253,224,7,245,246,31,15,79,39,101,18,16,20,51,104,196,158,107,207,41,93,192,184,255,254,85,208,0,0,0,0,91,0,0,0,101,70,79,88,53,46,49,46,49};
const std::uint8_t kLz[] = {93,0,0,1,0,148,2,0,0,0,0,0,0,0,52,25,73,238,141,233,86,12,96,1,196,55,149,125,57,252,209,132,145,217,170,207,85,190,217,2,203,255,255,231,62,128,0};
}  // namespace

TEST_CASE("lzma decoder reads an alone stream") {
  std::vector<std::uint8_t> out;
  REQUIRE(furn::fox::lzma_alone(kLz, sizeof kLz, out));
  std::string want;
  for (int i = 0; i < 20; ++i) want += "hello hello hello hello furcadia ";
  CHECK(std::string(out.begin(), out.end()) == want);
  CHECK_FALSE(furn::fox::lzma_alone(kLz, 20, out));  // truncated
}

TEST_CASE("fox5 index and frame decode") {
  auto f = furn::fox::Fox5::from_bytes(std::vector<std::uint8_t>(kTinyFox, kTinyFox + sizeof kTinyFox));
  REQUIRE(f);
  CHECK(f->frame_count() == 1);
  CHECK(f->width(0) == 3);
  CHECK(f->height(0) == 2);
  const auto fr = f->frame(0);
  REQUIRE(fr);
  CHECK(fr->pixels.size() == 24);
  CHECK(fr->pixels[1] == 192);
  CHECK(fr->pixels[8 + 3] == 1);
  REQUIRE(f->names().size() == 2);
  CHECK(f->names()[0] == "Default Rodent");
  CHECK(f->names()[1] == "Default Rodent - Classic Wings");
  CHECK_FALSE(furn::fox::Fox5::from_bytes(std::vector<std::uint8_t>(40, 0)));
}

namespace {
const std::uint8_t kAvatarFox[] = {93,0,0,1,0,178,0,0,0,0,0,0,0,0,0,108,190,109,16,33,90,174,137,179,205,163,78,1,226,118,18,165,224,16,172,32,137,189,92,148,154,41,61,167,41,174,98,168,164,199,247,129,4,151,103,100,57,104,212,119,184,9,121,108,117,205,130,101,4,12,162,64,79,111,25,214,209,42,254,119,13,59,84,136,130,80,203,47,126,26,157,223,25,17,25,123,191,90,153,217,155,6,235,15,192,1,225,191,122,27,138,206,143,245,20,188,36,167,153,232,223,2,5,107,132,33,54,152,129,182,255,247,185,35,0,93,0,0,1,0,8,0,0,0,0,0,0,0,0,127,130,125,209,8,117,102,230,36,235,55,72,255,255,79,200,0,0,0,0,0,135,0,0,0,178,70,79,88,53,46,49,46,49};
}  // namespace

TEST_CASE("fox5 pose data: parts, layers and offsets") {
  auto f = furn::fox::Fox5::from_bytes(std::vector<std::uint8_t>(kAvatarFox, kAvatarFox + sizeof kAvatarFox));
  REQUIRE(f);
  REQUIRE(f->avatars().size() == 1);
  const auto& av = f->avatars()[0];
  CHECK(av.name == "Default Test");
  REQUIRE(av.poses.size() == 2);
  CHECK(av.poses[0].kind == 11);
  CHECK(av.poses[0].dir == 3);
  CHECK(av.poses[0].state == 18);
  REQUIRE(av.poses[0].parts.size() == 2);
  CHECK(av.poses[0].parts[0].x == 5);
  CHECK(av.poses[0].parts[0].y == 7);
  REQUIRE(av.poses[0].parts[0].layers.size() == 2);
  CHECK(av.poses[0].parts[0].layers[0].frame == 0);  // 'c' numbers are one-based
  CHECK(av.poses[0].parts[0].layers[1].type == 0x50);
  CHECK(av.poses[0].parts[0].layers[1].dx == 3);
  CHECK(av.poses[0].parts[0].layers[1].dy == 23);
  CHECK(av.poses[0].parts[1].x == -2);
  CHECK(av.poses[1].dir == 1);
}

#include "furn/furc_art.hpp"
TEST_CASE("art: a missing Dynamic Avatars folder lists nothing and breaks nothing") {
  furn::art::Library lib("/nonexistent-furcadia");
  lib.set_dynamic_dir("/nonexistent-dynamic-avatars");
  CHECK(lib.dynamic_count() == 0);
  CHECK(lib.digos(0).size() == 1);  // just "(None)"
}

TEST_CASE("art: species digits from colour codes") {
  furn::art::Library lib("/nonexistent-furcadia");
  lib.load_code_overrides("/nonexistent/species_codes.ini");
  CHECK(lib.species_code(7) == 7);
}

TEST_CASE("art: species number is digit + 1; reported codes stay overridden") {
  furn::art::Library lib("/nonexistent-furcadia");
  CHECK(lib.decode_species(30).dynamic == 0);
  CHECK(lib.decode_species(166).dynamic == 190);  // the reported code
  CHECK(lib.decode_species(135).dynamic == 0);    // ID 136 (DA 1) needs the dynamic avatars installed
}

TEST_CASE("character: w codes read as t layout") {
  const auto d = furn::character::color_digits("w-4(-7##;';*&$'#");
  REQUIRE(d.size() == 13);
  CHECK(d[10] == 1);   // gender
  CHECK(d[11] == 3);   // species number 4 (canine) - 1
  const auto m = furn::character::color_digits("w%7J#8727<78>#(\xBD");
  REQUIRE(m.size() == 13);
  CHECK(m[11] == 4);   // damaged high part ignored: species number 5 (musteline)
}
