// Freestanding 32-bit Linux process that executes the REAL stubs produced by furn/x86.hpp
// against fake client functions, to verify register/stack behaviour. Run via CTest only when the
// toolchain can target -m32.
#include "furn/x86.hpp"

static int sys_write(const char* m, int n) { int r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(4), "b"(1), "c"(m), "d"(n) : "memory"); return r; }
static void sys_exit(int c) { __asm__ volatile("int $0x80" ::"a"(1), "b"(c)); }
static void* sys_mmap(unsigned len) { unsigned a[6] = {0, len, 7, 0x22, (unsigned)-1, 0}; int r; __asm__ volatile("int $0x80" : "=a"(r) : "a"(90), "b"(a) : "memory"); return (void*)r; }
static int streq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int fails;
#define CHECK(c, m) do { if (!(c)) { sys_write("FAIL: " m "\n", sizeof("FAIL: " m "\n") - 1); fails++; } else sys_write("ok:   " m "\n", sizeof("ok:   " m "\n") - 1); } while (0)

static const char* g_seen_line; static void* g_seen_this; static int g_seen_edx, g_seen_arg;
static const char* g_menu_name;
extern "C" const char* cb_addline(const char* line) {
  if (streq(line, "CANCEL")) return 0;
  if (streq(line, "HELLO")) return "REPLACED";
  return line;
}
extern "C" void cb_menu(const char* name) { g_menu_name = name; }

static unsigned g_ll_arg, g_gp_mod, g_gp_name, g_blk_arg; static int g_entry_hit;
extern "C" __attribute__((stdcall)) unsigned fake_LoadLibraryW(unsigned path) { g_ll_arg = path; return 0x7000; }
extern "C" __attribute__((stdcall)) unsigned fake_GetProcAddress(unsigned mod, unsigned name);
extern "C" unsigned fake_ready(unsigned block) { g_blk_arg = block; return 0; }
extern "C" __attribute__((stdcall)) unsigned fake_GetProcAddress(unsigned mod, unsigned name) {
  g_gp_mod = mod; g_gp_name = name; return name == 0xDEAD ? 0 : (unsigned)(uintptr_t)&fake_ready;
}
extern "C" void fake_entry() { g_entry_hit = 1; }

extern "C" void _start(void) {
  using namespace furn::x86;
  uint8_t* buf = (uint8_t*)sys_mmap(4096);
  uint8_t* f = buf; uint8_t* q = f;
  for (uint8_t c : kAddLinePrologue) *q++ = c;
  *q++ = 0x56;                                          // (matches real code: push esi follows)
  *q++ = 0x8B; *q++ = 0x45; *q++ = 0x08;                // mov eax,[ebp+8]
  *q++ = 0xA3; *(const char***)q = &g_seen_line; q += 4;
  *q++ = 0x89; *q++ = 0x0D; *(void***)q = &g_seen_this; q += 4;
  *q++ = 0x5E; *q++ = 0x5D; *q++ = 0xC2; *q++ = 0x10; *q++ = 0x00;
  uint8_t* m = buf + 256; q = m;
  for (uint8_t c : kPlayerMenuPrologue) *q++ = c;
  *q++ = 0x89; *q++ = 0x0D; *(void***)q = &g_seen_this; q += 4;
  *q++ = 0x89; *q++ = 0x15; *(int**)q = &g_seen_edx; q += 4;
  *q++ = 0x8B; *q++ = 0x45; *q++ = 0x08;
  *q++ = 0xA3; *(int**)q = &g_seen_arg; q += 4;
  *q++ = 0x8B; *q++ = 0xE5; *q++ = 0x5D; *q++ = 0xC3;

  uint8_t* s1 = buf + 1024;
  uint8_t* s2 = buf + 1536;
  build_addline_stub(s1, (uint32_t)(uintptr_t)s1, (uint32_t)(uintptr_t)f, (uint32_t)(uintptr_t)&cb_addline);
  build_playermenu_stub(s2, (uint32_t)(uintptr_t)s2, (uint32_t)(uintptr_t)m, (uint32_t)(uintptr_t)&cb_menu);
  write_hook_jump(f, (uint32_t)(uintptr_t)f, (uint32_t)(uintptr_t)s1, 6);
  write_hook_jump(m, (uint32_t)(uintptr_t)m, (uint32_t)(uintptr_t)s2, 9);

  int esp0, esp1; const char* L;
  __asm__ volatile("mov %%esp,%0" : "=m"(esp0));
  g_seen_line = 0; L = "plain";
  __asm__ volatile("push $0; push $0; push $0x1234; push %0; mov $0xABCD0001,%%ecx; call *%1" ::"r"(L), "r"(f) : "eax", "ecx", "edx", "memory");
  __asm__ volatile("mov %%esp,%0" : "=m"(esp1));
  CHECK(esp0 == esp1, "AddLine passthrough: stack balanced");
  CHECK(g_seen_line == L, "AddLine passthrough: same line");
  CHECK(g_seen_this == (void*)0xABCD0001, "AddLine passthrough: ECX preserved");
  g_seen_line = 0; L = "HELLO";
  __asm__ volatile("push $0; push $0; push $0x1234; push %0; mov $0xABCD0002,%%ecx; call *%1" ::"r"(L), "r"(f) : "eax", "ecx", "edx", "memory");
  __asm__ volatile("mov %%esp,%0" : "=m"(esp1));
  CHECK(esp0 == esp1, "AddLine replace: stack balanced");
  CHECK(g_seen_line && streq(g_seen_line, "REPLACED"), "AddLine replace: replacement delivered");
  g_seen_line = (const char*)0x77; L = "CANCEL";
  __asm__ volatile("push $0; push $0; push $0x1234; push %0; mov $0xABCD0003,%%ecx; call *%1" ::"r"(L), "r"(f) : "eax", "ecx", "edx", "memory");
  __asm__ volatile("mov %%esp,%0" : "=m"(esp1));
  CHECK(esp0 == esp1, "AddLine cancel: stack balanced");
  CHECK(g_seen_line == (const char*)0x77, "AddLine cancel: original not run");
  g_seen_this = 0; g_seen_edx = 0; g_seen_arg = 0; g_menu_name = 0; L = "Some Furre";
  __asm__ volatile("push $1; mov $1,%%edx; mov %0,%%ecx; call *%1; add $4,%%esp" ::"r"(L), "r"(m) : "eax", "ecx", "edx", "memory");
  __asm__ volatile("mov %%esp,%0" : "=m"(esp1));
  CHECK(esp0 == esp1, "playermenu: stack balanced");
  CHECK(g_menu_name == L, "playermenu: callback got name");
  CHECK(g_seen_this == (void*)L && g_seen_edx == 1 && g_seen_arg == 1, "playermenu: ECX/EDX/arg intact");
  // ---- loader stub
  uint8_t* s3 = buf + 2048;
  auto run_loader = [&](unsigned name) {
    build_loader_stub(s3, (uint32_t)(uintptr_t)s3, (uint32_t)(uintptr_t)&fake_LoadLibraryW,
                      (uint32_t)(uintptr_t)&fake_GetProcAddress, 0x1111, name, 0x2222,
                      (uint32_t)(uintptr_t)&fake_entry);
    g_entry_hit = 0; g_blk_arg = 0;
    int e0, e1;
    __asm__ volatile("mov %%esp,%0" : "=m"(e0));
    __asm__ volatile("call *%0" ::"r"(s3) : "eax", "ecx", "edx", "memory");
    __asm__ volatile("mov %%esp,%0" : "=m"(e1));
    return e0 == e1;
  };
  CHECK(run_loader(0x3333), "loader stub: runs and returns to entry, stack balanced");
  CHECK(g_ll_arg == 0x1111 && g_gp_mod == 0x7000 && g_gp_name == 0x3333, "loader stub: API arguments");
  CHECK(g_blk_arg == 0x2222 && g_entry_hit == 1, "loader stub: export called with block, then entry");
  CHECK(run_loader(0xDEAD), "loader stub: missing export is skipped");
  CHECK(g_blk_arg == 0 && g_entry_hit == 1, "loader stub: no export call but entry still reached");
  sys_exit(fails ? 1 : 0);
}
