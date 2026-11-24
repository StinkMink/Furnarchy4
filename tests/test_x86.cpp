#include <cstring>

#include "doctest.h"
#include "furn/x86.hpp"

using namespace furn::x86;

TEST_CASE("addline stub bytes") {
  std::uint8_t buf[128];
  const std::size_t n = build_addline_stub(buf, 0x1000, 0x4851B0, 0x2000);
  CHECK(n == 38);
  CHECK(buf[0] == 0x51);                   // push ecx
  CHECK(buf[6] == 0xE8);                   // call callback
  std::int32_t rel;
  std::memcpy(&rel, buf + 7, 4);
  CHECK(static_cast<std::uint32_t>(0x1000 + 11 + rel) == 0x2000);
  // the final bytes of the cancel path are `pop ecx; ret 10h`
  CHECK(buf[n - 4] == 0x59);
  CHECK(buf[n - 3] == 0xC2);
  CHECK(buf[n - 2] == 0x10);
}

TEST_CASE("playermenu stub jumps to fn+9") {
  std::uint8_t buf[64];
  const std::size_t n = build_playermenu_stub(buf, 0x1000, 0x42F1B0, 0x2000);
  CHECK(buf[n - 5] == 0xE9);
  std::int32_t rel;
  std::memcpy(&rel, buf + n - 4, 4);
  CHECK(static_cast<std::uint32_t>(0x1000 + n + rel) == 0x42F1B0 + 9);
}

TEST_CASE("hook jump patch") {
  std::uint8_t fn[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 4, 4, 0, 0};
  write_hook_jump(fn, 0x42F1B0, 0x500000, 9);
  CHECK(fn[0] == 0xE9);
  std::int32_t rel;
  std::memcpy(&rel, fn + 1, 4);
  CHECK(static_cast<std::uint32_t>(0x42F1B0 + 5 + rel) == 0x500000);
  for (int i = 5; i < 9; ++i) CHECK(fn[i] == 0x90);
}

TEST_CASE("inject blob layout grows with the path and never overlaps") {
  using namespace furn::x86;
  for (const std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{259}, std::size_t{2040}, std::size_t{2100}, std::size_t{32767}}) {
    const auto l = plan_blob(n, 16, 18);
    CHECK(l.path_off == 0);
    CHECK(l.name_off >= (n + 1) * 2);          // the whole path (with its NUL) fits before the name
    CHECK(l.block_off >= l.name_off + 18);
    CHECK(l.stub_off >= l.block_off + 16);
    CHECK(l.total >= l.stub_off + kStubMax);
    CHECK(l.name_off % 16 == 0);
    CHECK(l.block_off % 16 == 0);
    CHECK(l.stub_off % 16 == 0);
  }
}
