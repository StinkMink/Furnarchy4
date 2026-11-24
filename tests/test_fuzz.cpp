// Robustness ("fuzz") tests: the parsers that read files and network data are fed thousands of deterministic random and mutated inputs and
// must never crash, hang or read outside their buffer (run these under ASan/UBSan for the strictest result; tools/fuzz/ has libFuzzer entry points
// for the same functions). Results are not checked beyond "returns".
#include <cstdint>
#include <string>
#include <vector>

#include "doctest.h"
#include "furn/fox.hpp"
#include "furn/ini.hpp"
#include "furn/pe_embed.hpp"
#include "furn/pe_image.hpp"
#include "furn/protocol.hpp"
#include "furn/tga.hpp"
#include "furn/url_redact.hpp"
#include "furn/wire.hpp"

namespace {
struct Rng {
  std::uint64_t s;
  explicit Rng(std::uint64_t seed) : s(seed) {}
  std::uint32_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return static_cast<std::uint32_t>(s >> 11); }
  std::uint32_t below(std::uint32_t n) { return n ? next() % n : 0; }
};

std::vector<std::uint8_t> mutate(const std::vector<std::uint8_t>& seed, Rng& r) {
  std::vector<std::uint8_t> v = seed;
  const unsigned edits = 1 + r.below(6);
  for (unsigned i = 0; i < edits; ++i) {
    switch (r.below(5)) {
      case 0: if (!v.empty()) v[r.below(static_cast<std::uint32_t>(v.size()))] = static_cast<std::uint8_t>(r.next()); break;
      case 1: if (!v.empty()) v[r.below(static_cast<std::uint32_t>(v.size()))] ^= static_cast<std::uint8_t>(1u << r.below(8)); break;
      case 2: if (!v.empty()) v.resize(r.below(static_cast<std::uint32_t>(v.size()) + 1)); break;  // truncate
      case 3: v.insert(v.begin() + r.below(static_cast<std::uint32_t>(v.size()) + 1), static_cast<std::uint8_t>(r.next())); break;
      default: if (!v.empty()) { const auto at = r.below(static_cast<std::uint32_t>(v.size())); v[at] = r.below(2) ? 0xFF : 0x00; } break;
    }
  }
  return v;
}

std::vector<std::uint8_t> random_bytes(Rng& r, std::size_t max) {
  std::vector<std::uint8_t> v(r.below(static_cast<std::uint32_t>(max) + 1));
  for (auto& b : v) b = static_cast<std::uint8_t>(r.next());
  return v;
}

void put16(std::vector<std::uint8_t>& v, std::size_t at, std::uint16_t x) { v[at] = x & 255; v[at + 1] = x >> 8; }
void put32(std::vector<std::uint8_t>& v, std::size_t at, std::uint32_t x) { for (int i = 0; i < 4; ++i) v[at + i] = static_cast<std::uint8_t>(x >> (8 * i)); }

/// A minimal PE32 file: DOS header, one .text section, an import-less optional header.
std::vector<std::uint8_t> tiny_pe() {
  std::vector<std::uint8_t> v(0x400, 0);
  v[0] = 'M'; v[1] = 'Z';
  put32(v, 0x3C, 0x80);
  const std::size_t pe = 0x80;
  v[pe] = 'P'; v[pe + 1] = 'E';
  put16(v, pe + 4, 0x14C);   // i386
  put16(v, pe + 6, 1);       // one section
  put16(v, pe + 20, 224);    // optional header size
  put16(v, pe + 22, 0x0102); // executable, 32-bit
  const std::size_t opt = pe + 24;
  put16(v, opt, 0x10B);
  put32(v, opt + 16, 0x1000);       // entry RVA
  put32(v, opt + 28, 0x400000);     // image base
  put32(v, opt + 32, 0x1000);       // section alignment
  put32(v, opt + 36, 0x200);        // file alignment
  put32(v, opt + 56, 0x2000);       // size of image
  put32(v, opt + 60, 0x200);        // size of headers
  put32(v, opt + 92, 16);           // data directories
  const std::size_t sec = opt + 224;
  const char name[8] = {'.', 't', 'e', 'x', 't', 0, 0, 0};
  for (int i = 0; i < 8; ++i) v[sec + i] = static_cast<std::uint8_t>(name[i]);
  put32(v, sec + 8, 0x200);         // virtual size
  put32(v, sec + 12, 0x1000);       // virtual address
  put32(v, sec + 16, 0x200);        // raw size
  put32(v, sec + 20, 0x200);        // raw offset
  put32(v, sec + 36, 0x60000020);   // code, executable, readable
  return v;
}

constexpr int kRounds = 3000;
}  // namespace

TEST_CASE("fuzz: PE parser and loader embedding survive malformed files") {
  Rng r(0xF00D);
  const auto seed = tiny_pe();
  CHECK(furn::PeImage::from_file_bytes(seed));  // the seed itself is valid
  for (int i = 0; i < kRounds; ++i) {
    auto v = i % 4 == 0 ? random_bytes(r, 1200) : mutate(seed, r);
    (void)furn::PeImage::from_file_bytes(v);
    (void)furn::is_embedded(v);
    (void)furn::embedded_path(v);
    (void)furn::embed_loader(v, u"C:\\furn.dll");
    (void)furn::remove_loader(v);
  }
}

TEST_CASE("fuzz: Fox / LZMA decoder survives malformed files") {
  Rng r(0xFA57);
  static const std::uint8_t kLzSeed[] = {93,0,0,1,0,148,2,0,0,0,0,0,0,0,52,25,73,238,141,233,86,12,96,1,196,55,149,125,57,252,209,132,145,217,170,207,85,190,217,2,203,255,255,231,62,128,0};
  const std::vector<std::uint8_t> seed(kLzSeed, kLzSeed + sizeof kLzSeed);
  for (int i = 0; i < kRounds; ++i) {
    auto v = i % 3 == 0 ? random_bytes(r, 400) : mutate(seed, r);
    std::vector<std::uint8_t> out;
    (void)furn::fox::lzma_alone(v.data(), v.size(), out);
    (void)furn::fox::Fox5::from_bytes(std::move(v));
  }
}

TEST_CASE("fuzz: TGA decoder survives malformed files") {
  Rng r(0x7A6A);
  std::vector<std::uint8_t> seed(18 + 4 * 4, 0x55);  // 4x4 uncompressed 32-bit image
  seed[2] = 2; seed[12] = 4; seed[14] = 4; seed[16] = 32;
  for (int i = 0; i < kRounds; ++i) {
    auto v = i % 3 == 0 ? random_bytes(r, 200) : mutate(seed, r);
    (void)furn::decode_tga(std::span<const std::uint8_t>(v.data(), v.size()));
  }
}

TEST_CASE("fuzz: INI, protocol, wire and URL helpers survive arbitrary text") {
  Rng r(0x1A1);
  for (int i = 0; i < kRounds; ++i) {
    const auto b = random_bytes(r, 300);
    const std::string s(b.begin(), b.end());
    (void)furn::IniFile::parse(s);
    (void)furn::protocol::decode_b95(s.substr(0, 3));
    (void)furn::protocol::decode_b220(s.substr(0, 4));
    (void)furn::protocol::decode_entities(s);
    (void)furn::protocol::line_kind(s);
    std::string secret;
    (void)furn::wire::mask_login_password(s, secret);
    (void)furn::wire::unmask_login_password(s, "x");
    (void)furn::redact_url(s);
  }
}
