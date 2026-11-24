#include "render_toggle.hpp"

#include <cstring>

namespace furn::win {

bool RenderToggle::set(std::uint32_t addr, bool on, std::string* why) {
  auto* p = reinterpret_cast<unsigned char*>(static_cast<std::uintptr_t>(addr));
  auto it = saved_.find(addr);
  if (it == saved_.end()) {
    if (IsBadReadPtr(p, 5) || p[0] != 0xE8) { if (why) *why = "the bytes at that address aren't a call; the memloc entry is wrong for this client"; return false; }
    Saved s;
    std::memcpy(s.bytes, p, 5);
    it = saved_.emplace(addr, s).first;
  }
  Saved& s = it->second;
  if (on == !s.patched) return true;  // already in that state
  DWORD old = 0;
  if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &old)) { if (why) *why = "can't make the code writable"; return false; }
  if (on) std::memcpy(p, s.bytes, 5); else std::memset(p, 0x90, 5);
  VirtualProtect(p, 5, old, &old);
  FlushInstructionCache(GetCurrentProcess(), p, 5);
  s.patched = !on;
  return true;
}

RenderToggle::~RenderToggle() {
  for (auto& [addr, s] : saved_) if (s.patched) set(addr, true, nullptr);
}

}  // namespace furn::win
