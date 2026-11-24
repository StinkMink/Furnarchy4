# Third-party code and licences

Furnarchy 4's own code is released under MIT-0. It includes the libraries below. The versions are the snapshots that are in
`third_party/` (or built from them); none of them is fetched at build time except SDL2 and SDL2_mixer, which
`tools/build_wolfdeps.sh` builds for the Wolfenstein engine.

| Component | Where | Version / state | Licence | Used for |
|---|---|---|---|---|
| GameMonkey Script | `third_party/gm` | 2003 snapshot (Auran) | MIT-style, `third_party/gm/LICENSE-gm.txt` | user scripts and skins |
| TinyXML | `third_party/tinyxml` | 2.4.3 | zlib | `skin.xml` |
| doctest | `third_party/doctest` | single header | MIT, `third_party/doctest/LICENSE.txt` | tests only, never shipped |
| PureDOOM | `third_party/puredoom` | single-header snapshot (upstream commit not recorded) | **GPL v2**, `third_party/puredoom/LICENSE` | `doomcore.dll` (Furetro) |
| Wolf4SDL | `third_party/wolf4sdl` | snapshot | **id Software licence or GPL v2**, `license-id.txt`, `license-gpl.txt` (the OPL emulator is GPL) | `wolfcore.dll` (Furetro) |
| SDL2, SDL2_mixer | built by `tools/build_wolfdeps.sh` | as built | zlib | linked into `wolfcore.dll` |

## The two GPL libraries

`doomcore.dll` (Doom) and `wolfcore.dll` (Wolfenstein 3D) are separate DLLs in `modules\furetro\`. They are built from the
GPL v2 sources above together with the small host files in `modules/furetro/doomcore/` and `modules/furetro/wolfcore/`, and the Furetro
module loads them at run time. These two DLLs are covered by the GPL v2, not MIT-0:

* The complete corresponding source (the engines, the host files, the build scripts and CMake files) is in every Furnarchy 4 source
  package, and in the repository at https://gitlab.com/StinkMink/furnarchy-4 .
* If you received only the Windows package, you can get the same source from there or by asking the person who gave you the package.
  This offer holds for as long as that package is distributed.
* You may modify and rebuild them (see `docs` and `tools/CROSS-BUILD-NOTES.md` in the source) and put your own build in place of the DLL.
* The licence texts are in the Windows package under `licenses\`.

No game data (Doom WAD files, Wolfenstein data files) is included; you supply your own.

This file records facts about the files in this project; it is not legal advice.
