#pragma once
// Furcadia's colour names, palette and avatar art (read from the player's own Furcadia install; nothing of it is shipped).
#include <array>
#include <map>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "furn/fox.hpp"

namespace furn::art {

struct Rgb {
  std::uint8_t r = 0, g = 0, b = 0;
};

/// The ten colour parts of a colour code, in code order.
enum Part { Fur, Markings, Hair, Eyes, Badge, Vest, Bracers, Cape, Boots, Trousers, kParts };

/// Segment codes inside the art for each part (A,B,C,D pixels: C selects the part).
[[nodiscard]] int segment_code(Part p);

/// Used when the Furcadia folder cannot be read.
inline constexpr std::array<const char*, 10> kSpeciesNames = {"Rodent", "Equine", "Feline", "Canine", "Musteline", "Lapine", "Squirrel", "Bovine", "Ursine", "Bugge"};

class Library {
 public:
  /// `furcadia_dir` is the folder holding Furcadia.exe. Missing pieces just leave the matching features off.
  explicit Library(const std::filesystem::path& furcadia_dir);

  [[nodiscard]] bool has_names() const { return !colors_[0].empty(); }
  [[nodiscard]] bool has_art() const { return palette_ok_; }
  /// Colour names for a part, in colour-code order ("Cloudy Gray" style, split at capitals).
  [[nodiscard]] const std::vector<std::string>& names(Part p) const { return colors_[static_cast<std::size_t>(p)]; }
  /// The base colour of choice `i` of a part (for swatches).
  [[nodiscard]] std::optional<Rgb> swatch(Part p, int i) const;

  /// A species you can pick: its colour-code digit is the species file number minus one.
  struct SpeciesEntry {
    int digit = 0;  ///< the species file number minus one (what the art is looked up by)
    std::string name;
    int code = 0;   ///< the digit the client writes into colour codes (Hyooman is 30; the stock species are their file number minus one)
  };
  /// A "digo" the preview can show for a species: nothing special, a wing set, or a whole other avatar (Dragon, Phoenix, ...).
  struct DigoEntry {
    std::string label;
    int file = 0;       ///< species file number of the art to draw (0 = the species itself)
    bool wings = false; ///< a wing set of the species' own file (drawn on the in-world sprite)
    int avatar = 0;     ///< which avatar of the file (0 = the plain one, 1.. = its wing sets)
    int dynamic = 0;    ///< a dynamic avatar: the number N of DPlayerN.fox in the Dynamic Avatars folder (0 = not one)
  };
  [[nodiscard]] const std::vector<SpeciesEntry>& species() const { return species_; }
  /// Species digits the client does not know (or files that are missing) are drawn as the first species, like the client does.
  [[nodiscard]] int resolve_species(int code) const;
  /// What a colour code's species digit means: a species (SpeciesEntry::digit) or a dynamic avatar (DPlayerN, N in `dynamic`).
  struct Decoded {
    int species = 0;
    int dynamic = 0;
    int wings = 0;  ///< 1-5 for a wings avatar of `species`, else 0
  };
  [[nodiscard]] Decoded decode_species(int code) const;
  /// The colour-code digit that stands for the species with this SpeciesEntry::digit.
  [[nodiscard]] int species_code(int digit) const;
  /// Extra "digit=species:FILE" / "digit=da:N" lines (a file the person can edit) for codes the built-in rules get wrong.
  void load_code_overrides(const std::filesystem::path& ini);
  [[nodiscard]] std::vector<DigoEntry> digos(int species_digit) const;
  /// Where the downloaded dynamic avatars live (dynamicavatars.dat, DPlayerN.fox). Found from %FURC_DYNAMICAVATARS% or
  /// %ProgramData%\\Dragon's Eye Productions\\Furcadia\\Dynamic Avatars, as the client does; this overrides it.
  void set_dynamic_dir(const std::filesystem::path& dir);
  [[nodiscard]] const std::filesystem::path& dynamic_dir() const { return dyn_dir_; }
  /// How many dynamic avatars the preview can draw.
  [[nodiscard]] std::size_t dynamic_count() const;

  struct Image {
    int width = 0, height = 0;
    std::vector<std::uint8_t> bgra;  ///< width * height * 4, top-down, premultiplied-free (alpha 0 or 255)
  };
  /// Which picture to draw.
  enum class Kind { Portrait, Figure };
  /// The in-world sprite (the little standing character, with wings when the digo is a wing set), facing `direction`
  /// (0 SE, 1 SW, 2 NW, 3 NE). Cropped to what is drawn, 1:1 pixels.
  [[nodiscard]] std::optional<Image> render_sprite(int species, int gender, const std::vector<int>& digits, const DigoEntry* digo, int direction) const;
  /// Renders a species/gender picture with the ten colour digits applied. `gender` is the colour-code value (0 female, 1 male, 2 other).
  [[nodiscard]] std::optional<Image> render(Kind kind, int species, int gender, const std::vector<int>& digits, const DigoEntry* digo = nullptr) const;

 private:
  struct Choice {
    std::string name;
    int base = -1;  ///< palette index of the colour's base shade
  };
  [[nodiscard]] Rgb shade(int base, int b) const;
  /// Draws a frame's pixels into `out` at (x, y) with the colour digits applied.
  void paint(const fox::Frame& fr, const std::vector<int>& digits, int x, int y, Image& out) const;
  [[nodiscard]] const fox::Fox5* open_file(int file_no) const;
  [[nodiscard]] const fox::Fox5* open_dynamic(int n) const;
  void load_dynamic() const;
  std::filesystem::path root_;
  std::array<std::vector<std::string>, kParts> colors_;
  std::array<std::vector<int>, kParts> base_index_;
  struct FileInfo {
    int file = 0;
    std::vector<std::string> names;
  };
  std::vector<FileInfo> files_;
  std::vector<SpeciesEntry> species_;
  std::map<int, Decoded> overrides_;
  std::array<Rgb, 256> palette_{};
  bool palette_ok_ = false;
  std::filesystem::path dyn_dir_;
  struct DynInfo {
    int n = 0;
    std::string label;
  };
  mutable std::vector<DynInfo> dyn_;
  mutable bool dyn_loaded_ = false;
  mutable std::optional<std::pair<int, fox::Fox5>> dyn_cache_;
  mutable std::optional<std::pair<int, fox::Fox5>> cache_;  ///< last species file (by file number)
};

}  // namespace furn::art
