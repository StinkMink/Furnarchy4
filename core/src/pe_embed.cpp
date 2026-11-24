#include "furn/pe_embed.hpp"

#include <algorithm>
#include <cstring>

#include "furn/x86.hpp"

namespace furn {

namespace {
/// True when the NUL-terminated string at `off` inside `b` equals `name`. The terminator must lie inside the buffer: a malformed file whose
/// string runs to the end of the file simply does not match (std::strcmp would read past the end).
bool name_equals(const std::vector<std::uint8_t>& b, std::size_t off, const char* name) {
  const std::size_t n = std::strlen(name);
  if (off > b.size() || b.size() - off < n + 1) return false;
  return std::memcmp(b.data() + off, name, n) == 0 && b[off + n] == 0;
}

constexpr char kMagic[8] = {'F', '4', 'E', 'M', 'B', 'E', 'D', '1'};
// Header-slack layout: magic[8] | original entry RVA u32 | stub RVA u32 | stub size u32 | export name | path (UTF-16) | 0
constexpr char kExport[] = "furn_inject_ready";

struct Layout {
  std::size_t pe = 0, opt = 0, sec = 0, nsec = 0, hdr_free_begin = 0, hdr_free_end = 0;
  std::uint32_t base = 0, entry = 0;
  std::uint16_t dll_chars = 0;
};

template <typename T>
T get(const std::vector<std::uint8_t>& b, std::size_t off) {
  T v{};
  std::memcpy(&v, b.data() + off, sizeof v);
  return v;
}
template <typename T>
void put(std::vector<std::uint8_t>& b, std::size_t off, T v) {
  std::memcpy(b.data() + off, &v, sizeof v);
}

std::optional<Layout> parse(const std::vector<std::uint8_t>& b, std::string* err) {
  auto bad = [&](const char* m) -> std::optional<Layout> { if (err) *err = m; return std::nullopt; };
  if (b.size() < 0x200 || get<std::uint16_t>(b, 0) != 0x5A4D) return bad("not an executable");
  Layout l;
  l.pe = get<std::uint32_t>(b, 0x3C);
  if (l.pe + 0x100 > b.size() || get<std::uint32_t>(b, l.pe) != 0x4550) return bad("missing PE signature");
  if (get<std::uint16_t>(b, l.pe + 4) != 0x14C) return bad("not an x86 executable");
  l.nsec = get<std::uint16_t>(b, l.pe + 6);
  const std::size_t opt_size = get<std::uint16_t>(b, l.pe + 20);
  l.opt = l.pe + 24;
  if (get<std::uint16_t>(b, l.opt) != 0x10B) return bad("not PE32");
  l.entry = get<std::uint32_t>(b, l.opt + 16);
  l.base = get<std::uint32_t>(b, l.opt + 28);
  l.dll_chars = get<std::uint16_t>(b, l.opt + 70);
  const std::size_t hdr_size = get<std::uint32_t>(b, l.opt + 60);
  l.sec = l.opt + opt_size;
  const std::size_t sec_end = l.sec + 40 * l.nsec;
  if (sec_end > b.size() || hdr_size > b.size()) return bad("truncated headers");
  // Headers end where the first section's raw data begins.
  std::size_t first_raw = hdr_size;
  for (std::size_t i = 0; i < l.nsec; ++i) {
    const auto raw = get<std::uint32_t>(b, l.sec + 40 * i + 20);
    if (raw) first_raw = std::min<std::size_t>(first_raw, raw);
  }
  l.hdr_free_begin = (sec_end + 3) & ~std::size_t{3};
  l.hdr_free_end = first_raw;
  return l;
}

struct Section {
  std::size_t header = 0;  // offset of its IMAGE_SECTION_HEADER
  std::uint32_t vsize = 0, rva = 0, rsize = 0, raw = 0, chars = 0;
};
std::vector<Section> sections(const std::vector<std::uint8_t>& b, const Layout& l) {
  std::vector<Section> out;
  for (std::size_t i = 0; i < l.nsec; ++i) {
    const std::size_t h = l.sec + 40 * i;
    out.push_back({h, get<std::uint32_t>(b, h + 8), get<std::uint32_t>(b, h + 12), get<std::uint32_t>(b, h + 16),
                   get<std::uint32_t>(b, h + 20), get<std::uint32_t>(b, h + 36)});
  }
  return out;
}

std::optional<std::size_t> rva_to_off(const std::vector<Section>& secs, std::uint32_t rva) {
  for (const auto& s : secs)
    if (rva >= s.rva && rva - s.rva < std::max(s.rsize, 1u)) return s.raw + (rva - s.rva);
  return std::nullopt;
}

/// Address (VA) of an imported function's IAT slot, or 0.
std::uint32_t find_import(const std::vector<std::uint8_t>& b, const Layout& l, const std::vector<Section>& secs,
                          const char* dll, const char* fn) {
  const auto dir_rva = get<std::uint32_t>(b, l.opt + 104);
  auto o = rva_to_off(secs, dir_rva);
  if (!dir_rva || !o) return 0;
  auto lower_eq = [](const char* a, const char* c) {
    for (; *a && *c; ++a, ++c)
      if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*c))) return false;
    return *a == *c;
  };
  for (;; *o += 20) {
    if (*o + 20 > b.size()) return 0;
    const auto oft = get<std::uint32_t>(b, *o), name = get<std::uint32_t>(b, *o + 12), ft = get<std::uint32_t>(b, *o + 16);
    if (!name) return 0;
    const auto no = rva_to_off(secs, name);
    if (!no || !lower_eq(reinterpret_cast<const char*>(b.data() + *no), dll)) continue;
    auto t = rva_to_off(secs, oft ? oft : ft);
    if (!t) return 0;
    for (std::uint32_t k = 0;; ++k, *t += 4) {
      if (*t + 4 > b.size()) return 0;
      const auto v = get<std::uint32_t>(b, *t);
      if (!v) break;
      if (v & 0x80000000u) continue;
      const auto fo = rva_to_off(secs, v);
      if (fo && *fo + 2 < b.size() && name_equals(b, *fo + 2, fn))
        return l.base + ft + 4 * k;
    }
  }
}
}  // namespace

bool is_embedded(const std::vector<std::uint8_t>& exe) {
  const auto l = parse(exe, nullptr);
  return l && l->hdr_free_begin + 8 <= exe.size() && std::memcmp(exe.data() + l->hdr_free_begin, kMagic, 8) == 0;
}

std::u16string embedded_path(const std::vector<std::uint8_t>& exe) {
  const auto l = parse(exe, nullptr);
  if (!l || !is_embedded(exe)) return {};
  std::size_t p = l->hdr_free_begin + 8 + 12 + sizeof kExport;
  p = (p + 1) & ~std::size_t{1};
  std::u16string out;
  for (; p + 2 <= l->hdr_free_end; p += 2) {
    const char16_t c = get<char16_t>(exe, p);
    if (!c) break;
    out += c;
  }
  return out;
}

EmbedResult embed_loader(std::vector<std::uint8_t> exe, const std::u16string& dll_path) {
  EmbedResult r;
  const auto l = parse(exe, &r.error);
  if (!l) return r;
  if (is_embedded(exe)) {
    r.error = "this executable already has the Furnarchy loader";
    return r;
  }
  if (l->dll_chars & 0x40) {  // IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE: absolute addresses in the stub would break
    r.error = "this executable uses address randomisation, which the loader stub does not support";
    return r;
  }
  const auto secs = sections(exe, *l);
  const std::uint32_t load_lib = find_import(exe, *l, secs, "kernel32.dll", "LoadLibraryW");
  const std::uint32_t get_proc = find_import(exe, *l, secs, "kernel32.dll", "GetProcAddress");
  if (!load_lib || !get_proc) {
    r.error = "the executable does not import LoadLibraryW and GetProcAddress";
    return r;
  }
  // Strings into the header slack.
  const std::size_t need = 8 + 12 + sizeof kExport + 1 + (dll_path.size() + 1) * 2;
  if (l->hdr_free_begin + need > l->hdr_free_end) {
    r.error = "the path of furn4.dll is too long to fit into the executable's headers (" + std::to_string(need) +
              " bytes needed, " + std::to_string(l->hdr_free_end - l->hdr_free_begin) + " free); move the Furnarchy folder closer to the drive root";
    return r;
  }
  // Stub into the tail of the section that holds the entry point.
  const Section* text = nullptr;
  for (const auto& s : secs)
    if (l->entry >= s.rva && l->entry - s.rva < std::max(s.vsize, s.rsize)) text = &s;
  if (!text || !(text->chars & 0x20000000u)) {
    r.error = "cannot find the code section";
    return r;
  }
  std::uint8_t stub[96];
  constexpr std::size_t kStubMax = sizeof stub;
  const std::size_t slack_begin = (text->raw + text->vsize + 15) & ~std::size_t{15};
  const std::size_t slack_end = text->raw + text->rsize;
  if (slack_begin + kStubMax > slack_end || slack_end > exe.size()) {
    r.error = "no unused space at the end of the code section";
    return r;
  }
  for (std::size_t i = slack_begin; i < slack_end; ++i)
    if (exe[i] != 0) {
      r.error = "the end of the code section is not empty";
      return r;
    }

  const std::size_t hdr = l->hdr_free_begin;
  std::size_t p = hdr + 8 + 12;
  const std::uint32_t name_va = l->base + 0;  // placeholder, fixed below (headers are mapped at the image base)
  (void)name_va;
  const std::uint32_t name_off = static_cast<std::uint32_t>(p);
  p += sizeof kExport;
  p = (p + 1) & ~std::size_t{1};
  const std::uint32_t path_off = static_cast<std::uint32_t>(p);
  // The PE headers are mapped at the image base, so a header file offset is also its RVA.
  const std::uint32_t stub_rva = text->rva + static_cast<std::uint32_t>(slack_begin - text->raw);
  const std::uint32_t stub_va = l->base + stub_rva;
  x86::Emitter e(stub, stub_va);
  e.b(0x60);                                              // pushad
  e.b(0x68).u32(l->base + path_off);                      // push path
  e.bytes({0xFF, 0x15}).u32(load_lib);                    // call [LoadLibraryW]
  e.bytes({0x85, 0xC0});                                  // test eax,eax
  const auto jz1 = e.jz_fwd();
  e.b(0x68).u32(l->base + name_off);                      // push "furn_inject_ready"
  e.b(0x50);                                              // push eax
  e.bytes({0xFF, 0x15}).u32(get_proc);                    // call [GetProcAddress]
  e.bytes({0x85, 0xC0});
  const auto jz2 = e.jz_fwd();
  e.bytes({0x6A, 0x00});                                  // push 0  (no InjectBlock)
  e.bytes({0xFF, 0xD0});                                  // call eax
  e.bytes({0x83, 0xC4, 0x04});                            // add esp,4
  e.patch_rel8(jz1);
  e.patch_rel8(jz2);
  e.b(0x61);                                              // popad
  e.jmp(l->base + l->entry);                              // original entry point
  if (e.size() > kStubMax) {
    r.error = "internal error: stub too large";
    return r;
  }

  std::memcpy(exe.data() + slack_begin, stub, e.size());
  std::memcpy(exe.data() + hdr, kMagic, 8);
  put<std::uint32_t>(exe, hdr + 8, l->entry);
  put<std::uint32_t>(exe, hdr + 12, stub_rva);
  put<std::uint32_t>(exe, hdr + 16, static_cast<std::uint32_t>(e.size()));
  std::memcpy(exe.data() + name_off, kExport, sizeof kExport);
  for (std::size_t i = 0; i < dll_path.size(); ++i) put<char16_t>(exe, path_off + 2 * i, dll_path[i]);
  put<std::uint32_t>(exe, l->opt + 16, stub_rva);  // AddressOfEntryPoint
  // Make the loaded section cover the stub.
  const std::uint32_t need_vsize = static_cast<std::uint32_t>(slack_begin - text->raw + e.size());
  if (need_vsize > text->vsize) put<std::uint32_t>(exe, text->header + 8, need_vsize);
  r.image = std::move(exe);
  return r;
}

EmbedResult remove_loader(std::vector<std::uint8_t> exe) {
  EmbedResult r;
  const auto l = parse(exe, &r.error);
  if (!l) return r;
  if (!is_embedded(exe)) {
    r.error = "this executable has no Furnarchy loader";
    return r;
  }
  const std::size_t hdr = l->hdr_free_begin;
  const auto orig_entry = get<std::uint32_t>(exe, hdr + 8);
  const auto stub_rva = get<std::uint32_t>(exe, hdr + 12);
  const auto stub_size = get<std::uint32_t>(exe, hdr + 16);
  const auto secs = sections(exe, *l);
  put<std::uint32_t>(exe, l->opt + 16, orig_entry);
  if (const auto so = rva_to_off(secs, stub_rva); so && *so + stub_size <= exe.size())
    std::fill_n(exe.begin() + static_cast<std::ptrdiff_t>(*so), stub_size, std::uint8_t{0});
  std::fill(exe.begin() + static_cast<std::ptrdiff_t>(hdr), exe.begin() + static_cast<std::ptrdiff_t>(l->hdr_free_end), std::uint8_t{0});
  // The section's VirtualSize was only ever raised to cover the stub; leave it (harmless).
  r.image = std::move(exe);
  return r;
}

}  // namespace furn
