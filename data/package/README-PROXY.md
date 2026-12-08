# Furnarchy 4 - the proxy and its modules

This file explains what the Furnarchy 4 proxy does, how it is installed and run, and what every module does,
with a clean list of every command. (How to build it is in `README-SOURCE.md`.)

> Furnarchy 4 is for the Feb-2017 (3.x) Furcadia client (`Furcadia.exe`, CRC32 `23677FF0`).
> `furnarchy.log` (next to `furn4.dll`) is the first place to look when something goes wrong.

## Contents

1. [The proxy](#1-the-proxy)
2. [Commands that belong to the proxy itself](#2-commands-that-belong-to-the-proxy-itself)
3. [The module system](#3-the-module-system)
4. [Module reference](#4-module-reference)
   Amp, Auto-Responder (with away status), Chat Logger, Chatty, Dice of Fate, Director, Dream Bot, Dream Locator,
   Ferretgatchi, Furetro, Outfits, Parlor, Quirky, ToasterMadness, Translator
5. [Scripting](#5-scripting)
6. [Command index (A-Z)](#6-command-index-a-z)

How commands work: type them in the Furcadia chat box starting with `@`, for example `@song`. A command is
swallowed by the proxy and never sent to the server. A message that really should start with `@` can be typed
as `@@...` (one `@` is kept). Commands only reach the module that owns them, so two modules never answer the
same command. Replies are shown to you privately in the chat box (they are never said in the room, unless a
command is explicitly an announcement).

---

## 1. The proxy

### What it is

Furnarchy 4 sits between `Furcadia.exe` and the Furcadia game server. Everything the client sends and
receives passes through it:

```
 Furcadia.exe --send()/recv()--> hooks --> NetProxy (line framing, connection state)
                                              |
                       Filters -> Scripts -> Modules -> Scripts (late) -> World tracking
```

* **Line pipeline.** The server and client talk in lines. Each line goes through an ordered pipeline:
  filters, then scripts, then every enabled module (a draft pass, a revising pass and a final pass), then late
  scripts and world tracking. At each step a line can be changed, hidden, or have other lines injected.
* **Chat box hook.** What you type is checked first. `@commands` are handled locally; anything else goes on
  to the server (possibly changed by a module such as Quirky, Translator or Dice of Fate).
* **Player menu hook.** Modules can add entries to the right-click menu of a player (ToasterMadness does).
* **World tracking.** The proxy keeps track of the dream, your position, the camera and the avatars in view,
  so modules (Dream Locator, Dream Bot, Chat Logger, Furetro...) can use them.
* **Client internals found by byte signature.** Instead of per-build address tables the proxy scans the client for
  the code it needs and cross-checks against profiles in `memlocs\` (the Feb-2017 client is `3x-feb2017.ini`).
  Every hook site is verified against the expected bytes before anything is patched; an unknown build is
  skipped and logged, never blindly patched.
* **Everything on the client's UI thread.** There is no extra thread for the proxy itself, so there is no
  locking. Lines the proxy sends are queued and written without blocking.

### What is in the folder

| Item | What it is |
|---|---|
| `furnarchy4.exe` | The launcher. Starts Furcadia suspended and injects `furn4.dll`. |
| `furn4.dll` | The proxy itself (hooks, pipeline, module host, scripting engine). |
| `furnarchy4-embed.exe` | Optional: patches `Furcadia.exe` so any way of starting the client loads Furnarchy 4. |
| `curses.exe` | Optional: the character launcher (full build only; see Curses below). |
| `launch.ini` | Where Furcadia is (`client=`) plus a few switches. |
| `memlocs\` | Client profiles. |
| `modules\<name>\` | One folder per module: `<name>.dll`, `module.ini`, its icon (`*.tga`) and its own files. |
| `skin\` | The look of the module tray (`ferret` default, `fat`, `old`; `_template` to make your own). |
| `scripts\` | Scripts for the scripting engine. |
| `data\<name>\` | Each module's settings and saved data. |
| `enabled_modules.txt` | Which modules are switched on (kept between sessions). |
| `furnarchy.log` | Diagnostics. Chat is never written to it. |

### Starting it

1. Keep the folder together (for example `C:\Furnarchy4\`).
2. If Furcadia is not in a default location, put its path in `launch.ini`:
   ```
   client=C:\Program Files (x86)\Furcadia\Furcadia.exe
   ```
3. Run `furnarchy4.exe`. A Furnarchy icon appears on the client window.

`furnarchy4.exe` options:

| Option | What it does |
|---|---|
| `--client "C:\path\Furcadia.exe"` | Which client to start (otherwise `launch.ini`, then the usual folders). |
| `--plain` | Start Furcadia without Furnarchy. |
| `-- <arguments>` | Everything after `--` is passed to Furcadia (this is how a character file is passed). |

Opening Furcadia normally and still getting Furnarchy (optional): run `furnarchy4-embed.exe` once. It patches
`Furcadia.exe` so that starting the client any way you like (Steam, a shortcut, Curses) loads Furnarchy 4.

| Option | What it does |
|---|---|
| *(none)* | Asks whether to install, or remove if already installed. |
| `--install` | Patch `Furcadia.exe` in place (the original is kept as `Furcadia.exe.f4orig`). |
| `--restore` | Put the original `Furcadia.exe` back. |
| `--out FILE` | Write a patched copy to FILE and leave `Furcadia.exe` alone. |
| `--client PATH` | Which `Furcadia.exe` (otherwise `launch.ini`, then the usual folders). |

The path of `furn4.dll` is written into the patched file, so do not move the Furnarchy folder afterwards (run
`--install` again if you do). Make a backup of `Furcadia.exe` first. Set the environment variable
`FURNARCHY4_OFF=1` (or start with `furnarchy4.exe --plain`) to run without Furnarchy.

### The module tray (the icon on the client)

* **Click the Furnarchy icon** to open the module tray (6 modules per row; more rows only when needed).
* **Click a module** to switch it on or off. **Right-click it** for its window or help.
* **Drag a module** onto another slot to reorder. **Shift+drag the Furnarchy icon** to move it.
* If the tray shows in the wrong place, set `anchor=left` in `skin\skin.ini`.
* Skins: `skin\skin.ini` picks one. `ferret` is the default; `fat` and `old` are included. To make your own, copy
  `skin\_template` and follow `docs\SKINS.md`.

### `launch.ini`

| Key | Meaning |
|---|---|
| `client=PATH` | Full path to `Furcadia.exe`. |
| `minimize_to_tray=1` | The minimize button sends the Furcadia window to the system tray (set by `@tray on`; **on by default** in the shipped file, set it to 0 or use `@tray off` to turn it off). |
| `strict_modules=1` | Only load modules whose files match the checksums shipped with the release (`module.sha256` in each module folder) or that you approved with `@modtrust`. Off by default: without it a changed or self-built module still loads, with a warning in chat. |
| `allow_pipes=1` | Patches the client so a pipe character in chat text is not drawn as a line break (off by default; when off, names with spaces display normally). |

### Logging

`furnarchy.log` records start-up, hook results, module messages and, for diagnosis, where the client downloads
from (`[http]` lines: server, address with secret-looking values hidden, status, size), which dream/map files it
opens and the server's dream-related lines. **Chat is never logged there**, and headers, cookies, request
bodies and secret-looking values are not written unless you ask for them with `@httplog` (below) or the
environment variables `FURNARCHY4_LOG_SECRETS`, `FURNARCHY4_LOG_HEADERS`, `FURNARCHY4_LOG_BODIES` (set to `1`).
With those on, the log can contain credentials: do not share it.

<!-- CURSES -->
### Curses (character launcher)

`curses.exe` lists the character INI files in your Furcadia `Characters` folder, edits name, password, colours,
descriptions and AFK settings, and starts Furcadia with the chosen INI as its argument.

* "Without Furnarchy" (or Play > V > "Play without Furnarchy") starts plain Furcadia.
* Options > Create a character starts the client with `-create`.
* "Furnarchy Configuration": the path to `Furcadia.exe`, the skin, and which modules load.
* Species, colour pickers and previews are read from your own Furcadia folder (found through `launch.ini`
  `client=` or the usual places). The Digo button shows each digo (wing sets and whole avatars) in the
  character's colours.
* Inside Furcadia, `@curses` opens the same window; Play! then swaps in the character's name, password,
  colours and description when you press Connect.
<!-- /CURSES -->

---

## 2. Commands that belong to the proxy itself

These are always available; they are not part of any module.

| Command | What it does |
|---|---|
| `@all [on\|off]` | Floors, walls and items together (no argument flips them). |
| `@curses` | Opens the Curses character launcher (when the Curses build is installed). |
| `@floors [on\|off]` | Shows or hides the dream's floors (no argument flips it). |
| `@furn` | Shows the Furnarchy version, the client CRC, which profile was used and whether the chat hook is on. |
| `@httplog` | Shows what the web log may contain. |
| `@httplog secrets\|headers\|bodies on\|off` | Lets the web log include secret-looking values / request headers and cookies / request bodies. All off by default. |
| `@items [on\|off]` | Shows or hides the dream's items (no argument flips it). |
| `@modtrust FOLDER` | Approves the current file of a module you built or installed yourself, so it counts as trusted (stored in `trusted_modules.txt`; approve again after changing it). |
| `@modls` | Lists every module: `[on]` / `[off]`, its name and folder, and a note if its file does not match the release checksums. |
| `@secure-data on\|off` | Optional. `on` limits the `data` folder (module settings, saved tokens) to your Windows account and the system; `off` gives it normal permissions again. Use `off` before running Furnarchy from a different Windows account. |
| `@modoff FOLDER` | Switches a module off. |
| `@modon FOLDER` | Switches a module on (use the folder name or its uuid, e.g. `@modon amp`). |
| `@render floors\|walls\|items\|all on\|off` | Same as the four commands above. `@render` alone prints the help and what is hidden. Avatars cannot be switched in this client build yet. |
| `@script ...` | Controls the scripting engine (see [Scripting](#5-scripting)). |
| `@tray [on\|off\|now\|help]` | `on`/`off`: the minimize button sends Furcadia to the system tray (kept in `launch.ini`); `now`: hide it to the tray immediately. Click the tray icon to restore; right-click it for Restore / Close Furcadia. |
| `@walls [on\|off]` | Shows or hides the dream's walls (no argument flips it). |

`@floors`, `@walls` and `@items` blank the client's tile data and put every tile back on `on`, then ask the
client to redraw. If floors misbehave, `@render floors on` restores them.

---

## 3. The module system

* A module is a DLL in `modules\<folder>\<folder>.dll` with a `module.ini` beside it (`name=`, `uuid=`,
  `adapter=native`, `thumb=` for its icon).
* Modules talk to the proxy through a plain C interface, so a module built with any compiler works and survives
  proxy updates. The C++ SDK is in `modules\sdk\furn\module.hpp`; `docs\MODULES.md` has a short "write your own"
  guide.
* A module can: read, rewrite, hide or inject chat and protocol lines, answer its own `@commands`, add player
  menu entries, show windows, read the world (camera, avatars), play sounds, grab keys and use timers.
* Switch modules on and off by clicking them in the tray or with `@modon` / `@modoff`. The set is kept in
  `enabled_modules.txt`. Modules that were renamed or merged keep their on/off state and settings
  (Winampeeny -> Amp, Roll Troll -> Dice of Fate, Markdown Chat and Notifier -> Chatty, Map View -> Furetro, Idle Hands -> Auto-Responder).
* A module that is switched off ignores its commands (most tell you to switch it on first).

---

## 4. Module reference

Right-click a module's icon for its window or help. `@NAME help` prints the module's own command summary in
chat for most modules.

### Amp

**Commands:** `@song`, `@game`, `@rpc`
**Window:** right-click the icon.

Puts the song you are playing in your description, and shows it in a now-playing widget window.

* **Sources:** Winamp, Spotify and any Windows media player. Spotify is read through the Spicetify "Connect
  API" extension, falling back to the Windows media controls.
* **Now-playing widget:** a separate window you can drag and pin on top, with album art, fonts, colours and text
  position. Its pictures live in `skin\widget\` and its settings in `data\amp\`.
* **Game detection:** shows the game you are playing as a second description tag, independent of the song tag.
  Two ways: *programs running on this PC* (default, no setup, `%game` only; works with Discord closed or set to
  Invisible), or *a Discord bot of your own* (your real status, with `%details` and `%state` too). Wording
  defaults to `[Playing %game]`. A wrongly named game can be renamed, reset or ignored.
* **Discord Rich Presence:** shows "Playing Furcadia" with your dream and character on your Discord profile.
* **Two-way whispers:** whispers to you are posted by your bot to a Discord channel (or by direct message);
  you can answer from Discord.
* Setup for the Discord bot, step by step: `modules\amp\DISCORD-BOT-SETUP.txt`. The bot token is saved
  encrypted for your Windows account (DPAPI) and is never written to the log.

| Command | What it does |
|---|---|
| `@song` | Announces the song you are playing in chat (the wording is set in the window). Tells you privately if nothing is playing. |
| `@song widget` | Shows or hides the now-playing widget. |
| `@song help` | Prints the module's help. |
| `@game` | Announces the game you are playing in chat. Tells you privately (nothing is sent to the room) if no game is running or detection is off. |
| `@game help` | Prints help for `@game`. |
| `@rpc` | Reports the Discord Rich Presence status (on/off, application ID, worker, game state) - for troubleshooting. |

### Auto-Responder

**Commands:** `@ar` (also `@autorespond`), `@afk`, `@aff`, `@afflock`, `@affunlock`, `@idle`
**Window:** right-click the icon, or `@ar window` (the rules are at the top, the away settings at the bottom).

Two things in one module: rule-based replies (the old Auto-Responder) and away status (the old Idle Hands).

**Rule-based replies** to whispers, speech and emotes. It is **off until you turn it on**. Each rule has a scope
(whisper, say, emote, or any), a pattern and a reply. A plain pattern means "contains"; `*` and `?` are
wildcards. A reply may use `%name`, `%short`, `%message` and `%player`. A per-person cooldown and a global cap
stop it from flooding.

| Command | What it does |
|---|---|
| `@ar` or `@ar status` | Shows whether it is on and how many rules there are. |
| `@ar window` | Opens the settings window with the rule list. |
| `@ar on` / `@ar off` | Turns automatic replies on or off. |
| `@ar list` | Lists the rules (numbered). |
| `@ar add SCOPE PATTERN REPLY...` | Adds a rule. SCOPE is `whisper`, `say`, `emote` or `any`; add `!` (e.g. `whisper!`) to answer in the room instead of by whisper. Quote the pattern if it contains spaces. |
| `@ar del N` | Removes rule N. |
| `@ar toggle N` | Switches rule N on or off. |
| `@ar clear` | Removes every rule. |
| `@ar cooldown SECONDS` | Each person gets at most one reply per this many seconds. |
| `@ar reset` | Forgets who has already been answered. |
| `@ar log` | Shows where the log file is. |

**Away status** (the old Idle Hands) marks you away, answers whispers for you while you are away, and puts an away
tag in your description. It is active whenever the module is switched on (click its icon); it does not depend on the
`@ar on` switch for rules. Settings are saved per character; settings from the old Idle Hands module are carried
over the first time the module starts. If a rule answers a whisper, the away reply is not sent as well.

* **Coming back:** only a message you really send (speech, emote, shout or whisper) ends away mode. Key presses, the
  mouse and walking around do not. While `@afflock` is in effect even a message does not (use `@afk` to come
  back).
* **Going away by itself:** after the auto-idle time without any activity (keys, mouse, movement or chat).
* The description tag and reply can use `%d` days, `%h` hours (0-23), `%H` total hours, `%m` minutes (0-59), `%M` total
  minutes, `%s` seconds (0-59), `%S` total seconds, `%player` (who whispered) and `%idlemsg` (your reason).

| Command | What it does |
|---|---|
| `@afk [reason]` | Goes away (with an optional reason) or, if already away without a reason, comes back. With a reason while away, changes the reason. Works even when locked. |
| `@aff [time]` | Goes away as if you had already been idle for that long (or comes back). |
| `@afflock` | Locks you away: the lock counts up with every use, and sending a message does not bring you back. |
| `@affunlock` | Lowers the lock by one; unlocked at zero. |
| `@idle` | Shows the away status: away or present, auto-idle time, tag and reply. |
| `@idle auto TIME` | Goes away automatically after this much inactivity (0 turns it off). |
| `@idle tag TEXT` | The tag added to your description while away. |
| `@idle msg TEXT` | The whisper auto-reply while away (empty turns it off). |
| `@idle report on\|off` | Report the time you were away when you return. |
| `@idle black add NAME` / `@idle black del NAME` | Names that are never auto-replied to. |
| `@idle black invert` | Switches to replying *only* to the listed names. |

### Chat Logger

**Commands:** `@chatlog`, `@scene`
**Right-click the icon** to open the log folder.

Saves chat to plain text files in `data\chatlog\logs`: one file per day, one per dream, or a folder per dream
with a file per day inside it. Scenes record everything into `logs\Scenes\` in addition to the normal logs.

| Command | What it does |
|---|---|
| `@chatlog` or `@chatlog status` | Shows the settings and the current dream. |
| `@chatlog help` | Prints the module's help. |
| `@chatlog on` / `@chatlog off` | Starts or pauses logging. |
| `@chatlog mode day\|dream\|both` | One file per day, one per dream, or a folder per dream with a file per day. |
| `@chatlog whispers on\|off` | Include whispers (off by default for new installs, since they are private). |
| `@chatlog emotes on\|off` | Include emotes. |
| `@chatlog system on\|off` | Include system lines. |
| `@chatlog time on\|off` | Add time stamps. |
| `@chatlog open` | Opens the log folder. |
| `@scene start [TITLE]` | Starts recording a scene (the normal logs keep going). |
| `@scene stop` (or `end`) | Finishes the scene. |
| `@scene` | Shows scene status. |

### Chatty

**Commands:** `@chatty`, `@notify`, `@markdown`, `@mdtest`
**Window:** `@chatty` or right-click the icon. Tabs: *Format text*, *Triggers*, *Player colours*.

Three things in one module (Markdown Chat + Notifier + player colours):

* **Markdown formatting** of what you say: `**bold**`, `*italic*`, `_underline_`, `[text](link)`.
  The *Format text* boxes insert the markup for you.
* **Notifier:** trigger words that colour a line, play a sound and/or flash the taskbar. Triggers are silent
  unless you give them a sound or flash.
* **Player colours:** colour the names of chosen players.

| Command | What it does |
|---|---|
| `@chatty` | Opens the window. |
| `@chatty help` | Prints the module's help. |
| `@notify add WORD [color=NAME] [sound=NAME] [flash=on\|off]` | Adds a trigger (or updates it). Colour: a name from the window or `#rrggbb` (`none` clears it). Sounds: Asterisk, Beep, Exclamation, Hand, Question, `none`, or a `.wav` in the sounds folder. `[color=red]` bracket style also works. |
| `@notify set WORD ...` | Changes an existing trigger with the same options (`flash=on\|off\|default`). |
| `@notify remove WORD` | Removes a trigger. |
| `@notify list` | Lists the triggers. |
| `@notify test [WORD]` | Shows how a trigger would look and sound. |
| `@notify sound NAME` | Sets the default sound. |
| `@notify flash on\|off` | Taskbar flashing for triggers (blinks the Furcadia taskbar button until you click it). |
| `@notify flash whisper on\|off` | Taskbar flashing for whispers. |
| `@markdown` | Tells you whether Markdown formatting is on (change it in the window). |
| `@mdtest` | Shows what bold, italic and underline look like. |

### Dice of Fate

**Commands:** none - it works on what you say.

Lets you pick the outcome shown for a roll. Say:

```
roll 1d20=15 optional message
```

and the line the room sees shows a roll of 1d20 with the outcome you chose. The text after the `=` is the
outcome (any text without spaces). The dice part is shown as typed. **Every roll made this way ends with
`[DoF]`**, so other players can tell the result was chosen rather than rolled. Right-click the icon for help.

### Director

**Commands:** `@director`
**Window:** `@director` or right-click the icon.

The window for the scripting engine (see [Scripting](#5-scripting)): lists *Available* and *Running* scripts, runs
and kills them, sets autorun, opens a script in Notepad, and opens a script's form (a `.dfrm` file with the same
name as the script).

| Command | What it does |
|---|---|
| `@director` | Opens the window. |
| `@director form NAME` | Opens the form of the script NAME. |

### Dream Bot

**Commands:** `@dbot`
**Window:** `@dbot settings`, `@dbot window` or right-click the icon (tabs: Staff and bans, Greeter, Summoning, Log).

For dream owners. Keeps people out of your dream, greets arrivals and summons names. Everything can be set in the
window; the settings are also plain files in `data\dreambot\` (`staff.txt`, `greetings.txt`, `greetlist.txt` ...;
type `@dbot reload` after editing them).

* **Staff** you authorize can whisper the bot: `Ban NAME reason`, `Unban NAME` and `Banlist` (the bot whispers
  back the banned names).
* Banned names are ejected when they arrive; after N attempts to come back the bot can banish them.
* The greeter greets arrivals (everyone, newcomers, or names on a list), with delay, cooldown and cap.
* Summoning stores who is in the dream (`roster`) and summons names two seconds apart; it can also answer
  join requests automatically.

| Command | What it does |
|---|---|
| `@dbot` or `@dbot status` | Shows staff, bans, greeter state and who is in view. |
| `@dbot help` | Prints the module's help. |
| `@dbot settings` / `@dbot window` | Opens the settings window. |
| `@dbot ban NAME reason` | Adds to the ban list (use `NAME: reason` for names with spaces). |
| `@dbot unban NAME` | Removes from the ban list. |
| `@dbot list` | Lists staff and banned names with reasons and re-entry attempts. |
| `@dbot staff add NAME` / `@dbot staff del NAME` | Authorizes or removes staff. |
| `@dbot greeter on\|off` | Turns the greeter on or off. |
| `@dbot greeter for all\|newcomers\|listed` | Who is greeted. |
| `@dbot greeter delay N` | Seconds to wait before greeting (0-60). |
| `@dbot greeter cooldown MIN` | The same person is greeted again after this many minutes (0-1440). |
| `@dbot greeter max N` | At most N greetings a minute (1-30). |
| `@dbot greeter emote on\|off` | Greet with an emote. |
| `@dbot greeter staff on\|off` | Skip staff when greeting. |
| `@dbot banish N` | Banish after N attempts to come back (0 = never, only eject). |
| `@dbot reply on\|off` | Whisper answers to staff. |
| `@dbot roster` | Stores everyone here (asks the game for the full list). |
| `@dbot summon all` | Summons everyone on the stored roster, 2 seconds apart. |
| `@dbot summon NAME` | Summons one name. |
| `@dbot summon stop` | Cancels pending summons. |
| `@dbot autosummon on\|staff\|off` | Answers join requests automatically (for everyone, for staff only, or not at all). |
| `@dbot log` | Shows the last log lines. |
| `@dbot open` | Opens the data folder. |
| `@dbot reload` | Re-reads the settings files. |

Whispers staff can send to the bot: `Ban NAME reason`, `Unban NAME`, `Banlist`.

### Dream Locator

**Commands:** `@dreamloc`, `@seek`, `@fly` (also `@flight`)
**Window:** `@dreamloc` or right-click the icon.

Lists dreams and players, points a **compass** drawn on the game screen around your avatar at your pick, and
flies the **camera** to it. It includes the old Seek and Fly modules.

* *Dreams* and *Players* tabs, each with a **Fly** button per row; the lists follow the map you are on.
* Pick a row to aim the compass at it; double-click a dream to enter it.
* Favorites, and compass colours and position (the default compass offset is 88,-72).
* **Free flight moves the camera only** - it never moves your avatar.

| Command | What it does |
|---|---|
| `@dreamloc` | Opens the window. |
| `@dreamloc help` | Prints the module's help. |
| `@seek NAME` | Flies the camera to the first player whose name starts with NAME. |
| `@seek %NAME` | Same, but the name must match exactly. |
| `@fly [on\|off]` (or `@flight`) | Free camera: WASD or the arrow keys pan, Shift goes faster, Esc (or `@fly` again) returns the camera. With no argument it switches. |


### Themes (all module windows)

Every module's settings window uses one shared colour theme (default **Crimson**; also Console Blue, Pearl, Gold and
Custom). Open the window's title-bar menu (click the small icon at the left of the title bar, or right-click the title
bar) and choose **Appearance...**; Furetro's window also has a gear next to its title. Choose a preset or click any of the
six colour swatches (background, panels, borders, accent, highlight, text) to build a Custom theme. The change applies to
all open module windows at once and is stored in `data\furnarchy-theme.ini`. (Tab strips and some list headers keep the
system look.)

### Ferretgatchi

**Commands:** `@ferret`, `@bunny`, `@feed`, `@play`, `@pet`, `@clean`, `@bath`, `@heal`, `@sleep`, `@gatchi`
**Window:** the pocket-pet case itself (right-click it for a menu).

A Tamagotchi-style pocket pet. The case is drawn straight on your desktop with no window frame; its screen has a pale LCD-green background and the
animals live in it. It sits on top of the game window, hides when the game is minimized, and can be dragged anywhere by the case.
Resize it with the mouse wheel, `@gatchi size 400` or the right-click menu (the artwork is SVG, so it scales smoothly).

You start with nothing. Type `@ferret` or `@bunny` to find an egg (only one of each at a time, and you can have both together). The egg
hatches after a random 2 to 10 minutes of play time. The ferret and the bunny live in the same screen, wander about, and now and then
meet up to chase each other, wrestle, share a snack, dance, play with a ball or curl up asleep together.

| Command | What it does |
| `@feed` | Feed them. They refuse when full. |
| `@play` | Play. Too hungry, too tired or unwell and they refuse. With both pets it starts a game between them. |
| `@pet` | Pet them (you can also click an animal). |
| `@clean` | Clean up the droppings they left on the floor. |
| `@bath` | Give them a bath. |
| `@heal` | Medicine, when one is unwell. |
| `@sleep` | Put them to bed. `@sleep off` wakes them. They also nod off by themselves when tired. |
| `@ferret` / `@bunny` | Find an egg. `@ferret status`, `@ferret name Pip`, `@ferret release confirm`. |
| `@gatchi` | `@gatchi status`, `@gatchi size 160-1200`, `@gatchi screen on|off` (green backdrop or see-through), `@gatchi pos reset`. |

Add `ferret` or `bunny` to any care command to choose one (`@feed bunny`); with nothing added it applies to both.
The case's three buttons: left shows the status page (Happiness, Hunger, Cleanliness, Tiredness, Age and health, click the screen to go back),
middle feeds, right plays. The bunny is hungrier and poops every 6 to 18 minutes whether it has eaten or not, and more often than the ferret. Neglect only ever makes them sad, grubby
or unwell; they never die.

The pets' state is always saved (in the module's data folder), but their clock only runs while the module is on and the game is open:
switch the module off or close Furcadia and everything pauses, with no catching up when you return.

---

### Furetro

**Commands:** `@furetro` (`@map` still works)
**Window:** right-click the overlay, `@furetro settings`, or the module's settings.

A **games-only** overlay: a small window over Furcadia that plays games. (The old minimap is gone.) Drag the
overlay by its top strip, resize it by its lower-right corner. Click the overlay to play or pause. While a game
runs, avatar movement is locked for the built-in games. A small frame counter sits in the top-right corner of the
game window (a `>>` shows while Turbo is held).

The game window is not always on top: Furcadia can be raised over it, and clicking the game brings it back.
While Furcadia has focus the game window sits just under it, above every other window. Press **Scroll Lock** to
pause (and, for the games that capture mouse and keyboard, hand them back to Furcadia).

**Look:** Furetro's settings window has a gear next to its title that opens the shared **Appearance** window (see
"Themes" below). Its Info box grows to fit its text.

Games:

| # | Game | Notes |
|---|---|---|
| 1 | Snake | Num 4/6/8/5 steer. |
| 2 | Tetris | Num 4/6 move, 5 soft drop, 8 hard drop, 0 rotate. |
| 3 | Galaga | Num 4/6 steer (5 stops), Num 0 or 8 fires. |
| 4 | Missile Command | Num 4/6/8/5 move the cursor, Num 0 fires from the nearest battery. |
| 5 | Doom | Runs inside the module (PureDOOM): Doom (shareware, registered, The Ultimate Doom), Doom II, Final Doom (TNT, Plutonia) and Freedoom. You supply the game files; put them in `modules\furetro\doom` and the best one is used, or choose one by name. Map packs (PWADs) load on top. Not Heretic, Hexen or Strife. |
| 6 | Wolfenstein 3D | The Wolf4SDL engine runs inside the module (its own thread, no window). Wolfenstein 3D (`.WL6`, `.WL3`, shareware `.WL1`) and Spear of Destiny (`.SOD`, demo `.SDM`, mission packs `.SD2` and `.SD3`). You supply the game files (the shareware ones are free) in `modules\furetro\wolf`. |
| 7 | Libretro (consoles) | Plays console and arcade games with libretro cores (`*_libretro.dll`). 32-bit cores run in the module; **64-bit cores run in a hidden helper process** (`furetro-helper64.exe`), including OpenGL, Direct3D 11, Direct3D 12 and Vulkan hardware rendering (the picture is copied back from the GPU; if a renderer cannot start, the core is moved to its OpenGL or Software option; details in retro.log). The Cheats window has an "Edit cheat file..." button: edit any .cht or .pnach file or create a new one (for PlayStation 2 it works out the game's CRC from the disc and writes the required `gametitle=Title [SERIAL] [CRC]` line). You supply the cores (select your RetroArch cores folder) and your own games. |

Game skins (games 1-4): every sprite can be replaced. `@furetro skin export` writes the built-in sprites as
editable `.tga` templates to `modules\furetro\skins\<game>\`.

Libretro: a game picker (with console sections, box art and a database), core options, remappable controls
(keyboard and gamepad), save states (**F5** save, **F8** load), turbo (hold the Turbo key, Space by default, runs 4x
faster and mutes audio), cheats (libretro `.cht` files from a folder you choose or downloaded online; PlayStation 2
`.pnach` files with each cheat in a file ticked separately, all starting unticked) and BIOS/firmware handling
(files found in the cores or games folders are copied to the BIOS folder when a game starts).

| Command | What it does |
|---|---|
| `@furetro` | Shows or hides the overlay. |
| `@furetro on` / `@furetro off` | Shows / hides the overlay. |
| `@furetro settings` (or `window`, `config`) | Opens the settings window. |
| `@furetro size W H` | Overlay size (W 120-1200, H 90-900). |
| `@furetro opacity 30-100` | Opacity (used only when no game is selected; games are always solid). |
| `@furetro fps [on\|off]` | The frame counter (no argument flips it). |
| `@furetro game snake\|tetris\|galaga\|missile\|doom\|wolf\|retro` | Selects a game (it starts paused). |
| `@furetro game off` | Closes the game. |
| `@furetro game play` (or `resume`) | Starts or resumes. |
| `@furetro game pause` | Pauses. |
| `@furetro game new` (or `restart`) | New game, paused. |
| `@furetro game scores` | Shows the high scores. |
| `@furetro snake` / `tetris` / `galaga` / `missile` / `doom` / `wolf` / `retro` | Shortcuts for `game ...`. |
| `@furetro skin export [1-16] [overwrite]` | Writes the built-in sprites as templates (size 1-16x, default 8; existing files are kept unless `overwrite`). |
| `@furetro skin reload` | Reloads the sprites. |
| `@furetro doom list` | Lists the Doom games found in the `doom` folder. |
| `@furetro doom iwad NAME-or-PATH` | Chooses the game: `doom2`, `tnt`, `plutonia`, `freedoom1`... or a full path (blank = automatic). |
| `@furetro doom wad PATH[;PATH...]` | Extra map-pack WADs, loaded in order (blank clears them). |
| `@furetro doom mouse 1-100` | Mouse speed. |
| `@furetro doom fps 5-120` | Frame rate. |
| `@furetro doom wasd on\|off` | WASD controls. |
| `@furetro wolf list` | Lists the Wolfenstein 3D / Spear of Destiny games found in the folder. |
| `@furetro wolf game NAME` | Chooses the game: `wl6`, `sod`, `sd2`, `sd3`, `sd1`, `wl3`, `wl1`, `sdm` or `auto`. |
| `@furetro wolf dir PATH` | Folder with the game files (default `modules\furetro\wolf`). |
| `@furetro wolf mouse N` | Mouse speed (1-100). |
| `@furetro wolf wasd on\|off` | WASD controls. |
| `@furetro wolf stop` | Stops the game. |
| `@furetro retro` | Selects Libretro and shows the folders and current game. |
| `@furetro retro pick` | Opens the game picker. |
| `@furetro retro rom PATH` | Starts a game file. |
| `@furetro retro roms PATH` | Games folder. |
| `@furetro retro cores PATH` | Cores folder (select your RetroArch cores folder). |
| `@furetro retro system PATH` | BIOS/firmware folder. |
| `@furetro retro options` | Core options window. |
| `@furetro retro controls` | Controls window. |
| `@furetro retro cheats` | Cheats window. |
| `@furetro retro saves` | Writes the saves now and lists the save files for the game. |
| `@furetro retro mute on\|off` | Mutes the sound. |
| `@furetro retro reset` | Resets the game. |
| `@furetro retro stop` | Stops the game. |

### Outfits

**Commands:** `@outfit`, `@desc-auto`, `@desc-reload`, `@desc-edit`, `@desc-delete`
**Window:** `@outfit` or right-click the icon.

Saves your description and colours under a trigger word and puts them back later. It also keeps a **long description** for each character: Furcadia's own box and login only send a short one, but the server keeps about three times as much (up to 300 words / 2000 characters, close to the server's own ceiling), so Furnarchy swaps your long text in. Description tags from other modules (Amp's now-playing, away notices, scripts) stay appended to it, though a description that fills the limit leaves little room before the server itself cuts a tag off.

| Command | What it does |
|---|---|
| `@outfit` | Opens the window. |
| `@outfit NAME` | Wears the saved outfit NAME. |
| `@outfit save NAME` | Saves your current colours and description as NAME. |
| `@outfit desc NAME TEXT` | Sets (or creates) NAME's description text. |
| `@outfit del NAME` (or `delete`) | Deletes an outfit. |
| `@outfit list` | Lists the saved outfits. |
| `@desc-edit` | Opens this character's long description in your default text editor (the first time it starts with what you wear now). Lines are joined into one description, the end is cut after 300 words (or 2000 characters, whichever comes first), and long dashes and curly quotes become plain ones (the game would show them as `@`). |
| `@desc-reload` | Uses the saved file as your description now. |
| `@desc-auto` | Switches using the long description at every login on or off (on by default). |
| `@desc-delete` | Deletes the file and puts your normal description back. |

An outfit's description is not limited by the client's box either, so a saved outfit can hold a long one.

### Parlor

**Commands:** `@parlor`, `@8ball`, `@flip`, `@draw`, `@shuffle`, `@deck`, `@tarot`, `@trivia`, `@hangman`
**Window:** `@parlor` or right-click the icon (it also holds the full command list and the trivia file format).

Chat games. Answers come to you privately unless you add the word `public` to `8ball`, `flip`, `draw`,
`shuffle`, `deck` or `tarot`, which makes the answer an emote everyone sees.

| Command | What it does |
|---|---|
| `@parlor` | Opens the window. `@parlor help` prints the summary. |
| `@8ball [public] QUESTION` | Shakes the magic 8-ball. |
| `@flip [N] [public]` | Flips N coins (1-20, default 1). |
| `@draw [N] [public]` | Draws N playing cards (1-10) from the deck (reshuffled when empty). |
| `@shuffle [public]` | Shuffles a fresh deck. |
| `@deck [public]` | Shows how many cards are left. |
| `@tarot [1\|3\|5] [public]` | One card, or a 3 / 5 card spread (just for fun). |
| `@trivia start [N]` | Asks N questions (default 10) from the chosen file; the first right answer scores. |
| `@trivia stop` | Ends the game. |
| `@trivia skip` | Reveals the answer and moves on. |
| `@trivia scores [all]` | This game's scores, or all-time scores (shown to you). |
| `@trivia file PATH` | Uses a question file. |
| `@trivia reset` | Clears the all-time scores. |
| `@hangman start [CATEGORY]` | Opens a 2 minute join window with a random word (categories: animals, food, places, things). |
| `@hangman word WORD` | Same, with a word you choose (3-20 letters). |
| `@hangman go` | Starts before the 2 minutes are up. |
| `@hangman stop` | Cancels the game. |
| `@hangman scores` | Shows the wins. |

Trivia files are plain text: a `Q:` line followed by one or more `A:` lines (use `/` between alternatives), an
optional `H:` hint (shown halfway through the time limit), `#` for comments. An example file is included.
Hangman: players type `*join` during the window; a random player goes first; guess by saying a letter or the
whole word (use `guess WORD` to risk a wrong word); a wrong guess passes the turn on.
In trivia and hangman the module talks in normal chat as you, one line every 1.6 seconds.

### Quirky

**Commands:** `@quirk` (also `@quirky`)
**Window:** `@quirk window` or right-click the icon (pick, edit, make your own and preview live).

Gives what you type a quirk. Quirks are text files in `scripts\quirks`; see `example.txt` there. Included:
pirate, reverse (whole message backwards), mirror-words, uwu, cat, drawl, leet, lisp, mock, quiet, robot, shout,
stutter and more. Wrap part of a message in `{ }` to quirk only that part (`I {really mean it} ok`); tick
"Only text in { } braces" to leave unmarked messages alone.

| Command | What it does |
|---|---|
| `@quirk` | Shows which quirk is active. |
| `@quirk NAME` | Switches to that quirk. |
| `@quirk list` | Lists the quirks. |
| `@quirk off` | Back to talking normally. |
| `@quirk window` | Opens the window. |

### ToasterMadness

**Commands:** `@toaster`

Right-click a player and choose **Toaster!** to toaster-fy or untoaster-fy them. It changes the colour code to
species 118 (frames untouched) and only changes what **you** see. The module must be enabled to see the toasters.
If the client's right-click menu cannot be extended in your build, use `@toaster toggle NAME`.

| Command | What it does |
|---|---|
| `@toaster` | Prints the help. |
| `@toaster toggle NAME` | Toaster-fies or reverts a player. |
| `@toaster add NAME` / `@toaster remove NAME` | Adds or removes a player explicitly. |
| `@toaster list` | Lists the toasters. |
| `@toaster clear` | Reverts everyone. |

### Translator

**Commands:** `@tr` (also `@translate`)
**Window:** `@tr` or right-click the icon.

Translates chat from other players under their line (only when it is in another language), and translates
what you type before you say or whisper it. Uses **DeepL** (free or pro) or **Google Cloud Translation** with
**your own API key**. Languages: en, de, fr, es, it, pt, nl, pl, ru, ja, zh, ko, sv, da, fi, nb, tr, uk, cs, el,
hu, id.

**Privacy:** the text that is translated is sent to the service you chose (DeepL or Google), which may keep it. That is
the chat lines of other players, and whatever you translate with `@tr say`, `@tr wh` or `@tr show`. **Whispers are not
translated unless you tick "Include whispers"** in the window (it asks you to confirm), because they are private
messages. Your API key is stored encrypted for your Windows account, is never shown again and is never written to a log.

| Command | What it does |
|---|---|
| `@tr` | Opens the window (add your API key there first). |
| `@tr help` | Prints the module's help. |
| `@tr on` / `@tr off` | Translates incoming chat into your language. |
| `@tr to LANG` | The language to translate into. |
| `@tr status` | Shows the settings (service, language, whether a key is saved). |
| `@tr show LANG TEXT` | Shows a translation of TEXT to you only. |
| `@tr say LANG TEXT` | Translates TEXT and says it out loud (characters Furcadia cannot show become `?`). |
| `@tr wh LANG NAME TEXT` | Translates and whispers it (use `|` for spaces in NAME). |

---

## 5. Scripting

The Furnarchy 2 **GameMonkey scripting engine** is built into the proxy. It is part of the core: it is not a
module and has no icon. **Director** is its window.

* Scripts are `.gm` files in `scripts\` (imports in `scripts\imports`). `docs\SCRIPT-PRIMER.txt` and
  `docs\script-api.html` describe the language and the functions (the terminal, regular expression, database,
  netScan, parseChat and world functions are included; `ignore`/`unignore` and `modFind`/`modMsg` are accepted
  but do nothing).
* Scripts that define `onCommand` answer your own `@commands`; `onInbound` / `onOutbound` can change or hide
  lines (return a string to replace, `""` to hide); `onChar` needs key capture, which the engine turns on by
  itself.
* A script can have a form: a `.dfrm` file with the same name beside it (see `scripts\bloom.dfrm`).
* Included scripts include Bloom, Selective Hearing, Acrophobia, AoC, ATAT, BrowserBack, FixURL, Fly, Kiwi,
  Keepalive, ListPlayers, PRTSShow, RawChat, RawTerm, SquareDance, and Uptime.

| Command | What it does |
|---|---|
| `@script list` | Lists the available and running scripts. |
| `@script run NAME [args]` | Runs a script. |
| `@script kill NAME\|ID` | Stops a running script. |
| `@script killall` | Stops every script. |
| `@script restart NAME` | Stops and starts it again with the same arguments. |
| `@script autorun NAME on\|off` | Whether it runs when Furnarchy starts. |

(`@scripts` works the same way.) Commands a script adds, such as `@kiwi NAME`, `@unkiwi` and `@kiwi list` for
the included Kiwi script, are only available while that script is running.

---

## 6. Command index (A-Z)

| Command | Belongs to | Summary |
|---|---|---|
| `@8ball` | Parlor | Magic 8-ball. |
| `@aff` | Auto-Responder | Go away as if idle for a given time. |
| `@afflock` / `@affunlock` | Auto-Responder | Lock / unlock the away state. |
| `@afk` | Auto-Responder | Go away / come back. |
| `@all` | Proxy | Show or hide floors, walls and items together. |
| `@ar` / `@autorespond` | Auto-Responder | Automatic replies. |
| `@bath` | Ferretgatchi | Bath your pets. |
| `@bunny` | Ferretgatchi | Get a bunny egg. |
| `@chatlog` | Chat Logger | Chat logging settings. |
| `@chatty` | Chatty | Opens the window. |
| `@clean` | Ferretgatchi | Clean up droppings. |
| `@curses` | Proxy (Curses) | Opens the character launcher. |
| `@dbot` | Dream Bot | Dream owner tools. |
| `@deck` | Parlor | Cards left in the deck. |
| `@director` | Director | Script window. |
| `@draw` | Parlor | Draw playing cards. |
| `@dreamloc` | Dream Locator | Opens the window. |
| `@feed` | Ferretgatchi | Feed your pets. |
| `@ferret` | Ferretgatchi | Get a ferret egg. |
| `@flip` | Parlor | Flip coins. |
| `@floors` | Proxy | Show or hide floors. |
| `@fly` / `@flight` | Dream Locator | Free camera. |
| `@furetro` / `@map` | Furetro | Game overlay. |
| `@furn` | Proxy | Version and status. |
| `@game` | Amp | Announce the game you are playing. |
| `@gatchi` | Ferretgatchi | Pocket-pet settings. |
| `@hangman` | Parlor | Hangman. |
| `@heal` | Ferretgatchi | Heal an unwell pet. |
| `@httplog` | Proxy | What the web log may contain. |
| `@idle` | Auto-Responder | Away status settings. |
| `@desc-auto` / `@desc-reload` / `@desc-edit` / `@desc-delete` | Outfits | Long description. |
| `@items` | Proxy | Show or hide items. |
| `@markdown` | Chatty | Markdown status. |
| `@mdtest` | Chatty | Show text styles. |
| `@modls` / `@modon` / `@modoff` | Proxy | List / switch on / switch off modules. |
| `@notify` | Chatty | Trigger words. |
| `@outfit` | Outfits | Outfits. |
| `@parlor` | Parlor | Opens the window. |
| `@pet` | Ferretgatchi | Pet your pets. |
| `@play` | Ferretgatchi | Play with your pets. |
| `@quirk` / `@quirky` | Quirky | Typing quirks. |
| `@render` | Proxy | Show or hide dream layers. |
| `@rpc` | Amp | Discord Rich Presence status. |
| `@scene` | Chat Logger | Record a scene. |
| `@script` / `@scripts` | Proxy (scripting) | Run and manage scripts. |
| `@seek` | Dream Locator | Fly the camera to a player. |
| `@shuffle` | Parlor | Shuffle the deck. |
| `@sleep` | Ferretgatchi | Put your pets to bed. |
| `@song` | Amp | Announce the song you are playing. |
| `@tarot` | Parlor | Tarot spread. |
| `@toaster` | ToasterMadness | Toaster players. |
| `@tr` / `@translate` | Translator | Translation. |
| `@tray` | Proxy | Minimize to the system tray. |
| `@trivia` | Parlor | Trivia. |
| `@walls` | Proxy | Show or hide walls. |

## Security and checking your download

See `SECURITY.txt` in this folder: how to compare a download with the published SHA-256 fingerprints, what modules are allowed to do (they run inside the game process), what Furnarchy does and does not send over the network, and the optional `@secure-data on` and `strict_modules=1` settings. Game detection in Amp (which looks at the programs running on your PC) is off until you turn on "Show the game I'm playing" in Amp's window.

## Third-party software

`THIRD-PARTY-NOTICES.txt` lists every bundled library with its version and licence, and `licenses\` holds the licence
texts. `doomcore.dll` and `wolfcore.dll` are GPL v2 programs; their complete source is in the source packages and at
https://gitlab.com/StinkMink/furnarchy-4 .

* Wolfenstein 3D engine: Wolf4SDL (id Software source licence + GPL; source and licences are in the source
  archive under `third_party\wolf4sdl`); SDL2 and SDL2_mixer (zlib licence).
* Furetro's Doom uses PureDOOM (https://github.com/Daivuk/PureDOOM), a single-header Doom source port derived
  from id Software's Doom source, licensed under the GNU General Public License v2 (licence text in
  `third_party/puredoom/LICENSE` in the source packages). Doom game data (WAD files) is not included; you need
  your own copy (or the free Freedoom).
