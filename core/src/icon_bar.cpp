#include "furn/icon_bar.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "furn/ini.hpp"
#include "furn/text.hpp"

namespace furn {

IconBarStyle IconBarStyle::from_ini_text(std::string_view ini_text) {
  const IniFile ini = IniFile::parse(ini_text);
  IconBarStyle s;
  const std::string a = text::to_lower(ini.get_or("anchor", "topright"));
  if (a == "topleft") s.anchor = Anchor::TopLeft;
  else if (a == "bottomleft") s.anchor = Anchor::BottomLeft;
  else if (a == "bottomright") s.anchor = Anchor::BottomRight;
  else s.anchor = Anchor::TopRight;
  auto clamp_int = [&](const char* key, int& out, int lo, int hi) {
    if (const auto v = ini.get_int(key)) out = static_cast<int>(std::clamp<long>(*v, lo, hi));
  };
  clamp_int("icon", s.icon, 16, 96);
  clamp_int("gap", s.gap, 0, 32);
  clamp_int("margin_x", s.margin_x, 0, 400);
  clamp_int("margin_y", s.margin_y, 0, 400);
  clamp_int("columns", s.columns, 0, 32);
  clamp_int("opacity", s.opacity, 32, 255);
  return s;
}

IconBarLayout::IconBarLayout(IconBarStyle style, std::size_t count) : style_(style) {
  const std::size_t n = count == 0 ? 0 : count;
  const std::size_t per_row = style_.columns > 0 ? static_cast<std::size_t>(style_.columns) : std::max<std::size_t>(n, 1);
  const std::size_t cols = std::min(n, per_row);
  const std::size_t rows = n == 0 ? 0 : (n + per_row - 1) / per_row;
  for (std::size_t i = 0; i < n; ++i) {
    const int c = static_cast<int>(i % per_row), r = static_cast<int>(i / per_row);
    icons_.push_back({style_.pad + c * (style_.icon + style_.gap), style_.pad + r * (style_.icon + style_.gap),
                      style_.icon, style_.icon});
  }
  if (n == 0) return;
  w_ = style_.pad * 2 + static_cast<int>(cols) * style_.icon + (static_cast<int>(cols) - 1) * style_.gap;
  const int icons_h = style_.pad * 2 + static_cast<int>(rows) * style_.icon + (static_cast<int>(rows) - 1) * style_.gap;
  label_ = {style_.pad, icons_h - style_.pad + 2, w_ - style_.pad * 2, style_.label_height};
  h_ = label_.y + label_.h + 2;
}

std::optional<std::size_t> IconBarLayout::hit_test(int x, int y) const noexcept {
  for (std::size_t i = 0; i < icons_.size(); ++i)
    if (icons_[i].contains(x, y)) return i;
  return std::nullopt;
}

Rect IconBarLayout::place(int cw, int ch) const noexcept {
  Rect r{0, 0, w_, h_};
  const bool right = style_.anchor == Anchor::TopRight || style_.anchor == Anchor::BottomRight;
  const bool bottom = style_.anchor == Anchor::BottomLeft || style_.anchor == Anchor::BottomRight;
  r.x = right ? cw - w_ - style_.margin_x : style_.margin_x;
  r.y = bottom ? ch - h_ - style_.margin_y : style_.margin_y;
  r.x = std::max(r.x, 0);
  r.y = std::max(r.y, 0);
  return r;
}

unsigned default_icon_color(std::string_view name) noexcept {
  // FNV-1a -> a hue, rendered at fixed saturation/value for readable white text.
  unsigned h = 2166136261u;
  for (const char c : name) h = (h ^ static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(c)))) * 16777619u;
  const double hue = static_cast<double>(h % 360u);
  const double s = 0.55, v = 0.62;
  const double c = v * s, hp = hue / 60.0;
  const double xx = c * (1.0 - std::abs(std::fmod(hp, 2.0) - 1.0));
  double r = 0, g = 0, b = 0;
  if (hp < 1) { r = c; g = xx; }
  else if (hp < 2) { r = xx; g = c; }
  else if (hp < 3) { g = c; b = xx; }
  else if (hp < 4) { g = xx; b = c; }
  else if (hp < 5) { r = xx; b = c; }
  else { r = c; b = xx; }
  const double m = v - c;
  auto q = [&](double f) { return static_cast<unsigned>((f + m) * 255.0 + 0.5); };
  return (q(r) << 16) | (q(g) << 8) | q(b);
}

std::string default_icon_letters(std::string_view name) {
  std::string out;
  bool start = true;
  for (const char c : name) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      if (start && out.size() < 2) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
      start = false;
    } else {
      start = true;
    }
  }
  if (out.empty()) out = "?";
  return out;
}

}  // namespace furn
