#pragma once
// Hides a world layer by turning the 5-byte `call` that draws it into NOPs (and back again).
#include <windows.h>

#include <cstdint>
#include <map>
#include <string>

namespace furn::win {

class RenderToggle {
 public:
  /// on=true restores the original call, on=false NOPs it. Refuses anything that isn't an E8 call.
  bool set(std::uint32_t addr, bool on, std::string* why);
  ~RenderToggle();

 private:
  struct Saved { unsigned char bytes[5]; bool patched = false; };
  std::map<std::uint32_t, Saved> saved_;
};

}  // namespace furn::win
