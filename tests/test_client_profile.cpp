#include <cstdlib>

#include "doctest.h"
#include "furn/client_profile.hpp"
#include "furn/signature.hpp"

using namespace furn;

TEST_CASE("pattern parse and scan") {
  const auto p = Pattern::parse("55 8B ?? 56");
  REQUIRE(p.has_value());
  CHECK(p->size() == 4);
  const std::uint8_t data[] = {0, 0x55, 0x8B, 0xEC, 0x56, 0x55, 0x8B, 0x00, 0x56, 0x55};
  const auto hits = p->find_all(data);
  CHECK(hits == std::vector<std::size_t>{1, 5});
  CHECK_FALSE(Pattern::parse("5").has_value());
  CHECK_FALSE(Pattern::parse("ZZ").has_value());
  CHECK_FALSE(Pattern::parse("").has_value());
}

TEST_CASE("profile from the shipped 3.x memloc ini") {
  const auto ini = IniFile::load(std::string(FURN_TEST_DATA_DIR) + "/3x-feb2017.ini");
  REQUIRE(ini.has_value());
  CHECK_FALSE(profile_from_ini(*ini, 0x12345678).has_value());
  const auto p = profile_from_ini(*ini, 0x23677FF0);
  REQUIRE(p.has_value());
  CHECK(p->abi == HookAbi::Modern3x);
  CHECK(p->chatbox_push_fn == 0x4851B0);
  CHECK(p->sysmsg_fn == 0x430640);
  CHECK(p->pipe_render_je == 0x4A2C0D);
  CHECK(p->playermenu_fn == 0x42F1B0);
  CHECK(p->chat_obj_ptr == 0x67442C);
  CHECK(p->complete());
}

TEST_CASE("legacy memloc without 3.x keys is Legacy2x") {
  const auto ini = IniFile::load(std::string(FURN_TEST_DATA_DIR) + "/2720.ini");
  REQUIRE(ini.has_value());
  const auto crc = ini->get_hex("CRC32");
  REQUIRE(crc.has_value());
  const auto p = profile_from_ini(*ini, *crc);
  REQUIRE(p.has_value());
  CHECK(p->abi == HookAbi::Legacy2x);
}

TEST_CASE("malformed PE is rejected") {
  std::string err;
  CHECK_FALSE(PeImage::from_file_bytes({1, 2, 3}, &err).has_value());
  CHECK_FALSE(err.empty());
}

// Optional integration test against a real client: FURN_TEST_CLIENT=/path/Furcadia.exe
TEST_CASE("signature resolution against the real Feb-2017 client" * doctest::skip(std::getenv("FURN_TEST_CLIENT") == nullptr)) {
  const char* path = std::getenv("FURN_TEST_CLIENT");
  REQUIRE(path != nullptr);
  std::string err;
  const auto img = PeImage::load(path, &err);
  REQUIRE_MESSAGE(img.has_value(), err);
  CHECK(client_crc(*img) == 0x23677FF0u);
  std::string diag;
  const auto p = profile_from_signatures(*img, &diag);
  INFO(diag);
  REQUIRE(p.has_value());
  CHECK(p->chatbox_push_fn == 0x4851B0);
  CHECK(p->sysmsg_fn == 0x430640);
  CHECK(p->playermenu_fn == 0x42F1B0);
  CHECK(p->pipe_render_je == 0x4A2C0D);
  CHECK(p->chat_obj_ptr == 0x67442C);
  CHECK(p->complete());

  // Memloc-first resolution agrees with the signature scan.
  const auto r = resolve_client_profile(*img, std::string(FURN_TEST_DATA_DIR), &err);
  REQUIRE_MESSAGE(r.has_value(), err);
  CHECK(r->source.rfind("memloc:", 0) == 0);
  CHECK(r->chatbox_push_fn == p->chatbox_push_fn);
  CHECK(r->chat_obj_ptr == p->chat_obj_ptr);
}

TEST_CASE("memloc profiles are sanity-checked against the client's layout") {
  using namespace furn;
  std::vector<PeSection> secs(2);
  secs[0].name = ".text"; secs[0].rva = 0x1000; secs[0].virtual_size = 0x1000; secs[0].characteristics = 0x60000020;
  secs[1].name = ".data"; secs[1].rva = 0x2000; secs[1].virtual_size = 0x1000; secs[1].characteristics = 0xC0000040;
  const auto je = [](std::uint32_t) -> std::optional<std::uint8_t> { return std::uint8_t{0x74}; };
  ClientProfile p;
  p.chatbox_push_fn = 0x401100; p.sysmsg_fn = 0x401200; p.pipe_render_je = 0x401300; p.playermenu_fn = 0x401400; p.chat_obj_ptr = 0x402100;
  CHECK(profile_warnings(p, 0x400000, secs, je).empty());
  p.sysmsg_fn = 0x402100;  // points into data, not code
  CHECK(profile_warnings(p, 0x400000, secs, je).size() == 1);
  p.sysmsg_fn = 0x401200;
  p.chat_obj_ptr = 0x401000;  // points into code, not data
  CHECK(profile_warnings(p, 0x400000, secs, je).size() == 1);
  p.chat_obj_ptr = 0x402100;
  CHECK(profile_warnings(p, 0x400000, secs, [](std::uint32_t) -> std::optional<std::uint8_t> { return std::uint8_t{0x90}; }).size() == 1);
}
