#pragma once
// Tracks what the server has told the client about the current dream: where the camera is and
// which avatars are around. Fed with raw inbound wire lines; no I/O, fully unit-testable.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace furn {

struct Avatar {
  std::uint32_t uid = 0;
  int x = 0, y = 0;
  unsigned frame = 0;
  std::string name;  ///< display name ("Bad Wolf")
  std::string rest;  ///< raw bytes after the frame in the create line (name, colours, flags)
};

class World {
 public:
  /// Feed one server->client line (wire origin only).
  void feed(std::string_view line);
  void reset();
  /// "]c" + one letter + a map file name (e.g. "]ccmarbled.pcx"): the server starts sending a new map. It comes
  /// before the avatars of the new map, unlike "]q <name> <id>", which arrives after them.
  [[nodiscard]] static bool is_map_change(std::string_view line) {
    if (line.size() < 5 || line[0] != ']' || line[1] != 'c') return false;
    const auto name = line.substr(3);
    return name.find('.') != std::string_view::npos && name.find(' ') == std::string_view::npos;
  }

  [[nodiscard]] std::optional<std::pair<int, int>> camera() const { return camera_; }
  [[nodiscard]] std::vector<Avatar> avatars() const;
  [[nodiscard]] const Avatar* find_uid(std::uint32_t uid) const;
  /// Finds by name. `prefix` = match the start of the name instead of the whole name.
  /// Spaces and '|' are equivalent; the comparison is case-insensitive.
  [[nodiscard]] const Avatar* find_name(std::string_view name, bool prefix) const;
  /// The create-line for an avatar at its currently known position, ready to send to the client.
  [[nodiscard]] std::string create_line(std::uint32_t uid) const;
  [[nodiscard]] static std::string camera_line(int x, int y);

 private:
  std::map<std::uint32_t, Avatar> avatars_;
  std::optional<std::pair<int, int>> camera_;
};

}  // namespace furn
