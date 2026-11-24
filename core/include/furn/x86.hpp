#pragma once
// Tiny x86-32 code emitter for client hook trampolines. Header-only and free of heavy std
// headers on purpose so the *same code* can be exercised in a freestanding 32-bit test process
// (see tests/x86_exec_test.cpp). All addresses are 32-bit virtual addresses of the TARGET process;
// `base` is where the stub will live when executed (which may differ from where it is written).
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace furn::x86 {

class Emitter {
 public:
  Emitter(std::uint8_t* out, std::uint32_t base) noexcept : out_(out), base_(base) {}
  [[nodiscard]] std::size_t size() const noexcept { return n_; }
  [[nodiscard]] std::uint32_t here() const noexcept { return base_ + static_cast<std::uint32_t>(n_); }

  Emitter& b(std::uint8_t v) noexcept { out_[n_++] = v; return *this; }
  Emitter& bytes(std::initializer_list<std::uint8_t> v) noexcept { for (auto x : v) b(x); return *this; }
  Emitter& u32(std::uint32_t v) noexcept {
    for (int i = 0; i < 4; ++i) b(static_cast<std::uint8_t>(v >> (8 * i)));
    return *this;
  }
  /// call/jmp rel32 to an absolute target.
  Emitter& call(std::uint32_t target) noexcept { b(0xE8); return u32(target - (here() + 4)); }
  Emitter& jmp(std::uint32_t target) noexcept { b(0xE9); return u32(target - (here() + 4)); }
  /// Emits `jz rel8` and returns the position to patch with patch_rel8().
  std::size_t jz_fwd() noexcept { b(0x74); b(0); return n_ - 1; }
  void patch_rel8(std::size_t pos) noexcept { out_[pos] = static_cast<std::uint8_t>(n_ - (pos + 1)); }

 private:
  std::uint8_t* out_;
  std::uint32_t base_;
  std::size_t n_ = 0;
};

/// Prologue the AddLine stub expects at the hook site (push ebp; mov ebp,esp; mov edx,[ebp+0Ch]).
inline constexpr std::uint8_t kAddLinePrologue[6] = {0x55, 0x8B, 0xEC, 0x8B, 0x55, 0x0C};
/// Prologue the player-menu stub expects (push ebp; mov ebp,esp; sub esp,404h).
inline constexpr std::uint8_t kPlayerMenuPrologue[9] = {0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x04, 0x04, 0x00, 0x00};

/// AddLine(this=ECX, const char* line, ..) with `ret 10h`. `callback` is a cdecl
/// `const char* cb(const char* line)` returning the line to use or null to swallow it.
inline std::size_t build_addline_stub(std::uint8_t* out, std::uint32_t base, std::uint32_t fn,
                                      std::uint32_t callback) noexcept {
  Emitter e(out, base);
  e.b(0x51);                          // push ecx
  e.bytes({0x8B, 0x44, 0x24, 0x08});  // mov eax,[esp+8]      (line)
  e.b(0x50);                          // push eax
  e.call(callback);
  e.bytes({0x83, 0xC4, 0x04});        // add esp,4
  e.bytes({0x85, 0xC0});              // test eax,eax
  const auto jz = e.jz_fwd();
  e.bytes({0x89, 0x44, 0x24, 0x08});  // mov [esp+8],eax      (replacement)
  e.b(0x59);                          // pop ecx
  e.bytes({0x55, 0x8B, 0xEC, 0x8B, 0x55, 0x0C});  // re-run clobbered prologue
  e.jmp(fn + sizeof kAddLinePrologue);
  e.patch_rel8(jz);
  e.b(0x59);                          // cancel: pop ecx
  e.bytes({0xC2, 0x10, 0x00});        // ret 10h
  return e.size();
}

/// show_playermenu(ECX=name, EDX=flag, [esp+4]=arg). `callback` is cdecl `void cb(const char* name)`.
inline std::size_t build_playermenu_stub(std::uint8_t* out, std::uint32_t base, std::uint32_t fn,
                                         std::uint32_t callback) noexcept {
  Emitter e(out, base);
  e.b(0x51);                          // push ecx (save)
  e.b(0x52);                          // push edx (save)
  e.b(0x51);                          // push ecx (cdecl arg)
  e.call(callback);
  e.bytes({0x83, 0xC4, 0x04});        // add esp,4
  e.b(0x5A);                          // pop edx
  e.b(0x59);                          // pop ecx
  e.bytes({0x55, 0x8B, 0xEC});        // push ebp; mov ebp,esp
  e.bytes({0x81, 0xEC}).u32(0x404);   // sub esp,404h
  e.jmp(fn + sizeof kPlayerMenuPrologue);
  return e.size();
}


/// Layout of the block written into the client at launch: [path (wide, NUL-terminated)] [export name] [InjectBlock] [stub].
/// The size is worked out from the real lengths first, so no write can run past the buffer however long the path is.
struct BlobLayout {
  std::size_t path_off = 0, name_off = 0, block_off = 0, stub_off = 0, total = 0;
};
inline constexpr std::size_t kStubMax = 64;
inline BlobLayout plan_blob(std::size_t path_chars, std::size_t block_bytes, std::size_t name_bytes_with_nul) noexcept {
  auto align16 = [](std::size_t v) { return (v + 15) & ~std::size_t{15}; };
  BlobLayout l;
  l.path_off = 0;
  l.name_off = align16((path_chars + 1) * 2);
  l.block_off = l.name_off + align16(name_bytes_with_nul);
  l.stub_off = l.block_off + align16(block_bytes);
  l.total = l.stub_off + kStubMax;
  return l;
}

/// Stub run on the client's own thread at its entry point (injection bootstrap):
///   LoadLibraryW(path); fn = GetProcAddress(module, name); if (fn) fn(block) /* cdecl */; jmp original_entry
/// All API addresses are absolute (kernel32 is mapped at the same base in every process of a boot).
inline std::size_t build_loader_stub(std::uint8_t* out, std::uint32_t base, std::uint32_t load_library_w,
                                     std::uint32_t get_proc_address, std::uint32_t path_wstr,
                                     std::uint32_t export_name, std::uint32_t block,
                                     std::uint32_t original_entry) noexcept {
  Emitter e(out, base);
  e.b(0x60);                              // pushad
  e.b(0x68).u32(path_wstr);               // push path
  e.b(0xB8).u32(load_library_w);          // mov eax, LoadLibraryW
  e.bytes({0xFF, 0xD0});                  // call eax        (stdcall: callee pops)
  e.b(0x68).u32(export_name);             // push name
  e.b(0x50);                              // push eax        (hModule)
  e.b(0xB8).u32(get_proc_address);        // mov eax, GetProcAddress
  e.bytes({0xFF, 0xD0});                  // call eax
  e.bytes({0x85, 0xC0});                  // test eax,eax
  const auto jz = e.jz_fwd();
  e.b(0x68).u32(block);                   // push block
  e.bytes({0xFF, 0xD0});                  // call eax        (cdecl(block): undecorated export name)
  e.bytes({0x83, 0xC4, 0x04});            // add esp,4
  e.patch_rel8(jz);
  e.b(0x61);                              // popad
  e.jmp(original_entry);
  return e.size();
}

/// Overwrites `len` (>=5) bytes at `fn` with `jmp stub` + nops. `fn_base` is the address at which
/// `fn` will execute (equal to `fn` in-process).
inline void write_hook_jump(std::uint8_t* fn, std::uint32_t fn_base, std::uint32_t stub, std::size_t len) noexcept {
  fn[0] = 0xE9;
  const std::uint32_t rel = stub - (fn_base + 5);
  for (int i = 0; i < 4; ++i) fn[1 + i] = static_cast<std::uint8_t>(rel >> (8 * i));
  for (std::size_t i = 5; i < len; ++i) fn[i] = 0x90;
}

}  // namespace furn::x86
