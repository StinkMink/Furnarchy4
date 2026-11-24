# GitLab CI/CD for Furnarchy 4

The file `.gitlab-ci.yml` in the repository root defines the pipeline. It runs on GitLab's own machines; nothing needs to be installed on yours.

## What runs when
| Trigger | Jobs |
|---|---|
| Every push / merge request | `native-tests` (the unit tests on Linux), `sanitizers` (the same tests under AddressSanitizer + UBSan; allowed to fail for now) |
| "Run pipeline" on a branch, or the play button on a pipeline | also `windows-package` (manual: builds the Windows programs and the zip) |
| Pushing a tag like `1.2.1` | all of the above, with `windows-package` automatic, then `release` |

`windows-package` builds the **no-Curses / no-DreamSeek** package only, the same one that is kept in `built/`, with `tools/package.sh` in `PACKAGE_MODE=nocurses`. It checks the result (SHA-256 file matches, no DreamSeek or Curses, no forbidden words in the readme) and keeps `dist/Furnarchy4-win32-nocurses-<version>.zip`, its `.sha256` and `SHA256SUMS-<version>.txt` as job artifacts. The `release` job attaches the zip and its checksum to a GitLab Release.

## First-time setup
1. In the project: Settings, CI/CD, Runners: make sure "Enable instance runners for this project" is on (GitLab.com offers free shared runners with a monthly minutes allowance).
2. Keep `.gitlab-ci.yml`, `tools/ci/`, `tools/package.sh`, `tools/build-helper64.sh`, `tools/build_wolfdeps.sh`, `tools/readme_html.py` and this file in the repository, together with the matching source tree (the Windows job needs `THIRD_PARTY.md`, `SECURITY.md`, `data/` and `third_party/` as in the release it builds).
3. The first pipeline starts by itself on that push. `native-tests` should be green within a few minutes.
4. To try the Windows build: Build, Pipelines, open the pipeline, press the play button on `windows-package`. The first run also builds SDL2 for Wolfenstein 3D (cached afterwards) and takes the longest.
5. To make a release: push a tag with a plain version number, for example `1.2.1` (no `v`). The tag name becomes the version in the file names and in `version.txt`.

## If something fails
Open the failing job and read the last lines of its log. The usual suspects for the Windows job:
- The compiler image (`LLVM_MINGW_IMAGE` at the top of the file). It is pinned to a specific version on purpose. If the name is not found, look up a current tag of `mstorsjo/llvm-mingw` on Docker Hub (a 18.x LLVM build matches the releases made by hand).
- The `apt-get` line (a package name not found).
- A compile error that only shows with this toolchain: send me the log.

## What it does not do
- No code signing (that needs a certificate).
- It cannot run the game: the packages still need a try on Windows.
- Builds are not bit-for-bit identical to the hand-made ones (the toolchain differs), so hashes will differ between a CI build and one made by hand. Use the hashes of the file you actually download.
