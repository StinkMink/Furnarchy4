#pragma once
// Where things live inside a given Furcadia.exe build. Furnarchy 2 required a hand-made
// memloc .ini per client CRC; Furnarchy 4 keeps that as an override but can also discover the
// 3.x-generation locations itself by byte signature and cross-check them.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "furn/ini.hpp"
#include "furn/pe_image.hpp"

namespace furn {

enum class HookAbi : int { Legacy2x = 0, Modern3x = 1 };

struct ClientProfile {
  std::uint32_t crc32 = 0;
  HookAbi abi = HookAbi::Legacy2x;
  std::string source;                 ///< "memloc:<file>" or "signatures"
  std::uint32_t chatbox_push_fn = 0;  ///< AddLine funnel
  std::uint32_t sysmsg_fn = 0;        ///< system-message helper
  std::uint32_t pipe_render_je = 0;   ///< `je` byte patched so '|' is not treated as a divider
  std::uint32_t playermenu_fn = 0;
  std::uint32_t chat_obj_ptr = 0;     ///< address of the global chat-box object pointer
  /// Optional: address of the 5-byte `call` that draws each world layer (used by @render). 0 = unknown for this build.
  std::uint32_t render_floor_call = 0, render_wall_call = 0, render_object_call = 0, render_avatar_call = 0;
  /// Map data the client draws from (used to hide floors/walls when there is no single draw call to disable).
  std::uint32_t map_floor_rows = 0, map_wall_rows = 0, map_cols = 0, map_rows = 0, map_floor_loaded = 0, map_refresh_fn = 0, map_object_rows = 0, map_wall_rows2 = 0, map_object_rows2 = 0, map_invalidate_fn = 0;
  std::vector<std::string> notes;     ///< diagnostics shown by "@furn client"

  [[nodiscard]] bool complete() const noexcept {
    return chatbox_push_fn && sysmsg_fn && pipe_render_je && playermenu_fn &&
           (abi != HookAbi::Modern3x || chat_obj_ptr);
  }
};

/// Builds a profile from a memloc .ini (CRC32 key must match `crc`).
[[nodiscard]] std::optional<ClientProfile> profile_from_ini(const IniFile& ini, std::uint32_t crc);

/// Locates the 3.x hook sites by signature. Every signature must match exactly once.
[[nodiscard]] std::optional<ClientProfile> profile_from_signatures(const PeImage& image,
                                                                   std::string* diagnostics = nullptr);

/// Sanity checks for a profile that came from a memloc file (which anyone with write access to the folder could edit):
/// every hook address must lie in an executable section of the client, the chat-object pointer in a data section, and the
/// patched byte must be a short `je`. Returns human-readable problems; empty = fine. Warn-only: the caller decides.
[[nodiscard]] std::vector<std::string> profile_warnings(const ClientProfile& p, std::uint32_t image_base, const std::vector<PeSection>& sections,
                                                        const std::function<std::optional<std::uint8_t>(std::uint32_t)>& byte_at);

/// Full resolution: CRC -> memloc ini in `memloc_dir` -> signatures. `error` explains failure.
[[nodiscard]] std::optional<ClientProfile> resolve_client_profile(const PeImage& image,
                                                                  const std::filesystem::path& memloc_dir,
                                                                  std::string* error = nullptr);

/// CRC32 of the entire exe file, as Furnarchy has always identified clients.
[[nodiscard]] std::uint32_t client_crc(const PeImage& image) noexcept;

}  // namespace furn
