# Client profiles

`resolve_client_profile()` computes the exe's CRC32, looks for `memlocs/*.ini` with that
`CRC32=`, and otherwise scans the executable sections for the four signatures in
`core/src/client_profile.cpp` (each must match exactly once). A profile is only accepted if the
chat object pointer lies inside the image and the pipe-patch byte is a short `je`.

To support a new 3.x build: run `FURN_TEST_CLIENT=<exe> furn_tests`; if signature resolution
fails the diagnostic lists which pattern had 0 or >1 matches. Adjust the wildcards, or write
an ini (keys: `CRC32 CLIENT_ABI=1 CHATBOX_PUSH_FN CHATBOX_PUSH_SYSMSG_FN CHATBOX_RENDER_PIPE_JMP
SHOWPLAYERMENU_FN CHATBOX_OBJ_P`, hex without `0x`).
Older 2.x ini files are parsed (`HookAbi::Legacy2x`) but their hooks are not implemented in the
C++20 runtime — see the roadmap.
