# Furnarchy 4 - release source

The minimum needed to build and run Furnarchy 4: the proxy (`furn4.dll`), the launcher (`furnarchy4.exe`),
the embedder (`furnarchy4-embed.exe`), every module, and the scripts. Tests, design notes and the character
screen (Curses) is not in this package.

Furnarchy 4 is a C++20 rewrite of the Furnarchy proxy for the Feb-2017 (3.x) Furcadia client. It sits between
the client and the game server, runs every protocol line through a pipeline (filters, scripts, modules, world),
adds `@commands`, and loads modules as DLLs.

> `furnarchy.log` next to `furn4.dll` says what happened when something goes wrong.

## Build (Windows, 32-bit - Furcadia is a 32-bit program)

You need CMake 3.21 or newer and either Visual Studio 2022 (C++ workload) or clang-cl with Ninja.

```
cmake --preset msvc-x86                              (or: cmake --preset clang-x86)
cmake --build --preset msvc-x86-release
cmake --build build/msvc-x86 --config Release --target release
```

The last step assembles a ready-to-run folder at `build/msvc-x86/release` (for the clang preset,
`build/clang-x86/release`): executables, `furn4.dll`, `modules\<name>\<name>.dll` with each module's
`module.ini` and icon, `memlocs\`, `skin\`, `scripts\`, `data\amp\` (Amp's widget and settings) and the run guide.
Copy that folder wherever you like.

## Run

1. Open the release folder. If Furcadia is not installed in the default place, edit `launch.ini`
   (`client=C:\...\Furcadia.exe`).
2. Run `furnarchy4.exe`. It starts Furcadia and loads Furnarchy 4 into it.
3. To make a normal start of Furcadia (Steam, a shortcut) load Furnarchy 4 as well, run
   `furnarchy4-embed.exe` once. `--install` patches Furcadia.exe, `--restore` puts the original back (run it with no option and it asks). Keep a
   backup of Furcadia.exe first. Set `FURNARCHY4_OFF=1` (or start `furnarchy4.exe --plain`) to run without it.
4. In the game: click the Furnarchy icon for the module tray. Click a module to switch it on or off,
   right-click it for its window or help, drag one onto another slot to move it.

`README-PROXY.html` in the release folder lists every module and command.

## What is in here

| Path | What |
|---|---|
| `core/` | Portable library: pipeline, line framing, protocol codecs, client profiles, PE and signature scanning, module registry, art loaders |
| `platform/win32/` | `furn4.dll`: Winsock hooks, client hooks, runtime, the GameMonkey script engine, player-menu and map-layer hooks |
| `launcher/` | `furnarchy4.exe` (starts and injects) and `furnarchy4-embed.exe` (patches Furcadia.exe to load Furnarchy) |
| `modules/` | The module SDK (`modules/sdk/furn/module.hpp`) and the modules |
| `third_party/` | GameMonkey (scripting) and TinyXML, vendored |
| `data/` | Client profiles (`memlocs`), skins, the shipped scripts, widget graphics and Amp settings, and the run guide |
| `cmake/` | Warning flags and the release-folder script |

## Modules

Amp (now-playing, Discord presence and whispers), Auto-Responder, Chatlog, Chatty (Markdown chat, notifier, player
colours), Dice of Fate, Director (loads, runs and stops scripts), Dream Bot, Dream Locator,
Outfits, Parlor, Quirky (typing quirks), ToasterMadness and Translate.

Each is `modules/<name>/` with its source, `module.ini` and `<name>.thumbnail.tga` icon. To write your own, copy a
small module such as `modules/chatlog`, use `modules/sdk/furn/module.hpp`, and add its name to the list in
`modules/CMakeLists.txt`.

## Scripts

Scripts are GameMonkey (`.gm`) files in `scripts\`; the engine is part of the proxy and Director is its window
(`@director`). Run one with `@script run name` (or `@scrun name`), stop it with `@script kill name` (or `@sckill name`). Quirk files for Quirky live in
`scripts\quirks\`.

## Useful commands

`@furn` status - `@modls`, `@modon <module>`, `@modoff <module>` - `@floors`, `@walls`, `@items`, `@all` `[on|off]` hide
or show the dream's floors, walls and items - `@quirk` - `@ar` - `@toaster` - `@fly`
(Dream Locator).

## Client profiles

`data/memlocs/3x-feb2017.ini` holds the addresses for the supported client (`Furcadia.exe`, CRC32 `23677FF0`).
Other client builds need their own profile; most of the hook points are found by byte signature.

## Third-party code

`third_party/puredoom/PureDOOM.h` is PureDOOM (https://github.com/Daivuk/PureDOOM), a Doom source port licensed under the GPL v2
(`third_party/puredoom/LICENSE`). It is built into `doomcore.dll` (`modules/furetro/doomcore/`), which the Furetro module loads to play
Doom. No game data is included.
