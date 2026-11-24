/*
 * Furnarchy 4 module ABI (version 1).
 *
 * A module is a DLL exporting ONE symbol:
 *
 *     const FurnModuleVTable* furn_module_entry(uint32_t host_api_version,
 *                                               FurnModuleInfo* info);
 *
 * Design rules (so modules built years apart keep working):
 *   - Plain C, no C++ types, no STL, no exceptions across the boundary.
 *   - Every struct starts with `struct_size`; the host only reads fields inside the size
 *     the module reports and modules only use host fields inside the host's size.
 *   - All strings are NUL-terminated, 8-bit (Latin-1 for protocol text, UTF-8 for paths).
 *   - Everything is called on the client's UI thread.
 *
 * Use furn/module.hpp (C++ wrapper) instead of this header directly where possible.
 */
#ifndef FURN_MODULE_API_H
#define FURN_MODULE_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FURN_MODULE_API_VERSION 1u

#if defined(_WIN32)
#define FURN_EXPORT __declspec(dllexport)
#else
#define FURN_EXPORT __attribute__((visibility("default")))
#endif

/* Same numeric values as Furnarchy 2's Hide_Flags. */
enum FurnHide {
  FURN_HIDE_FILTERS = 0x1,
  FURN_HIDE_SCRIPTS = 0x2,
  FURN_HIDE_MODULES = 0x4,
  FURN_HIDE_WORLD = 0x8,
  FURN_HIDE_CLIENT = 0x10,
  FURN_HIDE_ALL = 0x1F
};

enum FurnRevision { FURN_REV_DRAFT = 0, FURN_REV_REVISING = 1, FURN_REV_FINAL = 2 };
enum FurnOrigin { FURN_ORIGIN_WIRE = 0, FURN_ORIGIN_GENERATED = 1 };
enum FurnConnLevel {
  FURN_CONN_DISCONNECTED = 0,
  FURN_CONN_CONNECTED = 32,
  FURN_CONN_MOTD_END = 64,
  FURN_CONN_LOGGED_IN = 128
};

enum FurnEventType {
  FURN_EVENT_START = 1,       /* module created; `text` = module root directory */
  FURN_EVENT_STOP,            /* about to be destroyed */
  FURN_EVENT_ENABLE,
  FURN_EVENT_DISABLE,
  FURN_EVENT_TICK,            /* `value` = milliseconds since the last tick (~160 ms) */
  FURN_EVENT_CONNECTED,       /* main socket connected */
  FURN_EVENT_DISCONNECTED,
  FURN_EVENT_LOGGED_IN,
  FURN_EVENT_PLAYER_INFO,     /* local player data changed */
  FURN_EVENT_SCREEN,          /* `value` = 0 title, 1 pick-em, 2 border/MOTD, 3 world */
  FURN_EVENT_CHATBOX,         /* `text` = line about to enter the chat box; return 1 to block */
  FURN_EVENT_PLAYER_MENU,     /* `text` = player name whose menu is opening */
  FURN_EVENT_WINDOW_CREATED,  /* `value` = HWND of the client window */
  FURN_EVENT_MESSAGE,         /* module-to-module: `text`/`value` are agreed between modules */
  FURN_EVENT_CONFIGURE,       /* the user asked to configure this module (icon bar / menu) */
  FURN_EVENT_FAST_TICK,       /* `value` = ms since the last fast tick (~30 ms); only while some module asked */
  FURN_EVENT_KEY,             /* key press while key capture is on: `value` = VK | (shift<<16); return 1 = handled */
  FURN_EVENT_MENU_COMMAND     /* a menu item added with menu_add() was chosen: `value` = its id, `text` = the player the menu was opened for */
};

typedef struct FurnEvent {
  uint32_t struct_size;
  uint32_t type;       /* FurnEventType */
  uintptr_t value;
  const char* text;
} FurnEvent;

typedef struct FurnLine {
  uint32_t struct_size;
  const char* text;
  uint32_t origin;     /* FurnOrigin */
  uint32_t revision;   /* FurnRevision */
  size_t number;
} FurnLine;

/* An avatar the server has told the client about. */
typedef struct FurnAvatar {
  uint32_t struct_size;
  uint32_t uid;
  int32_t x, y;
  uint32_t frame;
  char name[64];   /* display name */
} FurnAvatar;

/* Services the host offers to modules. Valid for the lifetime of the module instance. */
typedef struct FurnHost {
  uint32_t struct_size;
  uint32_t api_version;
  /* Show text in the chat box (markup allowed). `is_error` also logs it. */
  void (*speak)(const char* text, int is_error);
  /* Run a Furnarchy command as if the user typed the command prefix + `command`. */
  void (*run_command)(const char* command, int noecho);
  /* Queue a generated line as if the client (outbound) / server (inbound) sent it. */
  void (*send_to_server)(const char* line);
  void (*send_to_client)(const char* line);
  /* Inside a line handler: replace the text / hide the line from later stages. */
  void (*revise_line)(const char* text);
  void (*hide_line)(uint32_t hide_flags);
  uint32_t (*hidden_flags)(void);
  int (*connection_level)(void);        /* FurnConnLevel */
  const char* (*data_dir)(void);        /* per-module writable directory (UTF-8), exists */
  uint32_t (*client_crc)(void);
  int (*client_hooks_ok)(void);         /* nonzero if chatbox/player-menu hooks are active */
  /* Register a chat command name (without prefix) to receive on_command(). */
  void (*register_command)(const char* name);
  /* ---- added after the first release; check struct_size before using ---- */
  /* Description tags: text appended to the player's description (e.g. "[AFF 5m]"). */
  int (*desctag_register)(void);
  void (*desctag_set)(int id, const char* text);   /* "" hides the tag */
  void (*desctag_unregister)(int id);
  /* Display name of the logged-in character ("" until known). */
  const char* (*player_name)(void);
  /* Milliseconds since the last key press or mouse click in the client window. */
  uint32_t (*idle_ms)(void);
  /* Plays a system sound by name (Asterisk, Beep, Exclamation, Hand, Question) or a .wav path. 0 = ok. */
  int (*play_sound)(const char* sound_or_wav);
  /* Reference-counted: while any module asks, FURN_EVENT_FAST_TICK is sent every ~30 ms. */
  void (*fast_tick)(int on);
  /* Reference-counted: while on, every key press is delivered as FURN_EVENT_KEY and kept from the client. */
  void (*key_capture)(int on);
  /* World state. All return nonzero on success. */
  int (*world_camera)(int* x, int* y);
  int (*world_self)(FurnAvatar* out);                              /* the avatar named like the local player */
  int (*world_find)(const char* name, int prefix, FurnAvatar* out);
  int (*world_list)(int index, FurnAvatar* out);                   /* 0 past the end */
  /* The create line for an avatar at its current position (valid until the next call); NULL if unknown. */
  const char* (*world_create_line)(uint32_t uid);
  /* The local player's description (as last sent or looked up) and colour code; "" until known. Valid until the next call. */
  const char* (*self_description)(void);
  const char* (*self_colors)(void);
  /* The client's top-level window (HWND) or NULL. */
  void* (*client_window)(void);
  /* Tells the description tag `id` what its text looks like (prefix ... suffix), so a stale copy kept by the server
     can be removed when your description is read back at login. */
  void (*desctag_strip)(int id, const char* prefix, const char* suffix);
  /* Puts `text` into the client's chat input box at the caret and brings the game window forward, WITHOUT sending it.
     Returns 1 if inserted, 0 if the input box was not found and the text was copied to the clipboard instead, -1 on failure. */
  int (*insert_input)(const char* text);
  /* Adds an item to the client's player right-click menu. Returns its id (> 0) or 0 if the client menu can't be extended.
     Choosing it sends FURN_EVENT_MENU_COMMAND to every module (compare the id). FURN_EVENT_PLAYER_MENU arrives first,
     so menu_check() can be set for that player. */
  int (*menu_add)(const char* label);
  void (*menu_remove)(int id);
  void (*menu_check)(int id, int checked);
  /* Scripting is part of the proxy core. These let the Director module (or any module) manage scripts.
     script_state() returns lines "A|name|autorun(0/1)" for every script in the scripts folder and "R|id|name" for every
     running script. script_run returns the new script's id (0 = failed, the reason was shown in chat); script_kill takes a
     name or id and returns how many scripts it stopped. Returned strings stay valid until the next call. */
  const char* (*script_state)(void);
  int (*script_run)(const char* name, const char* args);
  int (*script_kill)(const char* name_or_id);
  void (*script_autorun)(const char* name, int on);
  const char* (*script_dir)(void);
  /* Description. desc_set_base sends `text` as your description now, with every description tag appended (use it instead of
     sending a desc line yourself, which would leave the tags off). desc_long_set gives the long description that replaces the
     short one the client sends at login, and applies it at once if you are already logged in; "" clears it and puts the
     client's own description back. Both return nothing; the text can be much longer than the client's own box allows. */
  void (*desc_set_base)(const char* text);
  void (*desc_long_set)(const char* text);
} FurnHost;

typedef struct FurnModuleInfo {
  uint32_t struct_size;
  const char* name;
  const char* version;
  const char* author;
  const char* description;
} FurnModuleInfo;

typedef struct FurnModuleVTable {
  uint32_t struct_size;
  void* (*create)(const FurnHost* host);                 /* may return NULL to refuse to load */
  void (*destroy)(void* instance);
  intptr_t (*on_event)(void* instance, const FurnEvent* ev);
  void (*on_inbound)(void* instance, const FurnLine* line);    /* server -> client */
  void (*on_outbound)(void* instance, const FurnLine* line);   /* client -> server */
  int (*on_command)(void* instance, int argc, const char* const* argv); /* nonzero = handled */
} FurnModuleVTable;

typedef const FurnModuleVTable* (*FurnModuleEntryFn)(uint32_t host_api_version,
                                                     FurnModuleInfo* info);

#ifdef __cplusplus
} /* extern "C" */
#endif
#endif /* FURN_MODULE_API_H */
