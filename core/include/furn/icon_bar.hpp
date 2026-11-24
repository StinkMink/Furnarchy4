#pragma once
// Layout and hit-testing for the module icon bar (the Furnarchy "skin"). Pure geometry so it can be
// unit tested; the Win32 layer only draws what this computes.
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace furn {

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  [[nodiscard]] bool contains(int px, int py) const noexcept {
    return px >= x && py >= y && px < x + w && py < y + h;
  }
  friend bool operator==(const Rect&, const Rect&) = default;
};

enum class Anchor { TopLeft, TopRight, BottomLeft, BottomRight };

struct IconBarStyle {
  int icon = 32;        ///< icon edge in pixels
  int gap = 4;          ///< space between icons
  int pad = 4;          ///< padding inside the bar
  int label_height = 16;///< reserved row under the icons for the hovered module's name
  int margin_x = 8;     ///< distance from the anchored corner of the client area
  int margin_y = 8;
  Anchor anchor = Anchor::TopRight;
  int columns = 0;      ///< 0 = single row; otherwise wrap after this many icons
  int opacity = 230;    ///< 0..255 (enabled icons)
  /// Reads skin.ini keys: anchor, icon, gap, margin_x, margin_y, columns, opacity.
  [[nodiscard]] static IconBarStyle from_ini_text(std::string_view ini_text);
};

class IconBarLayout {
 public:
  IconBarLayout(IconBarStyle style, std::size_t count);

  [[nodiscard]] int width() const noexcept { return w_; }
  [[nodiscard]] int height() const noexcept { return h_; }
  [[nodiscard]] const std::vector<Rect>& icons() const noexcept { return icons_; }
  [[nodiscard]] Rect label_rect() const noexcept { return label_; }
  /// Index of the icon under (x,y) in bar coordinates.
  [[nodiscard]] std::optional<std::size_t> hit_test(int x, int y) const noexcept;
  /// Top-left of the bar inside a client area of the given size.
  [[nodiscard]] Rect place(int client_w, int client_h) const noexcept;

 private:
  IconBarStyle style_;
  std::vector<Rect> icons_;
  Rect label_{};
  int w_ = 0, h_ = 0;
};

/// Default colour (0xRRGGBB) for a module's generated icon, stable per name.
[[nodiscard]] unsigned default_icon_color(std::string_view name) noexcept;
/// One or two letters used on a generated icon ("AFK" -> "A", "Idle Hands" -> "IH").
[[nodiscard]] std::string default_icon_letters(std::string_view name);

}  // namespace furn
