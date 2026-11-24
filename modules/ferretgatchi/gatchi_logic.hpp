#pragma once
// Ferretgatchi: everything that is not drawing. SVG reading, the pets' needs, their animation clips and behaviour, the two-pet
// "together" scenes, the commands' effects and the saved state. Pure C++ so it is covered by the native tests.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <optional>
#include <cstdio>
#include <type_traits>
#include <string>
#include <string_view>
#include <vector>

namespace gatchi {

// A minimal "<<" string builder. iostream number formatting needs the C++ locale, which is not usable inside a module, so it is avoided.
struct Out {
  std::string s;
  Out& operator<<(const char* v) { s += v; return *this; }
  Out& operator<<(const std::string& v) { s += v; return *this; }
  Out& operator<<(std::string_view v) { s.append(v); return *this; }
  template <class T, class = std::enable_if_t<std::is_arithmetic_v<T>>>
  Out& operator<<(T v) {
    if constexpr (std::is_floating_point_v<T>) {
      char b[48];
      std::snprintf(b, sizeof b, "%.6g", static_cast<double>(v));
      s += b;
    } else {
      s += std::to_string(v);
    }
    return *this;
  }
};

// ------------------------------------------------------------------------------------------------------------------------
// SVG: the supplied art are <svg> files wrapping base64 PNG <image>s. Read the geometry and the embedded images.
// ------------------------------------------------------------------------------------------------------------------------
inline std::vector<unsigned char> b64decode(std::string_view s) {
  std::vector<unsigned char> out;
  unsigned acc = 0;
  int bits = 0;
  for (const char ch : s) {
    int v;
    if (ch >= 'A' && ch <= 'Z') v = ch - 'A';
    else if (ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
    else if (ch >= '0' && ch <= '9') v = ch - '0' + 52;
    else if (ch == '+' || ch == '-') v = 62;
    else if (ch == '/' || ch == '_') v = 63;
    else continue;  // '=', whitespace
    acc = (acc << 6) | static_cast<unsigned>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<unsigned char>((acc >> bits) & 0xFF));
    }
  }
  return out;
}

struct SvgImage {
  double x = 0, y = 0, w = 0, h = 0;
  std::string mime;
  std::vector<unsigned char> data;
};
struct Svg {
  double w = 0, h = 0;                  // width/height attributes
  double vx = 0, vy = 0, vw = 0, vh = 0;  // viewBox (defaults to 0 0 w h)
  std::vector<SvgImage> images;
};

namespace detail {
// The value of attribute `name` inside one tag's text ("" if missing). The name must start the attribute (preceded by space or ':').
inline std::optional<std::string> attr(std::string_view tag, std::string_view name, bool allow_ns = false) {
  std::size_t from = 0;
  while ((from = tag.find(name, from)) != std::string_view::npos) {
    const std::size_t end = from + name.size();
    const char before = from == 0 ? ' ' : tag[from - 1];
    const bool start_ok = before == ' ' || before == '\t' || before == '\n' || before == '\r' || (allow_ns && before == ':');
    std::size_t p = end;
    while (p < tag.size() && (tag[p] == ' ' || tag[p] == '\t' || tag[p] == '\n' || tag[p] == '\r')) ++p;
    if (start_ok && p < tag.size() && tag[p] == '=') {
      ++p;
      while (p < tag.size() && (tag[p] == ' ' || tag[p] == '\t' || tag[p] == '\n' || tag[p] == '\r')) ++p;
      if (p < tag.size() && (tag[p] == '"' || tag[p] == '\'')) {
        const char q = tag[p++];
        const auto e = tag.find(q, p);
        if (e == std::string_view::npos) return std::nullopt;
        return std::string(tag.substr(p, e - p));
      }
    }
    from = end;
  }
  return std::nullopt;
}
inline double num(const std::optional<std::string>& v, double dflt) {
  if (!v) return dflt;
  char* e = nullptr;
  const double d = std::strtod(v->c_str(), &e);
  return e == v->c_str() ? dflt : d;
}
}  // namespace detail

inline std::optional<Svg> parse_svg(std::string_view text) {
  const auto s0 = text.find("<svg");
  if (s0 == std::string_view::npos) return std::nullopt;
  const auto s1 = text.find('>', s0);
  if (s1 == std::string_view::npos) return std::nullopt;
  const std::string_view root = text.substr(s0, s1 - s0 + 1);
  Svg svg;
  svg.w = detail::num(detail::attr(root, "width"), 0);
  svg.h = detail::num(detail::attr(root, "height"), 0);
  if (const auto vb = detail::attr(root, "viewBox")) {
    std::vector<double> v;
    const char* q = vb->c_str();
    while (*q) {
      while (*q == ' ' || *q == ',' || *q == '\t' || *q == '\n' || *q == '\r') ++q;
      if (!*q) break;
      char* e = nullptr;
      const double d = std::strtod(q, &e);
      if (e == q) break;
      v.push_back(d);
      q = e;
    }
    if (v.size() == 4) { svg.vx = v[0]; svg.vy = v[1]; svg.vw = v[2]; svg.vh = v[3]; }
  }
  if (svg.vw <= 0 || svg.vh <= 0) { svg.vx = svg.vy = 0; svg.vw = svg.w; svg.vh = svg.h; }
  if (svg.w <= 0 || svg.h <= 0) { svg.w = svg.vw; svg.h = svg.vh; }
  if (svg.vw <= 0 || svg.vh <= 0) return std::nullopt;
  std::size_t pos = s1;
  while ((pos = text.find("<image", pos)) != std::string_view::npos) {
    const auto e = text.find('>', pos);
    if (e == std::string_view::npos) break;
    const std::string_view tag = text.substr(pos, e - pos + 1);
    pos = e;
    auto href = detail::attr(tag, "href", true);
    if (!href) continue;
    constexpr std::string_view kData = "data:";
    if (href->compare(0, kData.size(), kData) != 0) continue;  // only embedded images
    const auto comma = href->find(',');
    if (comma == std::string::npos) continue;
    const std::string head = href->substr(5, comma - 5);  // image/png;base64
    if (head.find("base64") == std::string::npos) continue;
    SvgImage im;
    im.mime = head.substr(0, head.find(';'));
    im.x = detail::num(detail::attr(tag, "x"), 0);
    im.y = detail::num(detail::attr(tag, "y"), 0);
    im.w = detail::num(detail::attr(tag, "width"), svg.vw);
    im.h = detail::num(detail::attr(tag, "height"), svg.vh);
    im.data = b64decode(std::string_view(*href).substr(comma + 1));
    if (!im.data.empty()) svg.images.push_back(std::move(im));
  }
  return svg;
}

// ------------------------------------------------------------------------------------------------------------------------
// Layout: "master space" is the case artwork's own coordinates (1199 x 1312). Everything below is in it.
// ------------------------------------------------------------------------------------------------------------------------
inline constexpr double kCaseW = 1199, kCaseH = 1312;
inline constexpr double kHoleX0 = 288, kHoleY0 = 285, kHoleX1 = 910, kHoleY1 = 925;  // the transparent screen
inline constexpr double kHoleW = kHoleX1 - kHoleX0, kHoleH = kHoleY1 - kHoleY0;
inline constexpr double kFloorY = 884;      // where the animals' feet stand
inline constexpr double kSpritePx = 3.5;    // master pixels per sheet pixel for a single animal
inline constexpr double kDuoBoost = 1.25;   // the together sheet draws the animals smaller, so it is enlarged to match
inline constexpr double kDropW = 12 * kSpritePx;  // a dropping's width on screen: as wide as the one baked into the poop frames (12 sheet pixels)
inline constexpr double kXMin = 0.24, kXMax = 0.76;  // where an animal's centre may walk (fraction of the screen width)
struct Button { double x, y, r; };
inline constexpr Button kButtons[3] = {{393, 1066, 40}, {593, 1074, 40}, {794, 1061, 40}};

// which button (0..2) is at this master-space point, or -1
inline int button_at(double mx, double my) {
  for (int i = 0; i < 3; ++i) {
    const double dx = mx - kButtons[i].x, dy = my - kButtons[i].y;
    if (dx * dx + dy * dy <= kButtons[i].r * kButtons[i].r) return i;
  }
  return -1;
}
inline bool in_screen(double mx, double my) { return mx >= kHoleX0 && mx <= kHoleX1 && my >= kHoleY0 && my <= kHoleY1; }

// ------------------------------------------------------------------------------------------------------------------------
// Random numbers (small, seedable, deterministic for tests)
// ------------------------------------------------------------------------------------------------------------------------
struct Rng {
  std::uint64_t s = 0x9E3779B97F4A7C15ull;
  explicit Rng(std::uint64_t seed = 0x9E3779B97F4A7C15ull) : s(seed ? seed : 1) {}
  std::uint32_t next() {
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return static_cast<std::uint32_t>((s >> 11) & 0xFFFFFFFFull);
  }
  double uni() { return (next() & 0xFFFFFF) / 16777216.0; }
  double range(double a, double b) { return a + (b - a) * uni(); }
  int pick(int n) { return n <= 1 ? 0 : static_cast<int>(next() % static_cast<unsigned>(n)); }
};

// ------------------------------------------------------------------------------------------------------------------------
// Sheets and clips
// ------------------------------------------------------------------------------------------------------------------------
enum class Species { Ferret = 0, Bunny = 1 };
inline constexpr int kSheets = 8;
// 0 A tamagotchi_sprite_sheet   1 B tamagotchi2   2 C tamagotchi3   3 D tamagotchi4   (ferret)
// 4 E bunny   5 F bunny2   6 G bunny3                                                   (bunny)
// 7 H playing_and_sleeping (both animals together)
inline constexpr int kDuoSheet = 7;
// The together sheet is not on an even grid (its frames are drawn up to 125 px wide), so each frame's crop window is listed:
// kDuoCuts[row][c] .. kDuoCuts[row][c+1] is the horizontal extent of frame c, in pixels of the 900 x 672 sheet; rows are 112 px tall.
// A frame's anchor (the point that is placed at the scene's centre) is the middle of its nominal 112.5 px cell.
inline constexpr int kDuoCuts[6][9] = {{0, 115, 237, 327, 450, 573, 663, 787, 900}, {0, 115, 248, 346, 450, 555, 675, 782, 900}, {0, 112, 227, 338, 451, 564, 673, 786, 900},
                                       {0, 111, 224, 340, 450, 562, 675, 787, 900}, {0, 112, 226, 335, 447, 558, 670, 783, 900}, {0, 113, 226, 336, 449, 560, 672, 787, 900}};
// The rows are not 112 px apart either: the dance row's feet reach a few pixels into the next row, so rows are cut at the empty scanlines between them.
inline constexpr int kDuoRows[7] = {0, 112, 224, 338, 456, 558, 672};
inline constexpr double kDuoCellW = 112.5, kDuoRowH = 112;

struct Frame {
  std::int8_t sheet, row, col;
  int ms;
  int dx = 0;  // sideways nudge in master pixels (the egg's wobble)
};

enum class Clip { Egg, Hatch, Idle, Walk, Run, Eat, Happy, Cheer, Sleep, Roll, Poop, Stretch, Yawn, Dig, Dizzy, Bath, Sing, Groom, Sniff, Sick, Heal, Burrow, Count };
inline constexpr int kClipCount = static_cast<int>(Clip::Count);

struct ClipDef {
  std::vector<Frame> f;
  int loops = 1;      // times played through; 0 = until something ends it
  int spawn = -1;     // Poop: frame index at which the dropping appears
  int dropx = 0;      // Poop: dropping's centre in cell pixels, facing right, from the cell's left edge
};

namespace detail {
struct Builder {
  ClipDef d;
  Builder& add(int sheet, int row, std::initializer_list<int> cols, int ms, int dx = 0) {
    for (int c : cols) d.f.push_back({static_cast<std::int8_t>(sheet), static_cast<std::int8_t>(row), static_cast<std::int8_t>(c), ms, dx});
    return *this;
  }
  Builder& range(int sheet, int row, int c0, int c1, int ms) {
    for (int c = c0; c <= c1; ++c) d.f.push_back({static_cast<std::int8_t>(sheet), static_cast<std::int8_t>(row), static_cast<std::int8_t>(c), ms, 0});
    return *this;
  }
  Builder& loops(int n) { d.loops = n; return *this; }
  Builder& spawn(int idx, int dropx) { d.spawn = idx; d.dropx = dropx; return *this; }
  ClipDef done() { return std::move(d); }
};

inline std::vector<ClipDef> build_ferret() {
  std::vector<ClipDef> t(kClipCount);
  auto at = [&](Clip c) -> ClipDef& { return t[static_cast<std::size_t>(c)]; };
  at(Clip::Egg) = Builder().add(3, 0, {1}, 2200).add(3, 0, {0}, 110).add(3, 0, {1}, 90).add(3, 0, {0}, 110).add(3, 0, {1}, 1700).loops(0).done();
  at(Clip::Hatch) = Builder().add(3, 0, {0}, 200).add(3, 0, {1}, 150).add(3, 0, {0}, 200).add(3, 0, {2}, 700).add(3, 0, {3}, 700).add(3, 0, {4}, 800)
                        .add(3, 0, {5}, 900).add(3, 0, {6}, 1000).add(3, 0, {7}, 900).done();
  at(Clip::Idle) = Builder().add(0, 0, {0}, 900).add(0, 0, {1}, 600).add(0, 0, {0}, 600).add(0, 0, {2}, 600).add(0, 0, {3}, 900).add(0, 0, {2}, 500).done();
  at(Clip::Walk) = Builder().range(0, 0, 4, 7, 130).loops(0).done();
  at(Clip::Run) = Builder().range(0, 1, 0, 7, 90).loops(0).done();
  at(Clip::Eat) = Builder().range(0, 2, 0, 7, 160).loops(2).done();
  at(Clip::Happy) = Builder().range(0, 3, 0, 3, 150).range(0, 3, 0, 3, 150).range(0, 3, 4, 7, 170).range(0, 3, 4, 7, 170).done();
  at(Clip::Cheer) = Builder().add(3, 5, {0, 3, 4, 5, 4, 5, 3, 0}, 220).done();
  at(Clip::Sleep) = Builder().range(0, 4, 0, 7, 550).loops(0).done();
  at(Clip::Roll) = Builder().range(0, 5, 0, 6, 170).loops(3).done();
  at(Clip::Poop) = Builder().add(1, 1, {0, 1, 2}, 350).add(1, 1, {3}, 600).add(1, 1, {4, 5, 6}, 300).add(1, 1, {7}, 600).spawn(7, 27).done();
  at(Clip::Stretch) = Builder().range(1, 2, 0, 7, 170).done();
  at(Clip::Yawn) = Builder().range(1, 3, 0, 7, 200).done();
  at(Clip::Dig) = Builder().range(1, 4, 0, 7, 150).loops(2).done();
  at(Clip::Dizzy) = Builder().add(1, 5, {0, 1}, 300).add(1, 5, {2, 3, 4, 5, 2, 3, 4, 5}, 200).add(1, 5, {6}, 600).done();
  at(Clip::Bath) = Builder().range(2, 3, 0, 7, 220).loops(2).done();
  at(Clip::Sing) = Builder().range(2, 5, 0, 7, 180).done();
  at(Clip::Groom) = Builder().range(2, 1, 0, 7, 150).loops(3).done();
  at(Clip::Sniff) = Builder().add(0, 0, {1}, 500).add(0, 0, {0}, 250).add(0, 0, {1}, 600).done();
  at(Clip::Sick) = Builder().add(3, 4, {4, 5, 4, 5}, 500).add(3, 4, {6, 7}, 900).loops(0).done();
  at(Clip::Heal) = Builder().add(3, 4, {0, 1, 2, 3, 2, 3, 1, 0}, 300).done();
  at(Clip::Burrow) = Builder().range(3, 2, 0, 7, 170).done();
  return t;
}

inline std::vector<ClipDef> build_bunny() {
  std::vector<ClipDef> t(kClipCount);
  auto at = [&](Clip c) -> ClipDef& { return t[static_cast<std::size_t>(c)]; };
  at(Clip::Egg) = Builder().add(4, 0, {0}, 2200).add(4, 0, {0}, 80, -5).add(4, 0, {0}, 80, 5).add(4, 0, {0}, 80, -5).add(4, 0, {0}, 80, 5).add(4, 0, {0}, 1700).loops(0).done();
  at(Clip::Hatch) = Builder().add(4, 0, {0}, 150, -4).add(4, 0, {0}, 150, 4).add(4, 0, {1}, 700).add(4, 0, {2}, 700).add(4, 0, {3}, 700).add(4, 0, {4}, 800)
                        .add(4, 0, {5}, 1000).add(4, 0, {6}, 900).done();
  at(Clip::Idle) = Builder().add(5, 1, {0}, 900).add(5, 1, {1}, 600).add(5, 1, {2}, 700).add(5, 1, {1}, 500).add(5, 1, {0}, 600).add(4, 0, {6}, 800).done();
  at(Clip::Walk) = Builder().range(4, 1, 4, 7, 140).loops(0).done();
  at(Clip::Run) = Builder().range(5, 0, 4, 7, 100).loops(0).done();  // c0-c3 of that row are a take-off jump, c4-c7 the bounding cycle
  at(Clip::Eat) = Builder().range(4, 2, 0, 7, 160).loops(2).done();
  at(Clip::Happy) = Builder().range(4, 3, 0, 7, 160).range(4, 3, 4, 7, 160).done();
  at(Clip::Cheer) = Builder().add(4, 3, {3, 4, 5, 6, 5, 4, 5, 6, 3}, 200).done();
  at(Clip::Sleep) = Builder().range(4, 4, 0, 7, 600).loops(0).done();
  at(Clip::Roll) = Builder().range(4, 5, 0, 5, 170).loops(3).done();
  at(Clip::Poop) = Builder().add(5, 1, {0}, 300).add(5, 1, {3}, 400).add(5, 1, {4, 5, 6}, 450).add(5, 1, {7}, 400).add(5, 1, {0}, 400).spawn(6, 19).done();
  at(Clip::Stretch) = Builder().range(5, 2, 0, 7, 170).done();
  at(Clip::Yawn) = Builder().range(5, 3, 0, 7, 200).done();
  at(Clip::Dig) = Builder().range(5, 4, 0, 7, 150).loops(2).done();
  at(Clip::Dizzy) = Builder().add(5, 5, {2, 3, 2, 3, 4, 5, 4, 5}, 200).add(5, 5, {6, 7, 6}, 400).done();
  at(Clip::Bath) = Builder().range(6, 3, 0, 7, 220).loops(2).done();
  at(Clip::Sing) = Builder().range(6, 5, 0, 7, 180).done();
  at(Clip::Groom) = Builder().range(6, 1, 0, 3, 200).range(6, 1, 0, 3, 200).range(6, 1, 0, 3, 200).done();
  at(Clip::Sniff) = Builder().range(6, 0, 0, 3, 220).range(6, 0, 0, 3, 220).done();
  at(Clip::Sick) = Builder().add(6, 1, {6, 7}, 900).add(5, 5, {2, 3}, 700).loops(0).done();
  at(Clip::Heal) = Builder().add(4, 3, {3, 4, 5, 6, 5, 4}, 280).done();
  at(Clip::Burrow) = at(Clip::Dig);
  return t;
}
}  // namespace detail

inline const ClipDef& clip_def(Species sp, Clip c) {
  static const std::vector<ClipDef> ferret = detail::build_ferret();
  static const std::vector<ClipDef> bunny = detail::build_bunny();
  return (sp == Species::Ferret ? ferret : bunny)[static_cast<std::size_t>(c)];
}
inline int clip_ms(const ClipDef& d) {
  int t = 0;
  for (const auto& f : d.f) t += f.ms;
  return t;
}

// ---- the two-animal scenes (sheet H) ----
enum class DuoKind { None, Chase, Wrestle, Share, Dance, Snooze, Ball };
// For Snooze the frames from `loop_from` on repeat until one of them wakes up.
struct DuoDef {
  std::vector<Frame> f;
  int loop_from = -1;
  int loops = 1;
};
inline const DuoDef& duo_def(DuoKind k) {
  static const std::vector<DuoDef> t = [] {
    std::vector<DuoDef> v(7);
    auto mk = [&](DuoKind kind, std::initializer_list<std::pair<int, int>> frames /*{col, ms}*/, int row, int loops, int loop_from = -1) {
      DuoDef d;
      for (auto [c, ms] : frames) d.f.push_back({static_cast<std::int8_t>(kDuoSheet), static_cast<std::int8_t>(row), static_cast<std::int8_t>(c), ms, 0});
      d.loops = loops;
      d.loop_from = loop_from;
      v[static_cast<std::size_t>(kind)] = std::move(d);
    };
    // c2, c4 and c5 of the first row show only one of the pair (the other is mid-jump out of the cell), so the leapfrog uses the two-animal frames.
    mk(DuoKind::Chase, {{0, 500}, {1, 260}, {3, 260}, {1, 260}, {6, 260}, {3, 260}, {6, 260}, {7, 420}, {0, 400}}, 0, 2);
    mk(DuoKind::Wrestle, {{0, 300}, {1, 170}, {2, 170}, {3, 170}, {4, 170}, {5, 170}, {6, 170}, {7, 400}}, 1, 2);
    mk(DuoKind::Share, {{0, 400}, {1, 300}, {2, 300}, {3, 300}, {4, 300}, {5, 300}, {6, 500}, {7, 700}}, 2, 1);
    // the fourth row has no frames in c4, c6 and c7
    mk(DuoKind::Dance, {{0, 250}, {1, 200}, {2, 200}, {3, 200}, {2, 200}, {3, 200}, {5, 260}, {3, 200}, {5, 260}, {2, 200}, {0, 400}}, 3, 2);
    mk(DuoKind::Snooze, {{0, 600}, {1, 600}, {2, 700}, {3, 800}, {4, 800}, {5, 800}, {6, 800}, {7, 800}}, 4, 1, 3);
    mk(DuoKind::Ball, {{0, 300}, {1, 220}, {2, 220}, {3, 220}, {4, 220}, {5, 220}, {6, 400}, {7, 400}}, 5, 2);
    return v;
  }();
  return t[static_cast<std::size_t>(k)];
}

// ------------------------------------------------------------------------------------------------------------------------
// The pet
// ------------------------------------------------------------------------------------------------------------------------
enum class Stage { Absent = 0, Egg = 1, Hatching = 2, Alive = 3 };

struct Params {
  double full_s;    // seconds for fullness to fall by 1 point
  double happy_s;
  double clean_s;
  double energy_s;
  double dig_min, dig_max;  // seconds from a meal to the next dropping
  bool continuous;          // keeps producing droppings while it has food in it
};
inline const Params& params(Species sp) {
  static const Params ferret{360, 480, 900, 600, 360, 840, false};
  static const Params bunny{240, 420, 700, 720, 360, 1080, true};  // poops every 6 to 18 minutes whether or not it has eaten
  return sp == Species::Ferret ? ferret : bunny;
}
inline const char* species_name(Species sp) { return sp == Species::Ferret ? "ferret" : "bunny"; }

inline constexpr int kMaxDroppings = 6;
inline constexpr double kHatchMin = 120, kHatchMax = 600;  // an egg hatches after 2 to 10 minutes of play time

struct Pet {
  Species sp = Species::Ferret;
  Stage stage = Stage::Absent;
  std::string name;
  double hatch_s = 0;  // seconds of play time until the egg hatches
  double fullness = 70, happiness = 70, clean = 100, energy = 90;  // 0..100
  double age_s = 0;                                                // play time since hatching
  double digest_s = -1;                                            // seconds until the next dropping, -1 = none coming
  double sleep_s = 0, sleep_min = 0;
  double bad_s = 0;  // neglect time, makes it ill
  bool asleep = false, sick = false, want_poop = false;
  std::vector<double> droppings;  // x positions, fraction of the screen width

  [[nodiscard]] bool alive() const { return stage == Stage::Alive; }
  [[nodiscard]] bool present() const { return stage != Stage::Absent; }
  [[nodiscard]] double growth() const {  // 0.75 as a kit, full size after 3 days
    return 0.75 + 0.25 * std::min(1.0, age_s / (3 * 86400.0));
  }
};

inline std::string default_name(Species sp) { return sp == Species::Ferret ? "Ferret" : "Bunny"; }

inline void spawn(Pet& p, Species sp, Rng& rng) {
  p = Pet{};
  p.sp = sp;
  p.stage = Stage::Egg;
  p.name = default_name(sp);
  p.hatch_s = rng.range(kHatchMin, kHatchMax);
  p.fullness = 75; p.happiness = 70; p.clean = 100; p.energy = 90;
}

inline double clampv(double v) { return std::clamp(v, 0.0, 100.0); }

struct Events {
  bool hatching = false, fell_asleep = false, woke = false, got_sick = false;
};

// One step of the pet's life; dt in seconds of play time.
inline void advance(Pet& p, double dt, Rng& rng, Events& ev) {
  if (dt <= 0) return;
  switch (p.stage) {
    case Stage::Absent: case Stage::Hatching: return;
    case Stage::Egg:
      p.hatch_s -= dt;
      if (p.hatch_s <= 0) { p.hatch_s = 0; p.stage = Stage::Hatching; ev.hatching = true; }
      return;
    case Stage::Alive: break;
  }
  const Params& q = params(p.sp);
  p.age_s += dt;
  const double sleepy = p.asleep ? 0.5 : 1.0;
  p.fullness = clampv(p.fullness - dt / q.full_s * sleepy);
  p.clean = clampv(p.clean - dt / q.clean_s - dt / 240.0 * static_cast<double>(p.droppings.size()));
  const double bad = 1.0 + (p.fullness < 30 ? 1 : 0) + (p.clean < 40 ? 1 : 0) + (p.droppings.size() >= 3 ? 1 : 0) + (p.sick ? 2 : 0);
  p.happiness = clampv(p.happiness - dt / q.happy_s * bad * sleepy);
  if (p.asleep) {
    p.sleep_s += dt;
    p.energy = clampv(p.energy + dt / 12.0);
    if (p.energy >= 95 && p.sleep_s >= p.sleep_min) { p.asleep = false; ev.woke = true; }
  } else {
    p.energy = clampv(p.energy - dt / q.energy_s);
    if (p.energy <= 12) { p.asleep = true; p.sleep_s = 0; p.sleep_min = 60; ev.fell_asleep = true; }
  }
  if (q.continuous && p.digest_s < 0 && !p.want_poop) p.digest_s = rng.range(q.dig_min, q.dig_max);  // the bunny never stops
  if (p.digest_s >= 0) {
    p.digest_s -= dt;
    if (p.digest_s <= 0) { p.digest_s = -1; p.want_poop = true; }
  }
  if (p.fullness < 8 || p.clean < 15) p.bad_s += dt;
  else p.bad_s = std::max(0.0, p.bad_s - dt * 2);
  if (!p.sick && p.bad_s > 300) { p.sick = true; ev.got_sick = true; }
}

// The pet leaves a dropping at x. Returns false when the floor is full (the animation still happened).
inline bool drop(Pet& p, double x, Rng& rng) {
  p.want_poop = false;
  p.fullness = clampv(p.fullness - 3);
  const Params& q = params(p.sp);
  if (q.continuous) p.digest_s = rng.range(q.dig_min, q.dig_max);
  if (static_cast<int>(p.droppings.size()) >= kMaxDroppings) return false;
  p.droppings.push_back(std::clamp(x, 0.05, 0.95));
  p.clean = clampv(p.clean - 10);
  return true;
}

// ------------------------------------------------------------------------------------------------------------------------
// What the commands do
// ------------------------------------------------------------------------------------------------------------------------
enum class Verb { Feed, Play, Pet, Clean, Bath, Heal, Sleep, Wake };
enum class Res { Ok, Egg, Asleep, Awake, Full, Hungry, Tired, Sick, Healthy, AlreadyClean, Nothing };

inline Res do_verb(Pet& p, Verb v, Rng& rng) {
  if (!p.present() || p.stage != Stage::Alive) return Res::Egg;
  switch (v) {
    case Verb::Feed:
      if (p.asleep) return Res::Asleep;
      if (p.fullness >= 95) return Res::Full;
      p.fullness = clampv(p.fullness + 30);
      p.happiness = clampv(p.happiness + 3);
      if (p.digest_s < 0 && !params(p.sp).continuous) p.digest_s = rng.range(params(p.sp).dig_min, params(p.sp).dig_max);
      return Res::Ok;
    case Verb::Play:
      if (p.asleep) return Res::Asleep;
      if (p.sick) return Res::Sick;
      if (p.fullness < 15) return Res::Hungry;
      if (p.energy < 10) return Res::Tired;
      p.happiness = clampv(p.happiness + 15);
      p.energy = clampv(p.energy - 8);
      p.fullness = clampv(p.fullness - 4);
      return Res::Ok;
    case Verb::Pet:
      if (p.asleep) return Res::Asleep;
      p.happiness = clampv(p.happiness + 6);
      return Res::Ok;
    case Verb::Clean: {
      const auto n = static_cast<double>(p.droppings.size());
      if (p.droppings.empty() && p.clean >= 98) return Res::AlreadyClean;
      p.droppings.clear();
      p.clean = clampv(p.clean + 20 + 10 * n);
      if (n > 0) p.happiness = clampv(p.happiness + 2);
      return Res::Ok;
    }
    case Verb::Bath:
      if (p.asleep) return Res::Asleep;
      if (p.clean >= 98) return Res::AlreadyClean;
      p.clean = 100;
      p.happiness = clampv(p.happiness - 2);
      p.energy = clampv(p.energy - 3);
      return Res::Ok;
    case Verb::Heal:
      if (!p.sick) return Res::Healthy;
      p.sick = false;
      p.bad_s = 0;
      p.happiness = clampv(p.happiness + 5);
      return Res::Ok;
    case Verb::Sleep:
      if (p.asleep) return Res::Nothing;
      p.asleep = true;
      p.sleep_s = 0;
      p.sleep_min = 180;
      return Res::Ok;
    case Verb::Wake:
      if (!p.asleep) return Res::Awake;
      p.asleep = false;
      return Res::Ok;
  }
  return Res::Nothing;
}

inline const char* tired_word(double energy) {
  return energy >= 75 ? "Rested" : energy >= 45 ? "Fine" : energy >= 25 ? "Sleepy" : "Exhausted";
}
inline const char* hunger_word(double fullness) {
  return fullness >= 85 ? "Full" : fullness >= 55 ? "Satisfied" : fullness >= 30 ? "Peckish" : fullness >= 12 ? "Hungry" : "Starving";
}
inline std::string age_text(double age_s) {
  const long long m = static_cast<long long>(age_s / 60.0);
  const long long d = m / 1440, h = (m / 60) % 24, mi = m % 60;
  Out o;
  if (d > 0) o << d << "d " << h << "h " << mi << "m";
  else if (h > 0) o << h << "h " << mi << "m";
  else o << mi << "m";
  return o.s;
}
inline const char* life_stage(const Pet& p) {
  if (p.stage == Stage::Egg || p.stage == Stage::Hatching) return "Egg";
  return p.age_s < 86400 ? "Baby" : p.age_s < 3 * 86400 ? "Young" : "Adult";
}

// The words said back to the person.
inline std::string reply(const Pet& p, Verb v, Res r) {
  const std::string n = p.name;
  switch (r) {
    case Res::Egg: return n + " is still an egg.";
    case Res::Asleep: return n + " is asleep. Let them rest (or use @sleep off).";
    case Res::Awake: return n + " is already awake.";
    case Res::Full: return n + " isn't hungry.";
    case Res::Hungry: return n + " is too hungry to play. Feed them first.";
    case Res::Tired: return n + " is too tired to play.";
    case Res::Sick: return n + " is feeling unwell. Try @heal.";
    case Res::Healthy: return n + " is perfectly healthy.";
    case Res::AlreadyClean: return v == Verb::Bath ? n + " is already squeaky clean." : "Nothing to clean up after " + n + ".";
    case Res::Nothing: return n + " is already asleep.";
    case Res::Ok: break;
  }
  const bool b = p.sp == Species::Bunny;
  switch (v) {
    case Verb::Feed: return n + (b ? " crunches a carrot." : " tucks into dinner.");
    case Verb::Play: return n + " has a lovely time playing.";
    case Verb::Pet: return n + (b ? " wiggles happily." : " chirps happily.");
    case Verb::Clean: return "Cleaned up after " + n + ".";
    case Verb::Bath: return n + " has a bath.";
    case Verb::Heal: return n + " takes the medicine and feels much better.";
    case Verb::Sleep: return n + " curls up and goes to sleep.";
    case Verb::Wake: return n + " wakes up.";
  }
  return {};
}

// ------------------------------------------------------------------------------------------------------------------------
// Animation: one Anim per animal
// ------------------------------------------------------------------------------------------------------------------------
struct Anim {
  Clip clip = Clip::Egg;
  int idx = 0;
  double t = 0;       // ms into the current frame
  int loops_left = 0;
  double x = 0.5;     // centre, fraction of the screen width
  double target = 0.5;
  bool right = true;  // facing
  bool spawned = false;  // the dropping for this Poop has been left
  bool hidden = false;   // part of a together scene
};

struct AnimEvents {
  bool hatched = false;      // the Hatch clip just finished
  bool dropping = false;     // leave a dropping at drop_x
  double drop_x = 0;
};

inline void anim_start(Anim& a, Clip c, const Pet& p, Rng& rng, int loops = -1) {
  const ClipDef& d = clip_def(p.sp, c);
  a.clip = c;
  a.idx = 0;
  a.t = 0;
  a.loops_left = loops >= 0 ? loops : d.loops;
  a.spawned = false;
  (void)rng;
}
inline const Frame& anim_frame(const Anim& a, Species sp) {
  const ClipDef& d = clip_def(sp, a.clip);
  const int i = std::clamp(a.idx, 0, static_cast<int>(d.f.size()) - 1);
  return d.f[static_cast<std::size_t>(i)];
}
inline bool clip_is_idleish(Clip c) {
  return c == Clip::Idle || c == Clip::Walk || c == Clip::Groom || c == Clip::Sniff || c == Clip::Dig || c == Clip::Burrow || c == Clip::Yawn || c == Clip::Stretch || c == Clip::Sing;
}
inline double walk_speed(Species sp, Clip c) {
  if (c == Clip::Run) return sp == Species::Ferret ? 0.55 : 0.60;
  return sp == Species::Ferret ? 0.24 : 0.21;
}
inline void go_to(Anim& a, const Pet& p, double x, Rng& rng, bool run = false) {
  a.target = std::clamp(x, kXMin, kXMax);
  if (std::fabs(a.target - a.x) < 0.01) return;
  a.right = a.target > a.x;
  anim_start(a, run ? Clip::Run : Clip::Walk, p, rng);
}

// Choose what to do next once a clip has finished.
inline void anim_next(Anim& a, Pet& p, Rng& rng) {
  if (p.stage == Stage::Egg) { anim_start(a, Clip::Egg, p, rng); return; }
  if (p.stage == Stage::Hatching) { anim_start(a, Clip::Hatch, p, rng); return; }
  if (p.asleep) { anim_start(a, Clip::Sleep, p, rng); return; }
  if (p.sick) { anim_start(a, Clip::Sick, p, rng); return; }
  if (p.want_poop) { anim_start(a, Clip::Poop, p, rng); return; }
  const bool happy = p.happiness > 60, low = p.happiness < 30, hungry = p.fullness < 25, sleepy = p.energy < 40;
  struct Opt { Clip c; int w; };
  std::vector<Opt> opts = {{Clip::Idle, 30}, {Clip::Walk, low ? 10 : 24}, {Clip::Groom, 8}, {Clip::Sniff, hungry ? 16 : 6},
                           {p.sp == Species::Ferret ? Clip::Burrow : Clip::Dig, hungry ? 10 : 6}, {Clip::Stretch, 5},
                           {Clip::Yawn, sleepy ? 20 : 4}};
  if (happy) { opts.push_back({Clip::Run, 8}); opts.push_back({Clip::Roll, 5}); opts.push_back({Clip::Sing, 4}); opts.push_back({Clip::Happy, 4}); }
  int total = 0;
  for (auto& o : opts) total += o.w;
  int r = rng.pick(total);
  Clip pick = Clip::Idle;
  for (auto& o : opts) { if (r < o.w) { pick = o.c; break; } r -= o.w; }
  if (pick == Clip::Walk || pick == Clip::Run) {
    double tx = rng.range(kXMin, kXMax);
    if (std::fabs(tx - a.x) < 0.12) tx = a.x < 0.5 ? a.x + 0.2 : a.x - 0.2;
    go_to(a, p, tx, rng, pick == Clip::Run);
    return;
  }
  anim_start(a, pick, p, rng);
}

// Do something right now because of a command.
inline void anim_react(Anim& a, Pet& p, Verb v, Rng& rng) {
  switch (v) {
    case Verb::Feed: anim_start(a, Clip::Eat, p, rng); break;
    case Verb::Play: anim_start(a, rng.pick(2) ? Clip::Roll : Clip::Happy, p, rng); break;
    case Verb::Pet: anim_start(a, Clip::Cheer, p, rng); break;
    case Verb::Bath: anim_start(a, Clip::Bath, p, rng); break;
    case Verb::Heal: anim_start(a, Clip::Heal, p, rng); break;
    case Verb::Sleep: anim_start(a, Clip::Yawn, p, rng); break;
    case Verb::Wake: anim_start(a, Clip::Stretch, p, rng); break;
    case Verb::Clean: break;
  }
}

// dt in ms. Moves the animal and the clip along.
inline void anim_step(Anim& a, Pet& p, double dt, Rng& rng, AnimEvents& ev) {
  if (!p.present()) return;
  // things that interrupt whatever is going on
  if (p.stage == Stage::Hatching && a.clip != Clip::Hatch) anim_start(a, Clip::Hatch, p, rng);
  if (p.stage == Stage::Egg && a.clip != Clip::Egg) anim_start(a, Clip::Egg, p, rng);
  if (p.stage == Stage::Alive) {
    if (p.asleep && a.clip != Clip::Sleep && a.clip != Clip::Yawn) anim_start(a, Clip::Yawn, p, rng);
    if (!p.asleep && a.clip == Clip::Sleep) anim_start(a, Clip::Stretch, p, rng);
    if (p.sick && a.clip != Clip::Sick && a.clip != Clip::Heal) anim_start(a, Clip::Sick, p, rng);
    if (!p.sick && a.clip == Clip::Sick) anim_start(a, Clip::Stretch, p, rng);
  }
  const ClipDef* d = &clip_def(p.sp, a.clip);
  if (d->f.empty()) { anim_next(a, p, rng); return; }
  if (a.clip == Clip::Walk || a.clip == Clip::Run) {
    const double step = walk_speed(p.sp, a.clip) * dt / 1000.0;
    if (std::fabs(a.target - a.x) <= step) { a.x = a.target; anim_next(a, p, rng); return; }
    a.x += a.target > a.x ? step : -step;
  }
  a.t += dt;
  for (int guard = 0; guard < 64; ++guard) {
    d = &clip_def(p.sp, a.clip);
    const Frame& f = d->f[static_cast<std::size_t>(std::clamp(a.idx, 0, static_cast<int>(d->f.size()) - 1))];
    if (a.t < f.ms) break;
    a.t -= f.ms;
    ++a.idx;
    if (a.clip == Clip::Poop && !a.spawned && a.idx >= d->spawn && d->spawn >= 0) {
      a.spawned = true;
      // the animal's tail end is at the left when it faces right
      const double off = (d->dropx - 53.5) * kSpritePx * p.growth() / kHoleW;
      ev.dropping = true;
      ev.drop_x = a.x + (a.right ? off : -off);
    }
    if (a.idx >= static_cast<int>(d->f.size())) {
      a.idx = 0;
      if (d->loops == 0) continue;  // loops until something else ends it
      if (--a.loops_left > 0) continue;
      const Clip done = a.clip;
      if (done == Clip::Hatch) { p.stage = Stage::Alive; ev.hatched = true; }
      if (done == Clip::Poop && !a.spawned) { ev.dropping = true; ev.drop_x = a.x; }
      if (done == Clip::Yawn && p.asleep) anim_start(a, Clip::Sleep, p, rng);
      else anim_next(a, p, rng);
      a.t = 0;
      break;
    }
  }
}

// ------------------------------------------------------------------------------------------------------------------------
// The whole little world: two pets, their animations, the scenes where they meet, the saved state.
// ------------------------------------------------------------------------------------------------------------------------
struct Duo {
  DuoKind kind = DuoKind::None;
  bool approaching = false;  // walking up to each other
  bool playing = false;
  double cx = 0.5;
  int idx = 0;
  double t = 0;
  int loops_left = 0;
  double wait_s = 0;
  double cooldown_s = 25;  // time before another scene may start
};

struct World {
  Pet pet[2];   // [0] ferret, [1] bunny
  Anim anim[2];
  Duo duo;
  Rng rng;
  // window settings that live in the same file
  double win_x = -1, win_y = -1;
  int win_w = 380;
  bool screen_bg = true;  // a pale LCD-green background behind the animals (off = see-through)

  World() : rng(0x1234567ull) { pet[0].sp = Species::Ferret; pet[1].sp = Species::Bunny; }

  static int idx(Species s) { return static_cast<int>(s); }
  [[nodiscard]] bool any() const { return pet[0].present() || pet[1].present(); }
  [[nodiscard]] bool both_alive() const { return pet[0].alive() && pet[1].alive(); }

  // @ferret / @bunny: a new egg. false if that animal already exists.
  bool hatch_new(Species s) {
    Pet& p = pet[idx(s)];
    if (p.present()) return false;
    spawn(p, s, rng);
    Anim& a = anim[idx(s)];
    a = Anim{};
    a.x = s == Species::Ferret ? 0.62 : 0.38;
    a.right = s == Species::Ferret ? false : true;
    anim_start(a, Clip::Egg, p, rng);
    return true;
  }
  bool release(Species s) {
    Pet& p = pet[idx(s)];
    if (!p.present()) return false;
    p = Pet{};
    p.sp = s;
    anim[idx(s)] = Anim{};
    end_duo();
    return true;
  }

  // The pets' needs: seconds of play time.
  void sim(double dt_s, std::string* announce = nullptr) {
    for (auto& p : pet) {
      Events ev;
      advance(p, dt_s, rng, ev);
      if (announce) {
        if (ev.hatching) *announce += p.name + " is hatching! ";
        if (ev.got_sick) *announce += p.name + " is not feeling well. Try @heal. ";
      }
    }
    if (duo.cooldown_s > 0) duo.cooldown_s -= dt_s;
  }

  void end_duo() {
    if (duo.kind == DuoKind::None) return;
    const double c = duo.cx;
    const bool snoozing = duo.kind == DuoKind::Snooze && duo.playing;
    duo = Duo{};
    duo.cooldown_s = 45;
    for (auto& a : anim) a.hidden = false;
    if (duo.kind == DuoKind::None && both_alive() && !snoozing) {
      anim[1].x = std::clamp(c - 0.12, kXMin, kXMax); anim[1].right = true;
      anim[0].x = std::clamp(c + 0.12, kXMin, kXMax); anim[0].right = false;
    }
    for (int i = 0; i < 2; ++i) if (pet[i].present()) anim_next(anim[i], pet[i], rng);
  }

  bool free_for_duo(int i) const {
    const Pet& p = pet[i];
    return p.alive() && !p.sick && !p.asleep && !p.want_poop && clip_is_idleish(anim[i].clip);
  }
  void start_duo(DuoKind k, double cx) {
    duo = Duo{};
    duo.kind = k;
    duo.cx = std::clamp(cx, 0.40, 0.60);
    duo.cooldown_s = 0;
    if (k == DuoKind::Snooze) {
      duo.playing = true;
      duo.cx = std::clamp((anim[0].x + anim[1].x) / 2, 0.40, 0.60);
      begin_duo_frames();
    } else {
      duo.approaching = true;
      go_to(anim[1], pet[1], duo.cx - 0.10, rng);
      go_to(anim[0], pet[0], duo.cx + 0.10, rng);
    }
  }
  void begin_duo_frames() {
    duo.approaching = false;
    duo.playing = true;
    duo.idx = 0;
    duo.t = 0;
    duo.loops_left = duo_def(duo.kind).loops;
    for (auto& a : anim) a.hidden = true;
    // the stat effects of the scene
    for (auto& p : pet) {
      if (!p.alive()) continue;
      if (duo.kind == DuoKind::Chase || duo.kind == DuoKind::Wrestle || duo.kind == DuoKind::Ball) { p.happiness = clampv(p.happiness + 8); p.energy = clampv(p.energy - 4); }
      if (duo.kind == DuoKind::Dance) p.happiness = clampv(p.happiness + 5);
      if (duo.kind == DuoKind::Share) { p.fullness = clampv(p.fullness + 20); p.happiness = clampv(p.happiness + 4); if (p.digest_s < 0) p.digest_s = rng.range(params(p.sp).dig_min, params(p.sp).dig_max); }
    }
  }

  // Both animals do something together: used by @play and @feed with no name, and now and then on their own.
  bool together(Verb v) {
    if (duo.kind != DuoKind::None || !both_alive() || !free_for_duo(0) || !free_for_duo(1)) return false;
    if (v == Verb::Feed) start_duo(DuoKind::Share, rng.range(0.4, 0.6));
    else {
      static const DuoKind plays[] = {DuoKind::Chase, DuoKind::Wrestle, DuoKind::Ball};
      start_duo(plays[rng.pick(3)], rng.range(0.4, 0.6));
    }
    return true;
  }

  // Advance every animation (dt in ms).
  struct Out {
    bool hatched[2] = {false, false};
  };
  Out step(double dt) {
    Out out;
    // duo bookkeeping first
    if (duo.kind != DuoKind::None) {
      const bool ok = both_alive() && !pet[0].sick && !pet[1].sick;
      if (!ok) end_duo();
      else if (duo.kind == DuoKind::Snooze && duo.playing && !(pet[0].asleep && pet[1].asleep)) end_duo();
      else if (duo.kind != DuoKind::Snooze && (pet[0].asleep || pet[1].asleep)) end_duo();
    }
    if (duo.kind == DuoKind::None && both_alive() && pet[0].asleep && pet[1].asleep && !anim[0].hidden) {
      start_duo(DuoKind::Snooze, 0.5);
    }
    if (duo.kind != DuoKind::None && duo.approaching) {
      duo.wait_s += dt / 1000.0;
      const bool there = std::fabs(anim[1].x - (duo.cx - 0.10)) < 0.02 && std::fabs(anim[0].x - (duo.cx + 0.10)) < 0.02;
      if (there || duo.wait_s > 14) { anim[1].x = duo.cx - 0.10; anim[0].x = duo.cx + 0.10; begin_duo_frames(); }
    }
    if (duo.kind != DuoKind::None && duo.playing) {
      const DuoDef& d = duo_def(duo.kind);
      duo.t += dt;
      for (int guard = 0; guard < 64; ++guard) {
        const Frame& f = d.f[static_cast<std::size_t>(std::clamp(duo.idx, 0, static_cast<int>(d.f.size()) - 1))];
        if (duo.t < f.ms) break;
        duo.t -= f.ms;
        if (++duo.idx >= static_cast<int>(d.f.size())) {
          if (d.loop_from >= 0) { duo.idx = d.loop_from; continue; }
          if (--duo.loops_left > 0) { duo.idx = 0; continue; }
          end_duo();
          break;
        }
      }
    }
    for (int i = 0; i < 2; ++i) {
      Pet& p = pet[i];
      if (!p.present()) continue;
      Anim& a = anim[i];
      if (a.hidden) continue;
      AnimEvents ev;
      if (duo.approaching && (a.clip == Clip::Idle || a.clip == Clip::Groom)) go_to(a, p, i == 1 ? duo.cx - 0.10 : duo.cx + 0.10, rng);
      anim_step(a, p, dt, rng, ev);
      if (ev.hatched) out.hatched[i] = true;
      if (ev.dropping) drop(p, ev.drop_x, rng);
    }
    // sometimes the two just meet up
    if (duo.kind == DuoKind::None && duo.cooldown_s <= 0 && both_alive() && free_for_duo(0) && free_for_duo(1) && rng.uni() < dt / 1000.0 * 0.04) {
      if (pet[0].happiness > 80 && pet[1].happiness > 80 && rng.pick(3) == 0) start_duo(DuoKind::Dance, rng.range(0.4, 0.6));
      else if (pet[0].happiness > 35 && pet[1].happiness > 35) together(Verb::Play);
      duo.cooldown_s = duo.kind == DuoKind::None ? 20 : 0;
    }
    return out;
  }

  // Run a command on one pet or both. Returns the lines to say.
  std::string act(Verb v, int which /*0 ferret, 1 bunny, -1 all*/) {
    std::string said;
    auto add = [&](const std::string& s) { if (!said.empty()) said += '\n'; said += s; };
    std::vector<int> targets;
    for (int i = 0; i < 2; ++i) if ((which < 0 || which == i) && pet[i].present()) targets.push_back(i);
    if (targets.empty()) return "No pet yet. Type @ferret or @bunny to get an egg.";
    // together: one scene for both of them
    if (which < 0 && targets.size() == 2 && (v == Verb::Play || v == Verb::Feed)) {
      Pet a = pet[0], b = pet[1];
      Rng probe = rng;
      const Res ra = do_verb(a, v, probe), rb = do_verb(b, v, probe);
      if (ra == Res::Ok && rb == Res::Ok && together(v)) {
        if (v == Verb::Feed) { for (auto& p : pet) { p.fullness = clampv(p.fullness + 30); p.happiness = clampv(p.happiness + 3); } add(pet[0].name + " and " + pet[1].name + " share a snack."); }
        else add(pet[0].name + " and " + pet[1].name + " play together.");
        return said;
      }
    }
    for (int i : targets) {
      Pet& p = pet[i];
      const Res r = do_verb(p, v, rng);
      add(reply(p, v, r));
      if (r != Res::Ok) continue;
      if (duo.kind != DuoKind::None && v != Verb::Clean) end_duo();
      if (v == Verb::Clean) continue;
      if (v == Verb::Sleep) p.sleep_min = 180;
      anim_react(anim[i], p, v, rng);
    }
    return said;
  }
};

// ------------------------------------------------------------------------------------------------------------------------
// Saved state: simple "key=value" lines.
// ------------------------------------------------------------------------------------------------------------------------
inline std::string serialize(const World& w) {
  Out o;
  o << "version=1\nwin_x=" << w.win_x << "\nwin_y=" << w.win_y << "\nwin_w=" << w.win_w << "\nscreen_bg=" << (w.screen_bg ? 1 : 0) << "\n";
  for (int i = 0; i < 2; ++i) {
    const Pet& p = w.pet[i];
    const std::string k = species_name(p.sp);
    o << k << ".stage=" << static_cast<int>(p.stage) << "\n";
    if (!p.present()) continue;
    o << k << ".name=" << p.name << "\n"
      << k << ".hatch_s=" << p.hatch_s << "\n" << k << ".fullness=" << p.fullness << "\n" << k << ".happiness=" << p.happiness << "\n"
      << k << ".clean=" << p.clean << "\n" << k << ".energy=" << p.energy << "\n" << k << ".age_s=" << p.age_s << "\n"
      << k << ".digest_s=" << p.digest_s << "\n" << k << ".asleep=" << (p.asleep ? 1 : 0) << "\n" << k << ".sick=" << (p.sick ? 1 : 0) << "\n"
      << k << ".bad_s=" << p.bad_s << "\n" << k << ".sleep_s=" << p.sleep_s << "\n" << k << ".sleep_min=" << p.sleep_min << "\n"
      << k << ".want_poop=" << (p.want_poop ? 1 : 0) << "\n" << k << ".droppings=";
    for (std::size_t j = 0; j < p.droppings.size(); ++j) o << (j ? "," : "") << p.droppings[j];
    o << "\n";
  }
  return o.s;
}

inline std::string clean_name(std::string n) {
  std::string out;
  for (const char ch : n) { const auto c = static_cast<unsigned char>(ch); if (c >= 32 && c != 127 && c != '<' && c != '>') out += static_cast<char>(c); }
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (out.size() > 16) out.resize(16);
  return out;
}

inline World parse_state(std::string_view text, std::uint64_t seed = 0x1234567ull) {
  World w;
  w.rng = Rng(seed);
  std::size_t pos = 0;
  auto num = [](const std::string& v, double d) { char* e = nullptr; const double x = std::strtod(v.c_str(), &e); return e == v.c_str() ? d : x; };
  while (pos < text.size()) {
    std::size_t nl = text.find('\n', pos);
    if (nl == std::string_view::npos) nl = text.size();
    std::string line(text.substr(pos, nl - pos));
    pos = nl + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    if (k == "win_x") { w.win_x = num(v, -1); continue; }
    if (k == "win_y") { w.win_y = num(v, -1); continue; }
    if (k == "win_w") { w.win_w = std::clamp(static_cast<int>(num(v, 380)), 160, 1600); continue; }
    if (k == "screen_bg") { w.screen_bg = v == "1"; continue; }
    const auto dot = k.find('.');
    if (dot == std::string::npos) continue;
    const std::string who = k.substr(0, dot), f = k.substr(dot + 1);
    const int i = who == "ferret" ? 0 : who == "bunny" ? 1 : -1;
    if (i < 0) continue;
    Pet& p = w.pet[i];
    if (f == "stage") {
      const int s = static_cast<int>(num(v, 0));
      p.stage = s >= 1 && s <= 3 ? static_cast<Stage>(s) : Stage::Absent;
      if (p.name.empty()) p.name = default_name(p.sp);
    } else if (f == "name") { const auto n = clean_name(v); p.name = n.empty() ? default_name(p.sp) : n; }
    else if (f == "hatch_s") p.hatch_s = std::clamp(num(v, 0), 0.0, 3600.0);
    else if (f == "fullness") p.fullness = clampv(num(v, 70));
    else if (f == "happiness") p.happiness = clampv(num(v, 70));
    else if (f == "clean") p.clean = clampv(num(v, 100));
    else if (f == "energy") p.energy = clampv(num(v, 90));
    else if (f == "age_s") p.age_s = std::max(0.0, num(v, 0));
    else if (f == "digest_s") p.digest_s = num(v, -1);
    else if (f == "asleep") p.asleep = v == "1";
    else if (f == "sick") p.sick = v == "1";
    else if (f == "bad_s") p.bad_s = std::max(0.0, num(v, 0));
    else if (f == "sleep_s") p.sleep_s = std::max(0.0, num(v, 0));
    else if (f == "sleep_min") p.sleep_min = std::max(0.0, num(v, 0));
    else if (f == "want_poop") p.want_poop = v == "1";
    else if (f == "droppings") {
      std::size_t at = 0;
      while (at <= v.size() && static_cast<int>(p.droppings.size()) < kMaxDroppings) {
        std::size_t cm = v.find(',', at);
        if (cm == std::string::npos) cm = v.size();
        const std::string t = v.substr(at, cm - at);
        if (!t.empty()) p.droppings.push_back(std::clamp(num(t, 0.5), 0.05, 0.95));
        at = cm + 1;
      }
    }
  }
  for (int i = 0; i < 2; ++i) {
    Pet& p = w.pet[i];
    if (!p.present()) continue;
    if (p.stage == Stage::Hatching) p.stage = Stage::Alive;  // hatched before it was last saved
    Anim& a = w.anim[i];
    a = Anim{};
    a.x = i == 0 ? 0.62 : 0.38;
    a.right = i == 1;
    anim_start(a, p.stage == Stage::Egg ? Clip::Egg : p.asleep ? Clip::Sleep : Clip::Idle, p, w.rng);
  }
  return w;
}

}  // namespace gatchi
