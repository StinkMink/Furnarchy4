#define DOOM_IMPLEMENTATION
#include "../../../third_party/puredoom/PureDOOM.h"
#include "engine.h"

void eng_hooks(eng_open_fn o, eng_close_fn c, eng_read_fn r, eng_write_fn w, eng_seek_fn s, eng_tell_fn t, eng_eof_fn e, eng_print_fn p,
               eng_malloc_fn m, eng_free_fn f, eng_time_fn tm, eng_exit_fn x, eng_getenv_fn g) {
  doom_set_file_io((doom_open_fn)o, (doom_close_fn)c, (doom_read_fn)r, (doom_write_fn)w, (doom_seek_fn)s, (doom_tell_fn)t, (doom_eof_fn)e);
  doom_set_print((doom_print_fn)p);
  doom_set_malloc((doom_malloc_fn)m, (doom_free_fn)f);
  doom_set_gettime((doom_gettime_fn)tm);
  doom_set_exit((doom_exit_fn)x);
  doom_set_getenv((doom_getenv_fn)g);
}
void eng_init(int argc, char** argv, int flags) {
  doom_set_default_int("mouse_move", 0);
  doom_init(argc, argv, flags);
}
void eng_resync(void) { last_update_time = I_GetTime(); }
/* Vanilla Doom keeps only the LAST mouse event it is given per game tic, so the deltas are summed here and handed over once per tic. */
static int pending_mouse_dx = 0;
void eng_update(void) {
  int now = I_GetTime();
  int delta = now - last_update_time;
  while (delta-- > 0) {
    if (pending_mouse_dx) { doom_mouse_move(pending_mouse_dx, 0); pending_mouse_dx = 0; }
    if (is_wiping_screen) D_UpdateWipe(); else D_DoomLoop();
  }
  last_update_time = now;
}
const unsigned char* eng_frame_rgba(void) { return doom_get_framebuffer(4); }
void eng_key(int k, int down) { if (down) doom_key_down((doom_key_t)k); else doom_key_up((doom_key_t)k); }
void eng_mouse(int dx, int dy) { (void)dy; pending_mouse_dx += dx; }
void eng_button(int b, int down) { if (down) doom_button_down((doom_button_t)b); else doom_button_up((doom_button_t)b); }
const short* eng_sound(void) { return doom_get_sound_buffer(); }
unsigned long eng_midi(void) { return doom_tick_midi(); }
int eng_menu_active(void) { extern doom_boolean menuactive; return menuactive ? 1 : 0; }
int eng_in_level(void) { extern gamestate_t gamestate; return gamestate == GS_LEVEL; }
