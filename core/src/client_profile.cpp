#include "furn/client_profile.hpp"

#include <algorithm>

#include <cstdio>
#include <cstring>
#include <span>
#include <system_error>

#include "furn/crc32.hpp"
#include "furn/signature.hpp"

namespace furn {

namespace {
struct Sig {
  const char* name;
  const char* pattern;
  std::size_t patch_offset;  // offset inside the match of the address we want
};

// Signatures for the Feb-2017 (3.x) client generation. Operand bytes that vary between builds
// (absolute addresses, string pointers) are wildcards.
constexpr Sig kAddLine{"AddLine", "55 8B EC 8B 55 0C 56 80 3A 00 8B F1 57 8B 4E 08 6A 00 8B 41 30", 0};
constexpr Sig kSysMsg{"SysMsg", "51 83 EC 08 68 ?? ?? ?? ?? 51 8B 0D ?? ?? ?? ?? E8", 0};
constexpr Sig kPlayerMenu{
    "PlayerMenu", "55 8B EC 81 EC 04 04 00 00 A1 ?? ?? ?? ?? 33 C5 89 45 FC A1 ?? ?? ?? ?? 56 57 8B F9 83 FA 01 74", 0};
constexpr Sig kPipeJe{"PipeJe", "85 C0 75 0A 83 FE 20 74 0F 83 FE 7C 74 0A 83 F8 01 75 6B", 12};

std::optional<std::uint32_t> find_unique(const PeImage& img, const Sig& sig, std::string& diag) {
  const auto pat = Pattern::parse(sig.pattern);
  if (!pat) {
    diag += std::string(sig.name) + ": bad pattern\n";
    return std::nullopt;
  }
  std::vector<std::uint32_t> hits;
  for (const auto& s : img.sections()) {
    if (!s.executable()) continue;
    const auto data = img.section_data(s);
    for (const std::size_t off : pat->find_all(data, 4))
      hits.push_back(img.image_base() + s.rva + static_cast<std::uint32_t>(off));
  }
  char buf[96];
  if (hits.size() != 1) {
    std::snprintf(buf, sizeof buf, "%s: %zu matches (need exactly 1)\n", sig.name, hits.size());
    diag += buf;
    return std::nullopt;
  }
  std::snprintf(buf, sizeof buf, "%s: %08X\n", sig.name, static_cast<unsigned>(hits[0] + sig.patch_offset));
  diag += buf;
  return hits[0] + static_cast<std::uint32_t>(sig.patch_offset);
}
}  // namespace

std::uint32_t client_crc(const PeImage& image) noexcept { return crc32(std::as_bytes(image.bytes())); }

std::optional<ClientProfile> profile_from_ini(const IniFile& ini, std::uint32_t crc) {
  const auto file_crc = ini.get_hex("CRC32");
  if (!file_crc || *file_crc != crc) return std::nullopt;
  ClientProfile p;
  p.crc32 = crc;
  p.abi = ini.get_int("CLIENT_ABI").value_or(0) == 1 ? HookAbi::Modern3x : HookAbi::Legacy2x;
  p.source = "memloc";
  p.chatbox_push_fn = ini.get_hex("CHATBOX_PUSH_FN").value_or(0);
  p.sysmsg_fn = ini.get_hex("CHATBOX_PUSH_SYSMSG_FN").value_or(0);
  p.pipe_render_je = ini.get_hex("CHATBOX_RENDER_PIPE_JMP").value_or(0);
  p.playermenu_fn = ini.get_hex("SHOWPLAYERMENU_FN").value_or(0);
  p.chat_obj_ptr = ini.get_hex("CHATBOX_OBJ_P").value_or(0);
  p.render_floor_call = ini.get_hex("RENDER_FLOOR_CALL").value_or(0);
  p.render_wall_call = ini.get_hex("RENDER_WALL_CALL").value_or(0);
  p.render_object_call = ini.get_hex("RENDER_OBJECT_CALL").value_or(0);
  p.render_avatar_call = ini.get_hex("RENDER_AVATAR_CALL").value_or(0);
  p.map_floor_rows = ini.get_hex("MAP_FLOOR_ROWS").value_or(0);
  p.map_wall_rows = ini.get_hex("MAP_WALL_ROWS").value_or(0);
  p.map_cols = ini.get_hex("MAP_COLS").value_or(0);
  p.map_rows = ini.get_hex("MAP_ROWS").value_or(0);
  p.map_floor_loaded = ini.get_hex("MAP_FLOOR_LOADED").value_or(0);
  p.map_object_rows2 = ini.get_hex("MAP_OBJECT_ROWS2").value_or(0);
  p.map_wall_rows2 = ini.get_hex("MAP_WALL_ROWS2").value_or(0);
  p.map_object_rows = ini.get_hex("MAP_OBJECT_ROWS").value_or(0);
  p.map_invalidate_fn = ini.get_hex("MAP_INVALIDATE_FN").value_or(0);
  p.map_refresh_fn = ini.get_hex("MAP_REFRESH_FN").value_or(0);
  return p;
}

std::optional<ClientProfile> profile_from_signatures(const PeImage& image, std::string* diagnostics) {
  std::string diag;
  ClientProfile p;
  p.crc32 = client_crc(image);
  p.abi = HookAbi::Modern3x;
  p.source = "signatures";
  const auto add_line = find_unique(image, kAddLine, diag);
  const auto sysmsg = find_unique(image, kSysMsg, diag);
  const auto menu = find_unique(image, kPlayerMenu, diag);
  const auto je = find_unique(image, kPipeJe, diag);
  if (diagnostics) *diagnostics = diag;
  if (!add_line || !sysmsg || !menu || !je) return std::nullopt;
  p.chatbox_push_fn = *add_line;
  p.sysmsg_fn = *sysmsg;
  p.playermenu_fn = *menu;
  p.pipe_render_je = *je;
  // The sysmsg helper loads the chat-box object pointer: `8B 0D <addr>` at offset 10.
  const auto operand = image.read_va(*sysmsg + 12, 4);
  if (!operand) return std::nullopt;
  std::memcpy(&p.chat_obj_ptr, operand->data(), 4);
  // Sanity: the pointer must live inside the image (a data section).
  if (p.chat_obj_ptr < image.image_base()) return std::nullopt;
  // Sanity: the patched byte must be a short `je` (0x74).
  const auto je_byte = image.read_va(*je, 1);
  if (!je_byte || (*je_byte)[0] != 0x74) return std::nullopt;
  p.notes.push_back(diag);
  return p;
}

std::vector<std::string> profile_warnings(const ClientProfile& p, std::uint32_t image_base, const std::vector<PeSection>& sections,
                                          const std::function<std::optional<std::uint8_t>(std::uint32_t)>& byte_at) {
  std::vector<std::string> out;
  const auto in_section = [&](std::uint32_t va, bool want_exec) {
    for (const auto& s : sections) {
      const std::uint32_t lo = image_base + s.rva, hi = lo + std::max(s.virtual_size, s.raw_size);
      if (va >= lo && va < hi) return s.executable() == want_exec;
    }
    return false;
  };
  const auto code = [&](const char* what, std::uint32_t va) {
    if (va && !in_section(va, true)) { char b[96]; std::snprintf(b, sizeof b, "%s (%08X) is not inside the client's code", what, static_cast<unsigned>(va)); out.emplace_back(b); }
  };
  code("chat-box function", p.chatbox_push_fn);
  code("system-message function", p.sysmsg_fn);
  code("pipe patch", p.pipe_render_je);
  code("player-menu function", p.playermenu_fn);
  if (p.chat_obj_ptr && !in_section(p.chat_obj_ptr, false)) { char b[96]; std::snprintf(b, sizeof b, "chat-object pointer (%08X) is not inside the client's data", static_cast<unsigned>(p.chat_obj_ptr)); out.emplace_back(b); }
  if (p.pipe_render_je) {
    const auto b = byte_at(p.pipe_render_je);
    if (!b || *b != 0x74) out.emplace_back("the pipe patch site is not a short jump");
  }
  return out;
}

std::optional<ClientProfile> resolve_client_profile(const PeImage& image,
                                                    const std::filesystem::path& memloc_dir,
                                                    std::string* error) {
  namespace fs = std::filesystem;
  const std::uint32_t crc = client_crc(image);
  std::error_code ec;
  for (fs::directory_iterator it(memloc_dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->path().extension() != ".ini") continue;
    const auto ini = IniFile::load(it->path());
    if (!ini) continue;
    if (auto p = profile_from_ini(*ini, crc)) {
      p->source = "memloc:" + it->path().filename().string();
      if (p->complete()) {
        const auto warnings = profile_warnings(*p, image.image_base(), image.sections(), [&](std::uint32_t va) -> std::optional<std::uint8_t> {
          const auto b = image.read_va(va, 1);
          if (!b) return std::nullopt;
          return (*b)[0];
        });
        for (const auto& w : warnings) p->notes.push_back("WARNING: " + p->source + ": " + w);
        return p;
      }
      if (error) *error = "memloc " + it->path().filename().string() + " is incomplete";
      return std::nullopt;
    }
  }
  std::string diag;
  if (auto p = profile_from_signatures(image, &diag)) return p;
  if (error) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "unknown client (CRC32 %08X); signature scan failed:\n", static_cast<unsigned>(crc));
    *error = buf + diag;
  }
  return std::nullopt;
}

}  // namespace furn
