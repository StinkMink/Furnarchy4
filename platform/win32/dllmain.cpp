// furn4.dll: loaded into Furcadia.exe by the entry-point stub, then `furn_inject_ready` is called
// once (on the client's main thread, outside the loader lock) to start the runtime.
#include <windows.h>

#include <cstring>

#include "injector.hpp"
#include "runtime.hpp"
#include "win_util.hpp"

namespace {
HMODULE g_self = nullptr;
}

BOOL APIENTRY DllMain(HMODULE self, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = self;
    DisableThreadLibraryCalls(self);
  }
  return TRUE;
}

// cdecl on purpose: keeps the export name undecorated ("furn_inject_ready").
extern "C" __declspec(dllexport) DWORD __cdecl furn_inject_ready(const furn::win::InjectBlock* block) {
  // 1. Undo the entry-point patch so the client starts normally when the stub jumps back.
  if (block) {
    auto* entry = reinterpret_cast<std::uint8_t*>(block->entry_va);
    DWORD old = 0;
    if (VirtualProtect(entry, sizeof block->original, PAGE_EXECUTE_READWRITE, &old)) {
      std::memcpy(entry, block->original, sizeof block->original);
      VirtualProtect(entry, sizeof block->original, old, &old);
      FlushInstructionCache(GetCurrentProcess(), entry, sizeof block->original);
    }
  }
  // 2. Start Furnarchy once (it may be both embedded in the exe and injected by the launcher), unless switched
  //    off for this process (the launcher's --plain sets FURNARCHY4_OFF). A failure must never stop the client.
  static bool started = false;
  if (started || GetEnvironmentVariableW(L"FURNARCHY4_OFF", nullptr, 0) != 0) return 0;
  started = true;
  try {
    furn::win::Runtime::instance().start(g_self);
  } catch (...) {
    furn::win::log("runtime start threw an exception");
  }
  return 0;
}
