#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "doctest.h"
#include "furn/pe_embed.hpp"
#include "furn/pe_image.hpp"

namespace {
std::vector<std::uint8_t> read_file(const char* path) {
  std::ifstream f(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}
}  // namespace

TEST_CASE("embed: rejects things that are not a 32-bit executable") {
  const auto r = furn::embed_loader(std::vector<std::uint8_t>(1024, 0), u"C:\\Furnarchy\\furn4.dll");
  CHECK_FALSE(r.ok());
  CHECK_FALSE(r.error.empty());
  CHECK_FALSE(furn::is_embedded(std::vector<std::uint8_t>(1024, 0)));
}

TEST_CASE("embed: loader stub in the real client" * doctest::skip(std::getenv("FURN_TEST_CLIENT") == nullptr)) {
  const auto orig = read_file(std::getenv("FURN_TEST_CLIENT"));
  REQUIRE(orig.size() > 0x1000);
  const std::u16string path = u"C:\\Games\\Furnarchy 4\\furn4.dll";
  const auto r = furn::embed_loader(orig, path);
  REQUIRE_MESSAGE(r.ok(), r.error);
  CHECK(r.image.size() == orig.size());
  CHECK(furn::is_embedded(r.image));
  CHECK(furn::embedded_path(r.image) == path);
  CHECK_FALSE(furn::embed_loader(r.image, path).ok());  // not twice

  const auto before = furn::PeImage::from_file_bytes(orig);
  const auto after = furn::PeImage::from_file_bytes(r.image);
  REQUIRE(before);
  REQUIRE(after);
  CHECK(after->entry_rva() != before->entry_rva());
  // The stub lives past the old end of .text and ends with a jump to the original entry point.
  const auto stub_off = after->va_to_offset(after->image_base() + after->entry_rva());
  REQUIRE(stub_off);
  CHECK(r.image[*stub_off] == 0x60);  // pushad
  bool jumps_back = false;
  for (std::size_t i = *stub_off; i + 5 <= *stub_off + 96; ++i)
    if (r.image[i] == 0xE9) {
      std::uint32_t rel;
      std::memcpy(&rel, &r.image[i + 1], 4);
      const std::uint32_t at = after->image_base() + after->entry_rva() + static_cast<std::uint32_t>(i - *stub_off);
      if (at + 5 + rel == before->image_base() + before->entry_rva()) jumps_back = true;
    }
  CHECK(jumps_back);

  const auto back = furn::remove_loader(r.image);
  REQUIRE_MESSAGE(back.ok(), back.error);
  CHECK_FALSE(furn::is_embedded(back.image));
  const auto restored = furn::PeImage::from_file_bytes(back.image);
  REQUIRE(restored);
  CHECK(restored->entry_rva() == before->entry_rva());
  // Everything but the section's VirtualSize field is back to the original bytes.
  std::size_t diff = 0;
  for (std::size_t i = 0; i < orig.size(); ++i) diff += orig[i] != back.image[i];
  CHECK(diff <= 4);

  const auto too_long = furn::embed_loader(orig, std::u16string(400, u'x'));
  CHECK_FALSE(too_long.ok());
}
