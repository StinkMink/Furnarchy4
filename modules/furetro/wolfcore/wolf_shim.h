#pragma once
// Included into every Wolf4SDL source file: redirects the few things that must not touch the host process (exit, console output,
// the working directory) to the hosting layer in wolf_host.cpp.
#include <stdio.h>
#include <stdlib.h>
#ifdef __cplusplus
extern "C" {
#endif
void wolf_exit(int code);
int wolf_open(const char* path, int flags, ...);
FILE* wolf_fopen(const char* path, const char* mode);
long wolf_filesize(const char* path);
int wolf_puts(const char* s);
int wolf_printf(const char* fmt, ...);
void wolf_frame_hook(void* sdl_surface);
extern volatile int wolf_paused;
#ifdef __cplusplus
}
#endif
