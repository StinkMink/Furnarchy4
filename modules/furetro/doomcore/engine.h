#pragma once
/* Thin wrapper over PureDOOM (a single-header Doom port, GPL v2 - see third_party/puredoom). It is compiled in its own
   translation unit because it brings its own libc replacements. */
#ifdef __cplusplus
extern "C" {
#endif
typedef void* (*eng_open_fn)(const char* name, const char* mode);
typedef void (*eng_close_fn)(void* h);
typedef int (*eng_read_fn)(void* h, void* buf, int n);
typedef int (*eng_write_fn)(void* h, const void* buf, int n);
typedef int (*eng_seek_fn)(void* h, int off, int origin);
typedef int (*eng_tell_fn)(void* h);
typedef int (*eng_eof_fn)(void* h);
typedef void (*eng_print_fn)(const char* s);
typedef void* (*eng_malloc_fn)(int n);
typedef void (*eng_free_fn)(void* p);
typedef void (*eng_time_fn)(int* sec, int* usec);
typedef void (*eng_exit_fn)(int code);
typedef char* (*eng_getenv_fn)(const char* v);

void eng_hooks(eng_open_fn o, eng_close_fn c, eng_read_fn r, eng_write_fn w, eng_seek_fn s, eng_tell_fn t, eng_eof_fn e, eng_print_fn p,
               eng_malloc_fn m, eng_free_fn f, eng_time_fn tm, eng_exit_fn x, eng_getenv_fn g);
void eng_init(int argc, char** argv, int flags);
void eng_update(void);
void eng_resync(void); /* forget the time spent paused so the game does not fast-forward */
const unsigned char* eng_frame_rgba(void); /* 320 x 200, RGBA */
void eng_key(int doom_key, int down);
void eng_mouse(int dx, int dy);
void eng_button(int button, int down);
int eng_menu_active(void);
const short* eng_sound(void); /* 512 stereo 16-bit samples at 11025 Hz */
unsigned long eng_midi(void); /* next MIDI short message, 0 when none */
int eng_in_level(void);
#ifdef __cplusplus
}
#endif
