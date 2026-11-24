#pragma once
// Dream Locator: the protocol parsing and compass geometry, ported from DreamLoc.dll
// (Furnarchy 2 module "Dream Locator v1.0", (c)2007 Mercenary Enclave Productions).
//
// The server labels places on the map with dream names:  ]s <x:2><y:2>1 <name> [caption]
// and removes a label with                                ]t <x:2><y:2>
// A new dream / map (]q name id  or  ;mapfile) clears everything. The camera is   @<x:2><y:2>.
#include <algorithm>
#include <cmath>
#include <optional>
#include <regex>
#include <string>
#include <vector>

namespace dreamloc {

/// Two base-95 digits (chars 32..126), as the original: a*95 + b - 3072.
inline int b95x2(const std::string& s, std::size_t at = 0) {
  if (s.size() < at + 2) return 0;
  return static_cast<unsigned char>(s[at]) * 95 + static_cast<unsigned char>(s[at + 1]) - 0xC00;
}

struct Dream {
  std::string name;     ///< wire name ('|' for spaces)
  std::string caption;  ///< wire caption, may be empty
  std::string coords;   ///< the four raw coordinate characters (identifies the label)
  int x = 0, y = 0;
};

inline std::string spaced(std::string s) {
  for (auto& c : s) if (c == '|') c = ' ';
  return s;
}

/// "furc://name" or "furc://name:caption" (wire spelling).
inline std::string make_url(const Dream& d) {
  return "furc://" + d.name + (d.caption.empty() ? "" : ":" + d.caption);
}

/// The Location column text, as the original showed it: "(2x,y)".
inline std::string location_text(const Dream& d) { return "(" + std::to_string(d.x * 2) + "," + std::to_string(d.y) + ")"; }

inline std::optional<Dream> parse_dream(const std::string& line) {
  // ]s xxyy 1 name [caption]  (captioned form; the space after the 1 is optional)  or the old  ]s xxyy name
  static const std::regex re2(R"(^\]s([\x20-\x7E]{2})([\x20-\x7E]{2})1 ?([\x21-\x3B=\x3F-\x7E]+)(?: (.*))?$)");
  static const std::regex re1(R"(^\]s([\x20-\x7E]{2})([\x20-\x7E]{2}) ?([\x21-\x3B=\x3F-\x7E]+)(?: (.*))?$)");
  std::smatch m;
  if (!std::regex_match(line, m, re2) && !std::regex_match(line, m, re1)) return std::nullopt;
  Dream d;
  d.coords = m[1].str() + m[2].str();
  d.x = b95x2(m[1].str());
  d.y = b95x2(m[2].str());
  d.name = m[3].str();
  d.caption = m[4].matched ? m[4].str() : "";
  return d;
}

/// ]t xxyy -> the four raw coordinate characters.
inline std::optional<std::string> parse_clear(const std::string& line) {
  static const std::regex re(R"(^\]t([\x20-\x7E]{2})([\x20-\x7E]{2})$)");
  std::smatch m;
  if (!std::regex_match(line, m, re)) return std::nullopt;
  return m[1].str() + m[2].str();
}

/// A new dream is loading (]q name id) or a new map file was selected (;file): forget all labels.
inline bool is_reset(const std::string& line) {
  static const std::regex re(R"(^\]q (.+) ([0-9]+)$)");
  return (!line.empty() && line[0] == ';' && line.size() > 1) || std::regex_match(line, re);
}

struct Pos { int x = 0, y = 0; };

/// Where a map tile sits on screen, in pixels (64 wide, rows 16 apart, odd rows shifted half a tile left).
inline Pos tile_px(int x, int y) { return {x * 64 - ((y & 1) != 0 ? 32 : 0), y * 16}; }
/// @xxyy (camera set) or @xxyyxxyy (tween: the destination comes first).
inline std::optional<Pos> parse_camera(const std::string& line) {
  static const std::regex re(R"(^@([\x20-\x7E]{2})([\x20-\x7E]{2}))");
  std::smatch m;
  if (!std::regex_search(line, m, re)) return std::nullopt;
  return Pos{b95x2(m[1].str()), b95x2(m[2].str())};
}

struct Compass {
  bool valid = false;  ///< false when you are on the target
  double ux = 0, uy = 0;  ///< unit vector from you towards the target (screen space, y down)
  long distance = 0;      ///< in 32-pixel steps
};

/// The original's isometric maths. Rows are 16 px apart, columns 62 px; odd rows are shifted 31 px.
inline Compass compute(Pos target, Pos you) {
  const auto px = [](Pos p, int shift) { return p.x * 62 + 62 - ((p.y & 1) ? shift : 0); };
  const double tx = px(target, 31), ty = target.y * 16 + 16;
  const double yx = px(you, 31), yy = you.y * 16 + 16 - 8;
  Compass c;
  if (target.x == you.x && target.y == you.y) return c;
  const double dx = tx - yx, dy = ty - yy, dist = std::sqrt(dx * dx + dy * dy);
  if (dist <= 0) return c;
  c.valid = true;
  c.ux = dx / dist;
  c.uy = dy / dist;
  c.distance = std::lround(dist / 32.0 + 0.5);
  return c;
}

/// Favorites file: one "name<TAB>url" per line.
struct Favorite { std::string name, url; };
inline std::string serialize(const std::vector<Favorite>& v) {
  std::string o;
  for (const auto& f : v) o += f.name + '\t' + f.url + '\n';
  return o;
}
inline std::vector<Favorite> parse_favorites(const std::string& t) {
  std::vector<Favorite> v;
  std::size_t pos = 0;
  while (pos < t.size()) {
    auto nl = t.find('\n', pos);
    if (nl == std::string::npos) nl = t.size();
    std::string l = t.substr(pos, nl - pos);
    pos = nl + 1;
    if (!l.empty() && l.back() == '\r') l.pop_back();
    const auto tab = l.find('\t');
    if (tab == std::string::npos || tab == 0) continue;
    v.push_back({l.substr(0, tab), l.substr(tab + 1)});
  }
  return v;
}

}  // namespace dreamloc
