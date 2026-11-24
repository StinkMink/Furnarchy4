#include "iat.hpp"

#include <cstdint>
#include <cstring>

#include "furn/text.hpp"

namespace furn::win {

namespace {
template <typename Match>
void* patch(HMODULE module, std::string_view dll, Match&& match, void* replacement) {
  const auto base = reinterpret_cast<std::uint8_t*>(module);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress) return nullptr;
  for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
    if (!furn::text::iequals(reinterpret_cast<const char*>(base + d->Name), dll)) continue;
    auto* lookup = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
    auto* iat = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + d->FirstThunk);
    for (; lookup->u1.AddressOfData; ++lookup, ++iat) {
      if (!match(*lookup, base)) continue;
      void* old = reinterpret_cast<void*>(iat->u1.Function);
      DWORD prot = 0;
      if (!VirtualProtect(&iat->u1.Function, sizeof(DWORD), PAGE_READWRITE, &prot)) return nullptr;
      iat->u1.Function = reinterpret_cast<DWORD>(replacement);
      VirtualProtect(&iat->u1.Function, sizeof(DWORD), prot, &prot);
      return old;
    }
  }
  return nullptr;
}
}  // namespace

void* hook_import(HMODULE module, std::string_view dll, std::string_view name, void* replacement) {
  return patch(module, dll,
               [&](const IMAGE_THUNK_DATA32& t, const std::uint8_t* base) {
                 if (IMAGE_SNAP_BY_ORDINAL32(t.u1.Ordinal)) return false;
                 const auto* ibn = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + t.u1.AddressOfData);
                 return name == reinterpret_cast<const char*>(ibn->Name);
               },
               replacement);
}

void* hook_import_ordinal(HMODULE module, std::string_view dll, unsigned ordinal, void* replacement) {
  return patch(module, dll,
               [&](const IMAGE_THUNK_DATA32& t, const std::uint8_t*) {
                 return IMAGE_SNAP_BY_ORDINAL32(t.u1.Ordinal) && IMAGE_ORDINAL32(t.u1.Ordinal) == ordinal;
               },
               replacement);
}

int hook_import_by_value(HMODULE module, void* original, void* replacement) {
  const auto base = reinterpret_cast<std::uint8_t*>(module);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir.VirtualAddress) return 0;
  int patched = 0;
  for (auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
    auto* iat = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + d->FirstThunk);
    for (; iat->u1.Function; ++iat) {
      if (reinterpret_cast<void*>(iat->u1.Function) != original) continue;
      DWORD prot = 0;
      if (!VirtualProtect(&iat->u1.Function, sizeof(DWORD), PAGE_READWRITE, &prot)) continue;
      iat->u1.Function = reinterpret_cast<DWORD>(replacement);
      VirtualProtect(&iat->u1.Function, sizeof(DWORD), prot, &prot);
      ++patched;
    }
  }
  return patched;
}

}  // namespace furn::win
