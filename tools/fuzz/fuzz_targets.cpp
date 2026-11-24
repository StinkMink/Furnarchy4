// libFuzzer entry points for the file and network parsers. Build natively with clang (not part of the normal build):
//   clang++ -std=c++20 -g -O1 -fsanitize=fuzzer,address,undefined -DFUZZ_TARGET=pe   -Icore/include tools/fuzz/fuzz_targets.cpp core/src/*.cpp -o fuzz_pe
// FUZZ_TARGET is one of: pe, fox, tga, ini, wire.  Run: ./fuzz_pe corpus_dir/
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "furn/fox.hpp"
#include "furn/ini.hpp"
#include "furn/pe_embed.hpp"
#include "furn/pe_image.hpp"
#include "furn/tga.hpp"
#include "furn/wire.hpp"

#define FUZZ_pe 1
#define FUZZ_fox 2
#define FUZZ_tga 3
#define FUZZ_ini 4
#define FUZZ_wire 5
#define FUZZ_ID_(x) FUZZ_##x
#define FUZZ_ID(x) FUZZ_ID_(x)
#ifndef FUZZ_TARGET
#define FUZZ_TARGET pe
#endif

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* d, std::size_t n) {
  std::vector<std::uint8_t> v(d, d + n);
  constexpr int t = FUZZ_ID(FUZZ_TARGET);
  if constexpr (t == 1) {
    (void)furn::PeImage::from_file_bytes(v);
    (void)furn::embedded_path(v);
    (void)furn::embed_loader(v, u"C:\\furn.dll");
    (void)furn::remove_loader(v);
  } else if constexpr (t == 2) {
    std::vector<std::uint8_t> out;
    (void)furn::fox::lzma_alone(v.data(), v.size(), out);
    (void)furn::fox::Fox5::from_bytes(v);
  } else if constexpr (t == 3) {
    (void)furn::decode_tga(std::span<const std::uint8_t>(v.data(), v.size()));
  } else if constexpr (t == 4) {
    (void)furn::IniFile::parse(std::string(d, d + n));
  } else {
    std::string secret;
    const std::string s(d, d + n);
    (void)furn::wire::mask_login_password(s, secret);
    (void)furn::wire::unmask_login_password(s, "x");
  }
  return 0;
}
