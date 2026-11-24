# Furnarchy 4 security notes

## Checking what you downloaded
- Every release comes with a SHA-256 list (`SHA256SUMS-<version>.txt`; the package without Curses and DreamSeek also has a `.sha256` file beside it). The download page lists the same fingerprints for the packages, the proxy programs and each module DLL.
  In PowerShell: `Get-FileHash -Algorithm SHA256 <file>`.
- Every module folder has a `module.sha256`. Furnarchy compares a module with it when the module loads. A module that does not match (or has no list) still loads, with a warning in chat, unless `strict_modules=1` is set in `launch.ini`; then only modules that match or that you approved with `@modtrust <folder>` load. `@modls` shows the result for each module.
- Releases are not code-signed. The checksums prove a file matches what was published, not who published it: get the checksum list from the same place as the release (or from the project page), not from a copy that came with a download you are unsure about.

## What modules can do
Modules are programs (DLLs) that run inside the Furcadia process with the same rights as the client. They can read what you type, including your password at login. Only install modules you trust. Furnarchy masks the login password (`********`) while a line travels through the pipeline and puts it back at the very end, so a module sees the mask and not the password.

## Network use
Furnarchy itself makes no connection of its own: no telemetry and no update check. Features that use the internet are modules you turn on (Translator, Amp's Discord features, Furetro's online game lists, thumbnails and cheat files). All of them use HTTPS. Secrets (tokens, keys) are stored with Windows data protection (DPAPI) and are left out of the log; `@httplog` has switches for more detailed logging, which ask for confirmation first.

## Your data
Settings, logs and saved tokens live in the `data` folder. `@secure-data on` limits that folder to your Windows account and the system (`@secure-data off` undoes it). Keep `data` out of cloud-sync folders if you do not want logs uploaded.

## Known limits (not changed on purpose)
- Modules are not isolated from the client (no separate process).
- Amp's Spotify (Connect API) listener on `127.0.0.1` accepts any local program that connects, as it always did, so that the Spicetify extension keeps working with no setup.
- Releases are not code-signed. `.gitlab-ci.yml` builds, tests (also under AddressSanitizer / UBSan) and packages releases on GitLab; see `docs/CI.md`.

## Reporting a problem
Open an issue on the project's GitLab page, or contact the author directly for anything that should not be public first.
