#include "client_hooks.hpp"

#include <cstring>

#include "furn/x86.hpp"

namespace furn::win {

namespace {
ClientHookCallbacks g_cb;

// cdecl entry points called from the generated stubs.
extern "C" const char* __cdecl furn_chatbox_trampoline(const char* line) {
  if (!line || !g_cb.chatbox) return line;
  try {
    return g_cb.chatbox(line);
  } catch (...) {
    return line;
  }
}
extern "C" void __cdecl furn_playermenu_trampoline(const char* name) {
  if (!name || !g_cb.player_menu) return;
  try {
    g_cb.player_menu(name);
  } catch (...) {
  }
}

/// Scratch memory for stubs (one page is plenty; allocated once). It is writable while the stubs are built and made read+execute (never both)
/// by seal_stubs() before any hook jumps into it.
std::uint8_t* alloc_stub(std::size_t n) {
  static std::uint8_t* page = nullptr;
  static std::size_t used = 0;
  if (!page) {
    page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!page) return nullptr;
  }
  if (used + n > 4096) return nullptr;
  auto* p = page + used;
  used += (n + 15) & ~std::size_t{15};
  return p;
}

bool seal_stubs(std::uint8_t* any_stub) {
  if (!any_stub) return false;
  auto* page = reinterpret_cast<std::uint8_t*>(reinterpret_cast<std::uintptr_t>(any_stub) & ~std::uintptr_t{4095});
  DWORD old = 0;
  if (!VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old)) return false;
  FlushInstructionCache(GetCurrentProcess(), page, 4096);
  return true;
}

bool bytes_equal(const void* at, const std::uint8_t* expect, std::size_t n) {
  return std::memcmp(at, expect, n) == 0;
}

bool patch_hook(std::uint32_t fn_va, std::size_t plen, std::uint32_t stub_va) {
  auto* fn = reinterpret_cast<std::uint8_t*>(fn_va);
  DWORD old = 0;
  if (!VirtualProtect(fn, plen, PAGE_EXECUTE_READWRITE, &old)) return false;
  x86::write_hook_jump(fn, fn_va, stub_va, plen);
  VirtualProtect(fn, plen, old, &old);
  FlushInstructionCache(GetCurrentProcess(), fn, plen);
  return true;
}
}  // namespace

bool ClientHooks::install(const ClientProfile& p, ClientHookCallbacks cb, std::string* report) {
  profile_ = p;
  g_cb = std::move(cb);
  std::string rep;
  auto note = [&](const char* s) { rep += s; rep += '\n'; };

  if (p.abi != HookAbi::Modern3x) {
    note("legacy 2.x client hooks are not part of the C++20 runtime yet (see docs/ROADMAP.md)");
    if (report) *report = rep;
    return false;
  }

  // 1+2. Build both stubs while the stub page is still writable, seal it (read+execute), and only then patch the client to jump into it.
  std::uint8_t *addline_stub = nullptr, *menu_stub = nullptr;
  {
    auto* fn = reinterpret_cast<std::uint8_t*>(p.chatbox_push_fn);
    if (!bytes_equal(fn, x86::kAddLinePrologue, sizeof x86::kAddLinePrologue)) {
      note("AddLine: unexpected prologue, hook skipped");
    } else if (auto* stub = alloc_stub(64)) {
      x86::build_addline_stub(stub, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(stub)),
                              p.chatbox_push_fn,
                              static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&furn_chatbox_trampoline)));
      addline_stub = stub;
    }
  }
  {
    auto* fn = reinterpret_cast<std::uint8_t*>(p.playermenu_fn);
    if (!bytes_equal(fn, x86::kPlayerMenuPrologue, sizeof x86::kPlayerMenuPrologue)) {
      note("PlayerMenu: unexpected prologue, hook skipped");
    } else if (auto* stub = alloc_stub(64)) {
      x86::build_playermenu_stub(stub, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(stub)),
                                 p.playermenu_fn,
                                 static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&furn_playermenu_trampoline)));
      menu_stub = stub;
    }
  }
  if (addline_stub || menu_stub) {
    if (!seal_stubs(addline_stub ? addline_stub : menu_stub)) {
      note("stubs: could not make the stub page read+execute, hooks skipped");
      addline_stub = menu_stub = nullptr;
    }
  }
  if (addline_stub) {
    chatbox_hooked_ = patch_hook(p.chatbox_push_fn, sizeof x86::kAddLinePrologue,
                                 static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(addline_stub)));
    note(chatbox_hooked_ ? "AddLine: hooked" : "AddLine: VirtualProtect failed");
  }
  if (menu_stub) {
    menu_hooked_ = patch_hook(p.playermenu_fn, sizeof x86::kPlayerMenuPrologue,
                              static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(menu_stub)));
    note(menu_hooked_ ? "PlayerMenu: hooked" : "PlayerMenu: VirtualProtect failed");
  }

  // 3. '|' in chat text: NOP out the 2-byte `je` (74 xx) so the renderer never takes the
  //    "this is a pipe" branch (same patch Furnarchy 2 applied to older clients).
  if (!allow_pipes_) {
    note("PipeJe: left alone (names with spaces display normally)");
  } else {
    auto* je = reinterpret_cast<std::uint8_t*>(p.pipe_render_je);
    if (je[0] != 0x74) {
      note("PipeJe: byte is not a short je, patch skipped");
    } else {
      DWORD old = 0;
      if (VirtualProtect(je, 2, PAGE_EXECUTE_READWRITE, &old)) {
        je[0] = 0x90;
        je[1] = 0x90;
        VirtualProtect(je, 2, old, &old);
        FlushInstructionCache(GetCurrentProcess(), je, 2);
        note("PipeJe: patched");
      }
    }
  }

  if (report) *report = rep;
  return chatbox_hooked_;
}

bool ClientHooks::push_sysmsg(const char* text) const {
  if (profile_.abi != HookAbi::Modern3x || !profile_.sysmsg_fn || !text) return false;
  // The helper dereferences the global chat object; it is null until the client UI exists.
  const auto* obj_p = reinterpret_cast<void* const*>(profile_.chat_obj_ptr);
  if (obj_p && !*obj_p) return false;
  // The address comes from a profile file: call it only if it really is executable code inside the client's own image (not data, a heap
  // block or another DLL).
  MEMORY_BASIC_INFORMATION mbi{};
  const bool code = VirtualQuery(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(profile_.sysmsg_fn)), &mbi, sizeof mbi) == sizeof mbi &&
                    mbi.State == MEM_COMMIT && mbi.Type == MEM_IMAGE &&
                    (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0 &&
                    mbi.AllocationBase == reinterpret_cast<void*>(GetModuleHandleW(nullptr));
  if (!code) return false;  // (profile_warnings() already says so in the log at startup)
  reinterpret_cast<void(__fastcall*)(const char*)>(profile_.sysmsg_fn)(text);
  return true;
}

}  // namespace furn::win
