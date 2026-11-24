#pragma once
// Patches a Furcadia.exe image so it loads furn4.dll by itself (no launcher needed): the load stub lives in the
// unused tail of the .text section, its strings in the unused tail of the PE headers, and the entry point is
// redirected to the stub, which jumps on to the original entry point afterwards. Portable (no Windows APIs).
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace furn {

struct EmbedResult {
  std::vector<std::uint8_t> image;  ///< the new file contents (empty on failure)
  std::string error;                ///< why it failed (empty on success)
  [[nodiscard]] bool ok() const noexcept { return !image.empty(); }
};

/// `dll_path` is the absolute path of furn4.dll as UTF-16 code units (it is baked into the file).
[[nodiscard]] EmbedResult embed_loader(std::vector<std::uint8_t> exe, const std::u16string& dll_path);
/// True if the image carries a Furnarchy 4 loader.
[[nodiscard]] bool is_embedded(const std::vector<std::uint8_t>& exe);
/// Restores the original entry point and clears the stub and strings.
[[nodiscard]] EmbedResult remove_loader(std::vector<std::uint8_t> exe);
/// The DLL path baked into an embedded image (empty if none).
[[nodiscard]] std::u16string embedded_path(const std::vector<std::uint8_t>& exe);

}  // namespace furn
