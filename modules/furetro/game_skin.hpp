#pragma once
// Loads the user's game sprites (modules\furetro\skins\<game>\<sprite>.tga|.bmp) as alpha bitmaps and draws them scaled.
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

#include "game_skin_logic.hpp"

namespace mapview::skin {

class SkinSet {
 public:
  ~SkinSet() { clear(); }
  void clear() {
    for (auto& kv : sprites_) if (kv.second.bmp) DeleteObject(kv.second.bmp);
    sprites_.clear();
  }
  /// Reads every .tga/.bmp in `dir`. Returns how many sprites were loaded.
  int load(const std::filesystem::path& dir) {
    clear();
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return 0;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
      if (!e.is_regular_file()) continue;
      std::string ext = e.path().extension().string();
      for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      std::string name = e.path().stem().string();
      for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      Image im;
      if (ext == ".tga") {
        std::ifstream in(e.path(), std::ios::binary);
        std::vector<unsigned char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!decode_tga(data, im)) continue;
      } else if (ext == ".bmp") {
        if (!read_bmp(e.path().string(), im)) continue;
      } else continue;
      if (Sprite s = make(im); s.bmp) {
        if (auto it = sprites_.find(name); it != sprites_.end() && it->second.bmp) DeleteObject(it->second.bmp);
        sprites_[name] = s;
      }
    }
    return static_cast<int>(sprites_.size());
  }
  [[nodiscard]] bool has(const std::string& n) const { return sprites_.count(n) != 0; }
  [[nodiscard]] int count() const { return static_cast<int>(sprites_.size()); }
  /// Draws sprite `n` stretched into [x0,x1) x [y0,y1). False when there is no such sprite (the caller then draws the default).
  bool draw(HDC dc, const std::string& n, int x0, int y0, int x1, int y1) const {
    const auto it = sprites_.find(n);
    if (it == sprites_.end() || !it->second.bmp || x1 <= x0 || y1 <= y0) return false;
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, it->second.bmp);
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, x0, y0, x1 - x0, y1 - y0, mem, 0, 0, it->second.w, it->second.h, bf);
    SelectObject(mem, old);
    DeleteDC(mem);
    return true;
  }
  /// Writes the built-in sprites as TGA templates (existing files are kept). Returns how many were written.
  static int export_defaults(const std::filesystem::path& root, int scale = 1, bool overwrite = false) {
    int n = 0;
    std::error_code ec;
    for (const Def& d : default_sprites()) {
      const auto dir = root / d.game;
      std::filesystem::create_directories(dir, ec);
      const auto file = dir / (std::string(d.name) + ".tga");
      if (!overwrite && std::filesystem::exists(file, ec)) continue;
      const auto bytes = encode_tga(render(d, scale));
      std::ofstream out(file, std::ios::binary);
      out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      if (out) ++n;
    }
    return n;
  }

 private:
  struct Sprite { HBITMAP bmp = nullptr; int w = 0, h = 0; };
  static Sprite make(const Image& im) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = im.w;
    bi.bmiHeader.biHeight = -im.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) return {};
    auto* o = static_cast<std::uint32_t*>(bits);
    for (std::size_t i = 0; i < im.px.size(); ++i) {  // AlphaBlend wants premultiplied colour
      const std::uint32_t v = im.px[i], a = v >> 24;
      const std::uint32_t r = ((v >> 16) & 255) * a / 255, g = ((v >> 8) & 255) * a / 255, b = (v & 255) * a / 255;
      o[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    return {bmp, im.w, im.h};
  }
  /// BMP has no alpha: magenta (255,0,255) is see-through.
  static bool read_bmp(const std::string& file, Image& im) {
    HBITMAP hb = static_cast<HBITMAP>(LoadImageA(nullptr, file.c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION));
    if (!hb) return false;
    BITMAP bm{};
    GetObject(hb, sizeof bm, &bm);
    if (bm.bmWidth <= 0 || bm.bmHeight <= 0 || bm.bmWidth > 4096 || bm.bmHeight > 4096) { DeleteObject(hb); return false; }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = bm.bmWidth;
    bi.bmiHeader.biHeight = -bm.bmHeight;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<std::uint32_t> px(static_cast<std::size_t>(bm.bmWidth) * static_cast<std::size_t>(bm.bmHeight));
    HDC dc = GetDC(nullptr);
    const int got = GetDIBits(dc, hb, 0, static_cast<UINT>(bm.bmHeight), px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(hb);
    if (!got) return false;
    for (auto& v : px) v = (v & 0x00FFFFFFu) == 0x00FF00FFu ? 0u : (v | 0xFF000000u);
    im.w = bm.bmWidth;
    im.h = bm.bmHeight;
    im.px = std::move(px);
    return true;
  }
  std::map<std::string, Sprite> sprites_;
};

}  // namespace mapview::skin
