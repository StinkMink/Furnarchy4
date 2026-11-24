#include "injector.hpp"

#include <cstring>
#include <vector>

#include "furn/x86.hpp"
#include "win_util.hpp"

namespace furn::win {

namespace {
struct Handle {
  HANDLE h = nullptr;
  ~Handle() { if (h) CloseHandle(h); }
};

bool read_remote(HANDLE proc, const void* addr, void* out, SIZE_T n) {
  SIZE_T got = 0;
  return ReadProcessMemory(proc, addr, out, n, &got) && got == n;
}
bool write_remote(HANDLE proc, void* addr, const void* data, SIZE_T n) {
  SIZE_T put = 0;
  return WriteProcessMemory(proc, addr, data, n, &put) && put == n;
}
}  // namespace

DWORD launch_with_furnarchy(const LaunchOptions& opt, std::string* error) {
  auto fail = [&](const char* what) {
    const DWORD e = GetLastError();
    if (error) *error = std::string(what) + " (Win32 error " + std::to_string(e) + ")";
    return e ? e : ERROR_GEN_FAILURE;
  };

  std::wstring cmd = L"\"" + opt.exe.wstring() + L"\"";
  if (!opt.command_line.empty()) cmd += L" " + opt.command_line;

  STARTUPINFOW si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  const std::wstring workdir = opt.exe.parent_path().wstring();
  if (!CreateProcessW(opt.exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr,
                      workdir.c_str(), &si, &pi))
    return fail("CreateProcess failed");
  Handle process{pi.hProcess}, thread{pi.hThread};

  auto abort_launch = [&](const char* what) {
    const DWORD e = fail(what);
    TerminateProcess(pi.hProcess, 1);
    return e;
  };

  // Entry point of the (not yet running) client: read it from its PE header via the new process.
  CONTEXT ctx{};
  ctx.ContextFlags = CONTEXT_INTEGER;
  if (!GetThreadContext(pi.hThread, &ctx)) return abort_launch("GetThreadContext failed");
  // At process start EAX holds the exe entry point, EBX the PEB.
  const std::uint32_t entry = ctx.Eax;
  std::uint32_t peb_image_base = 0;
  if (!read_remote(pi.hProcess, reinterpret_cast<const void*>(ctx.Ebx + 8), &peb_image_base, 4))
    return abort_launch("cannot read the client's PEB");
  if (entry < peb_image_base) return abort_launch("unexpected client entry point");

  InjectBlock block{};
  block.entry_va = entry;
  if (!read_remote(pi.hProcess, reinterpret_cast<const void*>(entry), block.original, sizeof block.original))
    return abort_launch("cannot read client entry bytes");

  // Remote data: [path (wide)] [export name] [InjectBlock] [stub]
  const std::wstring path = opt.dll.wstring();
  const char* export_name = "furn_inject_ready";
  constexpr std::size_t kMaxPathChars = 32767;  // the longest path Windows allows
  if (path.size() > kMaxPathChars) return abort_launch("DLL path too long");
  const std::size_t name_bytes = std::strlen(export_name) + 1;
  const x86::BlobLayout lay = x86::plan_blob(path.size(), sizeof block, name_bytes);
  std::vector<std::uint8_t> blob(lay.total, 0);  // sized first, then filled: nothing below can write past the end
  const std::size_t path_off = lay.path_off, name_off = lay.name_off, block_off = lay.block_off, stub_off = lay.stub_off;
  std::memcpy(blob.data() + path_off, path.c_str(), (path.size() + 1) * sizeof(wchar_t));
  std::memcpy(blob.data() + name_off, export_name, name_bytes);
  std::memcpy(blob.data() + block_off, &block, sizeof block);

  auto* remote = static_cast<std::uint8_t*>(
      VirtualAllocEx(pi.hProcess, nullptr, blob.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));  // written first, then made read+execute
  if (!remote) return abort_launch("VirtualAllocEx failed");
  const auto rbase = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(remote));

  // kernel32 is mapped at the same address in every process within a boot session.
  const HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
  const auto load_library = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(GetProcAddress(k32, "LoadLibraryW")));
  const auto get_proc = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(GetProcAddress(k32, "GetProcAddress")));

  x86::build_loader_stub(blob.data() + stub_off, rbase + static_cast<std::uint32_t>(stub_off), load_library, get_proc,
                         rbase + static_cast<std::uint32_t>(path_off), rbase + static_cast<std::uint32_t>(name_off),
                         rbase + static_cast<std::uint32_t>(block_off), entry);
  if (!write_remote(pi.hProcess, remote, blob.data(), blob.size())) return abort_launch("WriteProcessMemory (stub) failed");
  {
    DWORD prev = 0;  // the stub only reads this block, so the whole allocation can be read+execute (never writable and executable together)
    if (!VirtualProtectEx(pi.hProcess, remote, blob.size(), PAGE_EXECUTE_READ, &prev)) return abort_launch("VirtualProtectEx (stub) failed");
  }

  // Patch `jmp stub` over the first 5 bytes of the entry point.
  std::uint8_t jmp[5];
  x86::write_hook_jump(jmp, entry, rbase + static_cast<std::uint32_t>(stub_off), 5);
  DWORD old = 0;
  if (!VirtualProtectEx(pi.hProcess, reinterpret_cast<void*>(entry), 5, PAGE_EXECUTE_READWRITE, &old))
    return abort_launch("VirtualProtectEx failed");
  if (!write_remote(pi.hProcess, reinterpret_cast<void*>(entry), jmp, 5)) return abort_launch("cannot patch client entry");
  VirtualProtectEx(pi.hProcess, reinterpret_cast<void*>(entry), 5, old, &old);
  FlushInstructionCache(pi.hProcess, reinterpret_cast<void*>(entry), 5);

  if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) return abort_launch("ResumeThread failed");
  return 0;
}

}  // namespace furn::win
