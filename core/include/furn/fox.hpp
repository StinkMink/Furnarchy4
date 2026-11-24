#pragma once
// Furcadia art files: the FOX5 container the 2017 client uses (an LZMA-compressed index followed by LZMA-compressed 32-bit frames)
// and a small LZMA decoder to read it. Pixel layout of a frame (4 bytes): A, B, C, D.
//   A == 0            transparent
//   D != 0            a fixed colour: R=B, G=C, B=D
//   D == 0            recolourable: B is the shade (24 steps, lightest = 192) and C is the segment code (see furc_art.hpp);
//                     B == 0 && C == 255 is the black outline.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace furn::fox {

/// Decodes one LZMA "alone" stream (13-byte header: properties, dictionary size, 8-byte size). False on corrupt data.
[[nodiscard]] bool lzma_alone(const std::uint8_t* in, std::size_t len, std::vector<std::uint8_t>& out);

struct Frame {
  int width = 0, height = 0;
  std::vector<std::uint8_t> pixels;  ///< width * height * 4, rows top to bottom
};

/// One picture inside a pose: a frame (numbered from 0) drawn at an offset from the part's position.
struct Layer {
  int type = 0;    ///< 0x30 = the picture itself, 0x50 = its shadow
  int frame = -1;  ///< index into the file's frames
  int dx = 0, dy = 0;
};
/// A part of a pose (the body, or one wing piece) with the position its layers are drawn at.
struct Part {
  int x = 0, y = 0;
  std::vector<Layer> layers;
};
/// One pose of an avatar. kind: 11 = in-world sprite, 4 = portrait, 3 = large figure. dir is the facing (1 SW, 3 SE, 7 NW, 9 NE); state
/// is 16*step + gender (1 female, 2 male, 4 other), step 1 being standing still.
struct Pose {
  int kind = 0, dir = 0, state = 0;
  std::vector<Part> parts;  ///< the body first, then wing pieces
};
struct Avatar {
  std::string name;
  std::vector<Pose> poses;
};

class Fox5 {
 public:
  /// Reads the whole file and its index (frames are decoded on demand). Empty on a file that is not FOX5.
  [[nodiscard]] static std::optional<Fox5> open(const std::filesystem::path& file);
  [[nodiscard]] static std::optional<Fox5> from_bytes(std::vector<std::uint8_t> bytes);
  [[nodiscard]] std::size_t frame_count() const { return frames_.size(); }
  [[nodiscard]] int width(std::size_t i) const { return i < frames_.size() ? frames_[i].w : 0; }
  [[nodiscard]] int height(std::size_t i) const { return i < frames_.size() ? frames_[i].h : 0; }
  [[nodiscard]] std::optional<Frame> frame(std::size_t i) const;
  /// The avatar names stored in the index ("Default Rodent", "Default Rodent - Classic Wings", ...), in file order.
  [[nodiscard]] const std::vector<std::string>& names() const { return names_; }
  /// The avatars of the file (name + poses), in file order; may be shorter than names() if part of the index could not be read.
  [[nodiscard]] const std::vector<Avatar>& avatars() const { return avatars_; }
  /// The avatars of a file, reading only its index (not the frames); nullopt if it is not a FOX5 file.
  [[nodiscard]] static std::optional<std::vector<Avatar>> read_avatars(const std::filesystem::path& file);
  /// Just the names of a file (reads only its index, not the frames).
  [[nodiscard]] static std::vector<std::string> read_names(const std::filesystem::path& file);

 private:
  struct Rec {
    std::size_t offset = 0, size = 0;
    int w = 0, h = 0;
  };
  std::vector<std::uint8_t> bytes_;
  std::vector<Rec> frames_;
  std::vector<std::string> names_;
  std::vector<Avatar> avatars_;
};

}  // namespace furn::fox
