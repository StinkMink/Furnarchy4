// CRC-32 is header-only; this translation unit keeps the library's file list uniform
// and verifies the compile-time table at build time.
#include "furn/crc32.hpp"

namespace furn {
static_assert(crc32(std::string_view{"123456789"}) == 0xCBF43926U, "CRC-32 check value");
}  // namespace furn
