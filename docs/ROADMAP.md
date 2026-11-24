# Roadmap: what was NOT ported from Furnarchy 2 (and why)

Furnarchy 2 is ~150k lines of C++03/MFC-era code. This rewrite ports the architecture and the
parts that matter for the 3.x client, and is honest about the rest:

| Item | Status |
|---|---|
| gm scripting engine + script bindings | Skins use it (see below); user-script bindings (`Stage::Scripts`) are not wired up yet. Original note: Plan: vendor `gm` behind `FURN_WITH_GM`, expose the pipeline as `Stage::Scripts`/`ScriptsLate` (the hooks already exist). |
| Legacy `f2_*` native modules | Manifest adapter `f2` is recognised but loading is refused. Plan: a compat DLL exporting the `f2_*` subset that forwards to the host table. |
| 2.x client hooks (inputbox, render pipe jmp variants, window hooks) | Not ported; Legacy2x profiles parse but hooks are skipped with a log message. |
| Skin (FSML engine) | Ported: skin.xml (tinyxml) + skin.gm (the original GameMonkey interpreter, vendored in `third_party/gm`) + GDI+ drawing, in `platform/win32/fsml/` and `skin_window.cpp`. The Furnarchy 2 "fat" skin runs unmodified. |
| Amp, Chatty, Parlor, Dice of Fate | Ported (`modules/amp`, `modules/chatty` = Markdown Chat + Notifier, `modules/parlor` = 8-Ball + Cards + Trivia + Hangman, `modules/diceoffate`). |
| Eggy | Skipped on purpose: the Furcadia client now has this built in. |
| Curses | Out of scope: it is a standalone character-editor app, not a Furnarchy module. |
| Full configuration dialogs | Right-click > Configure prints help in chat; settings via commands (`@idle ...`). |
| Tweetarchy | Not ported — the Twitter API it targeted no longer exists. |
| Director / Tricorder | No source available. |
| Timestamps in chat, `@` command echo options, per-character settings | Easy to add on top of `on_chatbox`; not done. |
| Windows build verification | Needs a Windows machine; see README "Not verified". |

## Process lifetime (checked)
The runtime is deliberately never torn down on exit (the OS reclaims everything). The only things that can outlive the client are child processes: Amp's PowerShell media reader now runs inside a kill-on-close Job Object and also exits when its parent is gone. Amp's cover-art download never blocks shutdown.
