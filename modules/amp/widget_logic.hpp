#pragma once
// The now-playing widget: a small card with the title and artist, styled like the one in the OBS Spotify
// overlay plugin (separate title/artist fonts, background colour or a picture cropped from the top-left corner,
// optional vertical layout). This header holds the settings and the layout; the drawing is in amp.cpp.
#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <string>

namespace amp {

struct Widget {
  std::string title_font = "Segoe UI", artist_font = "Segoe UI";
  int title_size = 18, artist_size = 14;          // pixels
  bool title_bold = true, artist_bold = false;
  unsigned title_color = 0xFFFFFF, artist_color = 0xB3B3B3, bg_color = 0x181818;  // 0xRRGGBB
  std::string bg_image;                           // path; empty = none
  bool vertical = false;                          // stacked, centred text on a taller card
  int width = 300, height = 84, padding = 12;
  int align = 0;                                  // text alignment: 0 left, 1 centre, 2 right
  int text_x = 0, text_y = 0;                     // nudges the text block from its default spot
  bool show_art = true, art_right = false;        // album art, left (default) or right of the text
  int art_size = 0;                               // square, pixels; 0 = fit the card
  int art_x = 0, art_y = 0;                       // nudges the album art from its default spot (dragged in the editor)
  int artist_x = 0, artist_y = 0;                 // extra nudge for the artist line only (Ctrl+drag)
  bool close_show = true;                         // the close button on the card
  int close_x = -1, close_y = -1;                 // its position on the card; -1 = default top-right corner
  int close_size = 18;                            // square, pixels
  std::string close_image;                        // picture for the button; empty = the built-in X
  bool pinned = false;                            // widget window stays above other windows
  bool shown = false;                             // widget window is open
  int win_x = 120, win_y = 120;                   // widget window position (screen)
};

inline int clamp_int(int v, int lo, int hi) { return std::min(hi, std::max(lo, v)); }

/// Keeps every value in a sane range (settings files are user-editable).
inline void normalize(Widget& w) {
  w.title_size = clamp_int(w.title_size, 8, 64);
  w.artist_size = clamp_int(w.artist_size, 8, 64);
  w.width = clamp_int(w.width, 120, 900);
  w.height = clamp_int(w.height, 40, 400);
  w.padding = clamp_int(w.padding, 0, 60);
  w.align = clamp_int(w.align, 0, 2);
  w.text_x = clamp_int(w.text_x, -300, 300);
  w.text_y = clamp_int(w.text_y, -200, 200);
  w.art_size = w.art_size <= 0 ? 0 : clamp_int(w.art_size, 16, 400);
  w.art_x = clamp_int(w.art_x, -900, 900);
  w.art_y = clamp_int(w.art_y, -400, 400);
  w.artist_x = clamp_int(w.artist_x, -900, 900);
  w.artist_y = clamp_int(w.artist_y, -400, 400);
  w.close_size = clamp_int(w.close_size, 10, 64);
  w.close_x = clamp_int(w.close_x, -1, 900);
  w.close_y = clamp_int(w.close_y, -1, 400);
  w.win_x = clamp_int(w.win_x, -30000, 30000);
  w.win_y = clamp_int(w.win_y, -30000, 30000);
  w.title_color &= 0xFFFFFF;
  w.artist_color &= 0xFFFFFF;
  w.bg_color &= 0xFFFFFF;
  if (w.title_font.empty()) w.title_font = "Segoe UI";
  if (w.artist_font.empty()) w.artist_font = "Segoe UI";
}

inline std::string serialize(const Widget& w) {
  std::ostringstream o;
  o << "title_font=" << w.title_font << "\nartist_font=" << w.artist_font << "\ntitle_size=" << w.title_size
    << "\nartist_size=" << w.artist_size << "\ntitle_bold=" << w.title_bold << "\nartist_bold=" << w.artist_bold
    << "\ntitle_color=" << w.title_color << "\nartist_color=" << w.artist_color << "\nbg_color=" << w.bg_color
    << "\nbg_image=" << w.bg_image << "\nvertical=" << w.vertical << "\nwidth=" << w.width << "\nheight=" << w.height
    << "\npadding=" << w.padding << "\nalign=" << w.align << "\ntext_x=" << w.text_x << "\ntext_y=" << w.text_y
    << "\nshow_art=" << w.show_art << "\nart_right=" << w.art_right << "\nart_size=" << w.art_size << "\npinned=" << w.pinned
    << "\nart_x=" << w.art_x << "\nart_y=" << w.art_y << "\nartist_x=" << w.artist_x << "\nartist_y=" << w.artist_y
    << "\nclose_show=" << w.close_show << "\nclose_x=" << w.close_x << "\nclose_y=" << w.close_y << "\nclose_size=" << w.close_size
    << "\nclose_image=" << w.close_image << "\nshown=" << w.shown << "\nwin_x=" << w.win_x << "\nwin_y=" << w.win_y << "\n";
  return o.str();
}

inline Widget parse(const std::string& text) {
  Widget w;
  bool has_align = false;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    const long n = std::strtol(v.c_str(), nullptr, 10);
    if (k == "title_font") w.title_font = v;
    else if (k == "artist_font") w.artist_font = v;
    else if (k == "title_size") w.title_size = static_cast<int>(n);
    else if (k == "artist_size") w.artist_size = static_cast<int>(n);
    else if (k == "title_bold") w.title_bold = n != 0;
    else if (k == "artist_bold") w.artist_bold = n != 0;
    else if (k == "title_color") w.title_color = static_cast<unsigned>(n);
    else if (k == "artist_color") w.artist_color = static_cast<unsigned>(n);
    else if (k == "bg_color") w.bg_color = static_cast<unsigned>(n);
    else if (k == "bg_image") w.bg_image = v;
    else if (k == "vertical") w.vertical = n != 0;
    else if (k == "width") w.width = static_cast<int>(n);
    else if (k == "height") w.height = static_cast<int>(n);
    else if (k == "padding") w.padding = static_cast<int>(n);
    else if (k == "align") { w.align = static_cast<int>(n); has_align = true; }
    else if (k == "text_x") w.text_x = static_cast<int>(n);
    else if (k == "text_y") w.text_y = static_cast<int>(n);
    else if (k == "show_art") w.show_art = n != 0;
    else if (k == "art_right") w.art_right = n != 0;
    else if (k == "art_size") w.art_size = static_cast<int>(n);
    else if (k == "art_x") w.art_x = static_cast<int>(n);
    else if (k == "art_y") w.art_y = static_cast<int>(n);
    else if (k == "artist_x") w.artist_x = static_cast<int>(n);
    else if (k == "artist_y") w.artist_y = static_cast<int>(n);
    else if (k == "close_show") w.close_show = n != 0;
    else if (k == "close_x") w.close_x = static_cast<int>(n);
    else if (k == "close_y") w.close_y = static_cast<int>(n);
    else if (k == "close_size") w.close_size = static_cast<int>(n);
    else if (k == "close_image") w.close_image = v;
    else if (k == "pinned") w.pinned = n != 0;
    else if (k == "shown") w.shown = n != 0;
    else if (k == "win_x") w.win_x = static_cast<int>(n);
    else if (k == "win_y") w.win_y = static_cast<int>(n);
  }
  if (!has_align && w.vertical) w.align = 1;  // older settings: vertical meant centred
  normalize(w);
  return w;
}

struct Box { int x = 0, y = 0, w = 0, h = 0; };
struct Layout {
  Box art, title, artist, close;
  bool has_art = false, has_close = false;
  int align = 0;
};

/// Where the album art and the title/artist lines go inside the card.
/// Horizontal: art on the left (or right), text beside it, the text block centred vertically.
/// Vertical: art on top, centred, with the text underneath.
/// The text nudge (text_x, text_y) is applied last, so it can move the text anywhere on the card.
inline Layout layout(const Widget& w, bool art_available = false) {
  Layout l;
  l.align = w.align;
  l.has_art = w.show_art && art_available;
  const int p = w.padding;
  const int th = w.title_size + 6, ah = w.artist_size + 6, gap = 2;
  const int block = th + gap + ah;
  const int max_art = std::max(16, std::min(w.width - 2 * p, w.height - 2 * p));
  int x0 = p, x1 = w.width - p, top = std::max(p / 2, (w.height - block) / 2);
  if (l.has_art) {
    if (w.vertical) {
      const int art = w.art_size > 0 ? w.art_size : std::max(16, std::min(max_art, w.height - 2 * p - block - 6));
      l.art = {(w.width - art) / 2, p, art, art};
      top = p + art + 6;
    } else {
      const int art = w.art_size > 0 ? w.art_size : max_art;
      l.art = {w.art_right ? w.width - p - art : p, std::max(0, (w.height - art) / 2), art, art};
      if (w.art_right) x1 = l.art.x - p; else x0 = l.art.x + art + p;
    }
  } else if (w.vertical) {
    top = std::max(p, (w.height - block) / 2);
  }
  const int inner_w = std::max(10, x1 - x0);
  l.title = {x0 + w.text_x, top + w.text_y, inner_w, th};
  l.artist = {x0 + w.text_x + w.artist_x, top + w.text_y + th + gap + w.artist_y, inner_w, ah};
  l.art.x += w.art_x;
  l.art.y += w.art_y;
  l.has_close = w.close_show;
  l.close = {w.close_x >= 0 ? w.close_x : w.width - w.close_size - 4, w.close_y >= 0 ? w.close_y : 4, w.close_size, w.close_size};
  return l;
}

}  // namespace amp
