// Hosting layer for Wolf4SDL (see third_party/wolf4sdl): runs the game on its own thread with SDL's "dummy" video driver, hands every
// finished frame to the Furetro and feeds the overlay's keyboard and mouse into SDL. Audio is SDL's own.
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>

#include <SDL.h>
#include <SDL_mixer.h>

extern "C" {
// SDL's internal input entry points (SDL is linked statically)
void SDL_SetKeyboardFocus(SDL_Window* window);
int SDL_SendKeyboardKey(Uint8 state, SDL_Scancode scancode);
void SDL_SetMouseFocus(SDL_Window* window);
int SDL_SendMouseMotion(SDL_Window* window, Uint32 mouseID, int relative, int x, int y);
int SDL_SendMouseButton(SDL_Window* window, Uint32 mouseID, Uint8 state, Uint8 button);
}
extern SDL_Window* window;  // id_vl.cpp
extern "C" int wolf_wants_mouse(void);  // id_in.cpp
int wolf_main(int argc, char* argv[]);

volatile int wolf_paused = 0;

namespace {
std::string g_dir, g_game;
int g_mission = 0;
char g_msg[512] = "";
volatile LONG g_state = 0;  // 0 idle, 1 running, 2 ended
HANDLE g_thread = nullptr;
CRITICAL_SECTION g_cs;
bool g_cs_init = false;
uint32_t* g_pix = nullptr;
int g_w = 0, g_h = 0;
volatile LONG g_seq = 0;
bool g_focus_set = false;

std::string resolve(const char* p) {
  if (!p || !*p) return "";
  const bool absolute = p[0] == '\\' || p[0] == '/' || (p[1] == ':');
  if (absolute || g_dir.empty()) return p;
  return g_dir + "\\" + p;
}
void note(const char* s) {
  if (!s || !*s) return;
  strncpy(g_msg, s, sizeof g_msg - 1);
  g_msg[sizeof g_msg - 1] = 0;
  size_t n = strlen(g_msg);
  while (n && (g_msg[n - 1] == '\n' || g_msg[n - 1] == '\r')) g_msg[--n] = 0;
}
DWORD WINAPI game_thread(LPVOID) {
  SDL_SetHint(SDL_HINT_VIDEODRIVER, "dummy");
  SDL_SetMainReady();
  // 640x400 keeps the picture crisp and cheap to copy
  char a0[] = "wolf3d", a1[] = "--res", a2[] = "640", a3[] = "400", a4[] = "--nowait", a5[] = "--game", a7[] = "--mission", a8[2] = {0, 0};
  char game[16] = {};
  strncpy(game, g_game.c_str(), sizeof game - 1);
  char* argv[10] = {a0, a1, a2, a3, a4};
  int argc = 5;
  if (game[0]) { argv[argc++] = a5; argv[argc++] = game; }          // which game's data files to use (blank: whichever is found)
  if (g_mission > 0 && g_mission <= 3) { a8[0] = static_cast<char>('0' + g_mission); argv[argc++] = a7; argv[argc++] = a8; }  // Spear of Destiny mission packs
  argv[argc] = nullptr;
  wolf_main(argc, argv);
  InterlockedExchange(&g_state, 2);
  return 0;
}
}  // namespace

extern "C" {

void wolf_exit(int code) {
  if (code != 0 && !g_msg[0]) snprintf(g_msg, sizeof g_msg, "Wolfenstein 3D stopped (code %d)", code);
  SDL_Quit();
  InterlockedExchange(&g_state, 2);
  ExitThread(static_cast<DWORD>(code));
}
int wolf_open(const char* path, int flags, ...) {
  int mode = 0;
  if (flags & _O_CREAT) { va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap); }
  return _open(resolve(path).c_str(), flags, mode ? mode : 0600);
}
FILE* wolf_fopen(const char* path, const char* mode) { return fopen(resolve(path).c_str(), mode); }
long wolf_filesize(const char* path) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  if (!GetFileAttributesExA(resolve(path).c_str(), GetFileExInfoStandard, &d)) return -1;
  return static_cast<long>(d.nFileSizeLow);
}
int wolf_puts(const char* s) { note(s); return 0; }
int wolf_printf(const char* fmt, ...) {
  char b[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  note(b);
  return 0;
}
void wolf_frame_hook(void* sdl_surface) {
  SDL_Surface* s = static_cast<SDL_Surface*>(sdl_surface);
  if (!s || !s->pixels || s->format->BytesPerPixel != 4) return;
  if (!g_focus_set && window) {
    g_focus_set = true;
    SDL_SetKeyboardFocus(window);
    SDL_SetMouseFocus(window);
  }
  EnterCriticalSection(&g_cs);
  if (g_w != s->w || g_h != s->h || !g_pix) {
    delete[] g_pix;
    g_pix = new uint32_t[static_cast<size_t>(s->w) * static_cast<size_t>(s->h)];
    g_w = s->w;
    g_h = s->h;
  }
  const bool swap = s->format->Rmask == 0x000000FFu;
  for (int y = 0; y < s->h; ++y) {
    const uint32_t* src = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(s->pixels) + static_cast<size_t>(y) * static_cast<size_t>(s->pitch));
    uint32_t* dst = g_pix + static_cast<size_t>(y) * static_cast<size_t>(s->w);
    if (!swap) for (int x = 0; x < s->w; ++x) dst[x] = src[x] & 0x00FFFFFFu;
    else for (int x = 0; x < s->w; ++x) { const uint32_t v = src[x]; dst[x] = ((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF); }
  }
  InterlockedIncrement(&g_seq);
  LeaveCriticalSection(&g_cs);
}

// ---- API used by the Furetro ----
__declspec(dllexport) int wolf_start(const char* data_dir, const char* game, int mission) {
  if (!g_cs_init) { InitializeCriticalSection(&g_cs); g_cs_init = true; }
  if (g_thread) return 0;
  g_dir = data_dir ? data_dir : "";
  g_game = game ? game : "";
  g_mission = mission;
  g_msg[0] = 0;
  InterlockedExchange(&g_state, 1);
  g_thread = CreateThread(nullptr, 16 * 1024 * 1024, game_thread, nullptr, 0, nullptr);
  if (!g_thread) { InterlockedExchange(&g_state, 2); note("Could not start the game thread"); return 0; }
  return 1;
}
__declspec(dllexport) int wolf_status() { return static_cast<int>(g_state); }
__declspec(dllexport) const char* wolf_message() { return g_msg; }
__declspec(dllexport) int wolf_get_frame(uint32_t* dst, int cap_w, int cap_h, int* w, int* h, int* seq) {
  if (!g_cs_init) return 0;
  EnterCriticalSection(&g_cs);
  int ok = 0;
  if (g_pix && g_w > 0 && g_h > 0 && g_w <= cap_w && g_h <= cap_h) {
    memcpy(dst, g_pix, static_cast<size_t>(g_w) * static_cast<size_t>(g_h) * 4);
    *w = g_w; *h = g_h; *seq = g_seq;
    ok = 1;
  }
  LeaveCriticalSection(&g_cs);
  return ok;
}
__declspec(dllexport) void wolf_key(int scancode, int down) {
  if (g_state == 1 && g_focus_set && scancode > 0 && scancode < SDL_NUM_SCANCODES) SDL_SendKeyboardKey(down ? SDL_PRESSED : SDL_RELEASED, static_cast<SDL_Scancode>(scancode));
}
__declspec(dllexport) void wolf_mouse_move(int dx, int dy) {
  if (g_state == 1 && g_focus_set && (dx || dy)) SDL_SendMouseMotion(window, 0, 1, dx, dy);
}
__declspec(dllexport) void wolf_mouse_button(int button, int down) {  // 1 left, 2 middle, 3 right (SDL numbering)
  if (g_state == 1 && g_focus_set) SDL_SendMouseButton(window, 0, down ? SDL_PRESSED : SDL_RELEASED, static_cast<Uint8>(button));
}
__declspec(dllexport) void wolf_set_paused(int on) {
  wolf_paused = on;
  if (g_state == 1) { if (on) Mix_Pause(-1); else Mix_Resume(-1); }
}
__declspec(dllexport) int wolf_mouse_wanted_export() { return wolf_wants_mouse(); }
__declspec(dllexport) void wolf_quit() {
  if (g_state == 1) {
    SDL_Event e{};
    e.type = SDL_QUIT;
    SDL_PushEvent(&e);
  }
}
__declspec(dllexport) int wolf_wait_end(int ms) {
  if (!g_thread) return 1;
  const DWORD r = WaitForSingleObject(g_thread, static_cast<DWORD>(ms));
  if (r != WAIT_OBJECT_0) { TerminateThread(g_thread, 1); SDL_Quit(); }
  CloseHandle(g_thread);
  g_thread = nullptr;
  return 1;
}
}  // extern "C"
