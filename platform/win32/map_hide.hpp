#pragma once
// Hides the floor or wall layer by blanking the client's own map arrays (and restoring them afterwards).
// The 2017 client is a GDI software renderer whose draw routines are inlined, so there is no single call to switch
// off; instead we edit the tile data it draws from. While a layer is hidden, tiles the server sends are kept and
// blanked again, so the real values come back when the layer is shown.
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace furn::win {

struct MapAddrs {
  std::uint32_t floor_rows = 0, wall_rows = 0;  ///< arrays of per-column pointers to 16-bit tile ids
  std::uint32_t cols = 0, rows = 0;             ///< int: number of columns / tiles per column
  std::uint32_t floor_loaded = 0;               ///< (unused now; blank is always tile 0)
  std::uint32_t refresh_fn = 0;                 ///< client scene refresh (edx = 0); optional
  std::uint32_t object_rows = 0;                ///< per-column pointers to the object (item) layer
  std::uint32_t invalidate_fn = 0;              ///< marks the whole 640x480 view dirty (no arguments)
  std::uint32_t wall_rows2 = 0;                 ///< second wall array (walls come in pairs, pointers 8 bytes apart)
  std::uint32_t object_rows2 = 0;               ///< a second object-type layer (its own art list); hidden with the items
  [[nodiscard]] bool floors_ok() const { return floor_rows && cols && rows; }
  [[nodiscard]] bool objects_ok() const { return object_rows && cols && rows; }
  [[nodiscard]] bool walls_ok() const { return wall_rows && cols && rows; }
};

class MapHide {
 public:
  void configure(const MapAddrs& a) { a_ = a; }
  [[nodiscard]] const MapAddrs& addrs() const { return a_; }
  /// show=false hides. Returns false (and says why) when it can't.
  bool set_floors(bool show, std::string* why) { return set(floors_, a_.floor_rows, show, 4, why); }
  bool set_walls(bool show, std::string* why) {
    const bool a = set(walls_, a_.wall_rows, show, 8, why);
    if (a_.wall_rows2) set(walls2_, a_.wall_rows2, show, 8, nullptr);
    return a;
  }
  bool set_objects(bool show, std::string* why) {
    const bool a = set(objects_, a_.object_rows, show, 4, why);
    if (a_.object_rows2) set(objects2_, a_.object_rows2, show, 4, nullptr);
    return a;
  }
  [[nodiscard]] bool objects_hidden() const { return objects_.hidden; }
  [[nodiscard]] bool floors_hidden() const { return floors_.hidden; }
  [[nodiscard]] bool walls_hidden() const { return walls_.hidden; }
  /// Call every so often: re-blanks tiles that changed while a layer is hidden.
  void tick();
  /// Puts everything back (called on exit and when the dream changes size).
  void restore_all();

 private:
  struct Layer {
    bool hidden = false;
    std::uint16_t blank = 0;
    unsigned step = 4;                 // bytes between column pointers
    int cols = 0, rows = 0;
    std::vector<std::uint16_t> saved;  // kMax*kMax real values
    std::vector<std::uint8_t> have;    // 1 where saved[] holds a real value
  };
  bool set(Layer& l, std::uint32_t rows_addr, bool show, unsigned step, std::string* why);
  bool reblank(Layer& l, std::uint32_t rows_addr);
  void put_back(Layer& l, std::uint32_t rows_addr);
  bool dims(int& c, int& r) const;
  void refresh() const;
  MapAddrs a_;
  Layer floors_, walls_, walls2_, objects_, objects2_;
};

}  // namespace furn::win
