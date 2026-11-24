#pragma once
// Skins for the Furetro games: TGA decoding/encoding and the built-in sprite definitions (which can be exported as templates).
#include <cstdint>
#include <string>
#include <vector>

namespace mapview::skin {

struct Image {
  int w = 0, h = 0;
  std::vector<std::uint32_t> px;  // 0xAARRGGBB, straight alpha, top row first
};

/// Uncompressed or RLE true-colour TGA (24 or 32 bit). Returns false for anything else.
inline bool decode_tga(const std::vector<unsigned char>& d, Image& out) {
  if (d.size() < 18) return false;
  const unsigned idlen = d[0], cmap = d[1], type = d[2];
  const int w = d[12] | (d[13] << 8), h = d[14] | (d[15] << 8), bpp = d[16];
  const bool top = (d[17] & 0x20) != 0;
  if (cmap != 0 || (type != 2 && type != 10) || (bpp != 24 && bpp != 32) || w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
  const std::size_t bytes = static_cast<std::size_t>(bpp / 8);
  std::size_t p = 18 + idlen;
  std::vector<std::uint32_t> raw;
  raw.reserve(static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
  const std::size_t total = static_cast<std::size_t>(w) * static_cast<std::size_t>(h);
  auto pixel = [&](std::size_t at) {
    const std::uint32_t b = d[at], g = d[at + 1], r = d[at + 2], a = bytes == 4 ? d[at + 3] : 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
  };
  if (type == 2) {
    if (p + total * bytes > d.size()) return false;
    for (std::size_t i = 0; i < total; ++i, p += bytes) raw.push_back(pixel(p));
  } else {
    while (raw.size() < total) {
      if (p >= d.size()) return false;
      const unsigned head = d[p++];
      const std::size_t n = (head & 0x7F) + 1;
      if (head & 0x80) {
        if (p + bytes > d.size()) return false;
        const std::uint32_t v = pixel(p);
        p += bytes;
        for (std::size_t i = 0; i < n && raw.size() < total; ++i) raw.push_back(v);
      } else {
        if (p + n * bytes > d.size()) return false;
        for (std::size_t i = 0; i < n && raw.size() < total; ++i, p += bytes) raw.push_back(pixel(p));
      }
    }
  }
  out.w = w;
  out.h = h;
  out.px.assign(total, 0);
  for (int y = 0; y < h; ++y) {
    const int sy = top ? y : h - 1 - y;
    for (int x = 0; x < w; ++x) out.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)] = raw[static_cast<std::size_t>(sy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)];
  }
  return true;
}

/// 32-bit uncompressed TGA, top-left origin.
inline std::vector<unsigned char> encode_tga(const Image& im) {
  std::vector<unsigned char> o(18, 0);
  o[2] = 2;
  o[12] = static_cast<unsigned char>(im.w & 255); o[13] = static_cast<unsigned char>(im.w >> 8);
  o[14] = static_cast<unsigned char>(im.h & 255); o[15] = static_cast<unsigned char>(im.h >> 8);
  o[16] = 32;
  o[17] = 0x28;  // top-left origin, 8 alpha bits
  for (std::uint32_t v : im.px) {
    o.push_back(static_cast<unsigned char>(v & 255));
    o.push_back(static_cast<unsigned char>((v >> 8) & 255));
    o.push_back(static_cast<unsigned char>((v >> 16) & 255));
    o.push_back(static_cast<unsigned char>(v >> 24));
  }
  return o;
}

struct Rect { int x, y, w, h; std::uint32_t argb; };
struct Def {
  const char* game;  // folder: snake, tetris, galaga, missile
  const char* name;  // file name without extension
  int w, h;          // pixels of the exported template
  std::vector<Rect> rects;
};

constexpr std::uint32_t rgb(int r, int g, int b) { return 0xFF000000u | static_cast<std::uint32_t>(r << 16 | g << 8 | b); }

/// The built-in look, as pixel art (2 pixels per game unit for the shooters). Exported as templates by "@furetro skin export".
inline std::vector<Def> default_sprites() {
  std::vector<Def> d;
  const std::uint32_t white = rgb(230, 235, 250);
  d.push_back({"snake", "head", 16, 16, {{0, 0, 16, 16, rgb(255, 210, 60)}}});
  d.push_back({"snake", "body", 16, 16, {{0, 0, 16, 16, rgb(90, 210, 110)}}});
  d.push_back({"snake", "food", 16, 16, {{0, 0, 16, 16, rgb(230, 70, 70)}}});
  const int pc[7][3] = {{0, 220, 230}, {240, 220, 0}, {170, 80, 220}, {80, 220, 80}, {230, 60, 60}, {60, 100, 240}, {250, 150, 40}};
  for (int i = 0; i < 7; ++i) {
    static const char* const names[7] = {"block1", "block2", "block3", "block4", "block5", "block6", "block7"};
    d.push_back({"tetris", names[i], 16, 16, {{0, 0, 16, 16, rgb(pc[i][0], pc[i][1], pc[i][2])}}});
  }
  const std::uint32_t gh = rgb(90, 100, 120);
  d.push_back({"tetris", "ghost", 16, 16, {{0, 0, 16, 2, gh}, {0, 14, 16, 2, gh}, {0, 2, 2, 12, gh}, {14, 2, 2, 12, gh}}});
  auto enemy = [&](const char* n, std::uint32_t c) { d.push_back({"galaga", n, 20, 16, {{0, 4, 20, 12, c}, {6, 0, 8, 8, c}}}); };
  enemy("enemy1", rgb(230, 70, 70));
  enemy("enemy2", rgb(240, 200, 60));
  enemy("enemy3", rgb(80, 160, 240));
  enemy("enemy_dive", rgb(255, 120, 60));
  d.push_back({"galaga", "ship", 24, 18, {{0, 10, 24, 8, white}, {10, 0, 4, 12, white}}});
  d.push_back({"galaga", "shot", 4, 12, {{0, 0, 4, 12, rgb(240, 240, 255)}}});
  d.push_back({"galaga", "enemy_shot", 4, 12, {{0, 0, 4, 12, rgb(255, 90, 90)}}});
  d.push_back({"galaga", "life", 12, 4, {{0, 0, 12, 4, white}}});
  d.push_back({"missile", "city", 24, 18, {{0, 6, 24, 12, rgb(90, 180, 255)}, {6, 0, 12, 8, rgb(140, 210, 255)}}});
  d.push_back({"missile", "battery", 20, 12, {{0, 0, 20, 12, rgb(120, 220, 120)}}});
  d.push_back({"missile", "ground", 32, 6, {{0, 0, 32, 6, rgb(110, 80, 40)}}});
  d.push_back({"missile", "crosshair", 20, 20, {{0, 9, 20, 2, rgb(255, 255, 255)}, {9, 0, 2, 20, rgb(255, 255, 255)}}});
  return d;
}

/// Renders a template at `scale` times its base size (more pixels to paint detail into; the game stretches it to fit anyway).
inline Image render(const Def& d, int scale = 1) {
  if (scale < 1) scale = 1;
  if (scale > 16) scale = 16;
  Image im;
  im.w = d.w * scale;
  im.h = d.h * scale;
  im.px.assign(static_cast<std::size_t>(im.w) * static_cast<std::size_t>(im.h), 0);
  for (const Rect& r : d.rects)
    for (int y = r.y * scale; y < (r.y + r.h) * scale && y < im.h; ++y)
      for (int x = r.x * scale; x < (r.x + r.w) * scale && x < im.w; ++x) im.px[static_cast<std::size_t>(y) * static_cast<std::size_t>(im.w) + static_cast<std::size_t>(x)] = r.argb;
  return im;
}

}  // namespace mapview::skin
