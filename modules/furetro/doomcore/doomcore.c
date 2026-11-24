/* doomcore.dll: runs a Doom IWAD (plus an optional PWAD) inside the Furnarchy Furetro. Every game session loads a fresh copy of
   this DLL, because the engine keeps all of its state in globals and cannot be restarted in place. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
__declspec(dllimport) unsigned long __stdcall GetTickCount(void);
#define PATHSEP "\\"
#else  /* native build, only used by the unit-test harness */
#include <time.h>
#define EXPORT
#define _snprintf snprintf
#define PATHSEP "/"
static unsigned long GetTickCount(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (unsigned long)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
#endif

static jmp_buf g_jb;
static int g_jb_set = 0, g_ended = 0, g_started = 0;
static char g_msg[480];
static char g_savedir[300];
static char g_real_iwad[520];
static char g_pretend[16];
static const char* g_virt = "/furnarchy_iwad";
static unsigned g_pixels[320 * 200];

static int ieq(const char* a, const char* b) {
  for (; *a && *b; ++a, ++b) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; }
  return *a == *b;
}
static const char* base_of(const char* p) {
  const char* b = p;
  for (; *p; ++p) if (*p == '/' || *p == '\\') b = p + 1;
  return b;
}
static void h_print(const char* s) {
  size_t n = strlen(g_msg), m = strlen(s);
  if (n + m >= sizeof g_msg) { size_t drop = n + m - sizeof g_msg + 1; if (drop > n) drop = n; memmove(g_msg, g_msg + drop, n - drop + 1); n -= drop; }
  strncat(g_msg, s, sizeof g_msg - n - 1);
}
static void* h_malloc(int n) { return malloc((size_t)n); }
static void h_free(void* p) { free(p); }
static void* h_open(const char* name, const char* mode) {
  char path[620];
  const char* b = base_of(name);
  size_t vl = strlen(g_virt);
  if (strncmp(name, g_virt, vl) == 0) return ieq(b, g_pretend) ? fopen(g_real_iwad, "rb") : NULL;  // only the chosen IWAD "exists"
  if (mode[0] == 'w' || mode[0] == 'a' || ieq(b, ".doomrc") || ieq(b, "default.cfg") || strncmp(b, "doomsav", 7) == 0) {
    _snprintf(path, sizeof path, "%s" PATHSEP "%s", g_savedir, b);
    return fopen(path, mode);
  }
  return fopen(name, mode);
}
static void h_close(void* f) { fclose((FILE*)f); }
static int h_read(void* f, void* b, int n) { return (int)fread(b, 1, (size_t)n, (FILE*)f); }
static int h_write(void* f, const void* b, int n) { return (int)fwrite(b, 1, (size_t)n, (FILE*)f); }
static int h_seek(void* f, int o, int w) { return fseek((FILE*)f, o, w); }
static int h_tell(void* f) { return (int)ftell((FILE*)f); }
static int h_eof(void* f) { return feof((FILE*)f); }
static void h_time(int* sec, int* usec) { unsigned long ms = GetTickCount() + 5000; *sec = (int)(ms / 1000); *usec = (int)(ms % 1000) * 1000; }
static void h_exit(int code) {
  (void)code;
  g_ended = 1;
  if (g_jb_set) longjmp(g_jb, 1);
}
static char* h_getenv(const char* v) {
  if (ieq(v, "DOOMWADDIR")) return (char*)g_virt;
  if (ieq(v, "HOME")) return g_savedir;
  return 0;
}

/* Which commercial IWAD name the engine should believe this file is, from the maps it holds. */
static int classify(const char* path, char* err, size_t errn) {
  unsigned char hd[12], e[16];
  int have1 = 0, have2 = 0, have4 = 0, haveMap = 0, heretic = 0, hexen = 0, strife = 0;
  FILE* f = fopen(path, "rb");
  if (!f) { _snprintf(err, errn, "cannot open the IWAD: %s", path); return 0; }
  if (fread(hd, 1, 12, f) != 12 || (memcmp(hd, "IWAD", 4) != 0)) {
    fclose(f);
    _snprintf(err, errn, "%s is not an IWAD (pick doom.wad, doom2.wad, freedoom1/2.wad ... as the IWAD; map packs go in 'Extra WAD')", base_of(path));
    return 0;
  }
  {
    unsigned n = hd[4] | (hd[5] << 8) | (hd[6] << 16) | ((unsigned)hd[7] << 24), ofs = hd[8] | (hd[9] << 8) | (hd[10] << 16) | ((unsigned)hd[11] << 24), i;
    fseek(f, (long)ofs, SEEK_SET);
    for (i = 0; i < n && i < 20000; ++i) {
      if (fread(e, 1, 16, f) != 16) break;
      if (memcmp(e + 8, "MAP01\0\0\0", 8) == 0) haveMap = 1;
      if (memcmp(e + 8, "E1M1\0\0\0\0", 8) == 0) have1 = 1;
      if (memcmp(e + 8, "E2M1\0\0\0\0", 8) == 0) have2 = 1;
      if (memcmp(e + 8, "E4M1\0\0\0\0", 8) == 0) have4 = 1;
      if (memcmp(e + 8, "MUS_E1M1", 8) == 0) heretic = 1;   /* lumps only the other id engine games have */
      if (memcmp(e + 8, "SNDSEQ\0\0", 8) == 0) hexen = 1;
      if (memcmp(e + 8, "SCRIPT01", 8) == 0) strife = 1;
    }
  }
  fclose(f);
  if (heretic || hexen || strife) {
    _snprintf(err, errn, "%s is a %s IWAD. This engine runs Doom, Doom II, Final Doom (TNT, Plutonia) and Freedoom; Heretic, Hexen and Strife are not supported", base_of(path), hexen ? "Hexen" : heretic ? "Heretic" : "Strife");
    return 0;
  }
  if (haveMap) strcpy(g_pretend, "doom2.wad");
  else if (have4) strcpy(g_pretend, "doomu.wad");
  else if (have2) strcpy(g_pretend, "doom.wad");
  else if (have1) strcpy(g_pretend, "doom1.wad");
  else { _snprintf(err, errn, "%s has no Doom maps (Heretic, Hexen and Strife are not supported)", base_of(path)); return 0; }
  return 1;
}

/* 0 = started. Otherwise err holds the reason. */
EXPORT int dc_start(const char* iwad, const char* pwad, const char* savedir, char* err, int errn) {
  char* argv[4 + 16];
  static char wads[1200];
  int argc = 0;
  err[0] = 0;
  if (g_started) { _snprintf(err, (size_t)errn, "already started"); return 1; }
  if (!iwad || !*iwad) { _snprintf(err, (size_t)errn, "no IWAD chosen"); return 1; }
  strncpy(g_savedir, savedir && *savedir ? savedir : ".", sizeof g_savedir - 1);
  strncpy(g_real_iwad, iwad, sizeof g_real_iwad - 1);
  if (!classify(iwad, err, (size_t)errn)) return 1;
  argv[argc++] = "doom";
  if (pwad && *pwad) {  /* several map packs are separated by '|' and load in that order */
    char* p;
    strncpy(wads, pwad, sizeof wads - 1);
    argv[argc++] = "-file";
    for (p = wads; *p && argc < 4 + 15; ) {
      argv[argc++] = p;
      while (*p && *p != '|') ++p;
      if (*p == '|') *p++ = 0;
    }
  }
  argv[argc] = 0;
  eng_hooks(h_open, h_close, h_read, h_write, h_seek, h_tell, h_eof, h_print, h_malloc, h_free, h_time, h_exit, h_getenv);
  g_msg[0] = 0;
  if (setjmp(g_jb) == 0) {
    g_jb_set = 1;
    eng_init(argc, argv, 8);  /* darken the menu background */
    g_jb_set = 0;
  } else {
    g_jb_set = 0;
    _snprintf(err, (size_t)errn, "Doom stopped while starting: %s", g_msg);
    return 1;
  }
  g_started = 1;
  return 0;
}
/* 1 while the game runs, 0 once it has quit or failed */
EXPORT int dc_update(void) {
  if (!g_started || g_ended) return 0;
  if (setjmp(g_jb) == 0) {
    g_jb_set = 1;
    eng_update();
    g_jb_set = 0;
  } else {
    g_jb_set = 0;
  }
  return !g_ended;
}
EXPORT const unsigned* dc_frame(int* w, int* h) {
  int i;
  const unsigned char* p;
  if (!g_started) return 0;
  p = eng_frame_rgba();
  for (i = 0; i < 320 * 200; ++i) g_pixels[i] = ((unsigned)p[i * 4] << 16) | ((unsigned)p[i * 4 + 1] << 8) | p[i * 4 + 2];  /* 0x00RRGGBB = BGRA in memory */
  *w = 320; *h = 200;
  return g_pixels;
}
EXPORT void dc_key(int k, int down) { if (g_started && !g_ended && setjmp(g_jb) == 0) { g_jb_set = 1; eng_key(k, down); g_jb_set = 0; } else g_jb_set = 0; }
EXPORT void dc_mouse(int dx, int dy) { if (g_started && !g_ended) eng_mouse(dx, dy); }
EXPORT void dc_button(int b, int down) { if (g_started && !g_ended) eng_button(b, down); }
EXPORT const short* dc_sound(void) { return g_started && !g_ended ? eng_sound() : 0; }
EXPORT unsigned long dc_midi(void) { return g_started && !g_ended ? eng_midi() : 0; }
EXPORT int dc_menu_active(void) { return g_started && !g_ended ? eng_menu_active() : 0; }
EXPORT void dc_resync(void) { if (g_started && !g_ended) eng_resync(); }
EXPORT int dc_in_level(void) { return g_started && !g_ended ? eng_in_level() : 0; }
EXPORT const char* dc_message(void) { return g_msg; }
