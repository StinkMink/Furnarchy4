#include "furn/tga.hpp"

#include <cstring>

namespace furn {

std::optional<Image> decode_tga(std::span<const std::uint8_t> d) {
  if (d.size() < 18) return std::nullopt;
  const unsigned idlen = d[0], cmap = d[1], type = d[2], bpp = d[16], desc = d[17];
  const int w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8);
  if (cmap != 0 || (type != 2 && type != 10) || (bpp != 24 && bpp != 32) || w <= 0 || h <= 0) return std::nullopt;
  const std::size_t px = bpp / 8, total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  std::size_t pos = 18 + idlen;
  std::vector<std::uint8_t> bgra(total * 4);
  auto put = [&](std::size_t i, const std::uint8_t* s) {
    bgra[i * 4 + 0] = s[0];
    bgra[i * 4 + 1] = s[1];
    bgra[i * 4 + 2] = s[2];
    bgra[i * 4 + 3] = px == 4 ? s[3] : 255;
  };
  std::size_t i = 0;
  if (type == 2) {
    if (d.size() < pos + total * px) return std::nullopt;
    for (; i < total; ++i, pos += px) put(i, &d[pos]);
  } else {
    while (i < total) {
      if (pos >= d.size()) return std::nullopt;
      const unsigned hdr = d[pos++];
      const std::size_t n = (hdr & 0x7F) + 1;
      if (i + n > total) return std::nullopt;
      if (hdr & 0x80) {
        if (pos + px > d.size()) return std::nullopt;
        for (std::size_t k = 0; k < n; ++k) put(i++, &d[pos]);
        pos += px;
      } else {
        if (pos + n * px > d.size()) return std::nullopt;
        for (std::size_t k = 0; k < n; ++k, pos += px) put(i++, &d[pos]);
      }
    }
  }
  Image img;
  img.w = w;
  img.h = h;
  img.rgba.resize(total * 4);
  const bool top_down = (desc & 0x20) != 0;
  for (int y = 0; y < h; ++y) {
    const int sy = top_down ? y : h - 1 - y;
    for (int x = 0; x < w; ++x) {
      const std::uint8_t* s = &bgra[(static_cast<std::size_t>(sy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4];
      std::uint8_t* o = &img.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4];
      o[0] = s[2]; o[1] = s[1]; o[2] = s[0]; o[3] = s[3];
    }
  }
  return img;
}

}  // namespace furn
