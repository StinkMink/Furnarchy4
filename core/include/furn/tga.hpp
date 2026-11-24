#pragma once
// Minimal Targa decoder (types 2 and 10: true-colour, raw or RLE; 24/32 bpp) for skin images.
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace furn {

struct Image {
  int w = 0, h = 0;
  std::vector<std::uint8_t> rgba;  ///< top-down, 4 bytes per pixel, straight (non-premultiplied) alpha
};

[[nodiscard]] std::optional<Image> decode_tga(std::span<const std::uint8_t> data);

}  // namespace furn
