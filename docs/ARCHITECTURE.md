# Architecture

```
 Furcadia.exe ──send()/recv()──►  hooks (platform/win32/socket_hooks)
                                      │ Transport (real socket)
                                      ▼
                                  NetProxy ── LineBuffer framing, state machine, SOCKS passthrough
                                      │ lines
                                      ▼
                         Pipeline: Filters → Scripts → Modules(Draft,Revising,Final) → ScriptsLate → World
                                      │
                    ModuleRegistry ◄──┘   (native C-ABI modules, one DLL each)
```
Everything runs on the client's UI thread; there is no locking. `core/` never includes a
Windows header, so all of the above except the thin hooks is unit tested natively.

## Key decisions vs. Furnarchy 2
* **No exceptions/RTTI across DLL boundaries**: modules speak a plain C ABI (`module_api.h`),
  so modules built with any compiler/runtime work and survive core upgrades (struct_size
  prefixes).
* **Signatures instead of per-build tables** (`signature.hpp`, `client_profile.cpp`). Memloc
  `.ini` files are still honoured first so a known-good profile always wins.
* **Injection without rewriting the PE**: the launcher patches `jmp stub` over the client's
  entry point; the stub (see `x86::build_loader_stub`) loads `furn4.dll`, calls its
  `furn_inject_ready`, which restores the entry bytes and returns. No code-cave in headers.
* **Non-blocking outbound**: queued lines are flushed with non-blocking writes from `pump()`
  and the 160 ms timer (Furnarchy 2 used `select()` with a 500 ms timeout on the UI thread).
* **Hook sites are verified before patching** (`kAddLinePrologue`, ...). Unknown bytes ⇒ the
  hook is skipped and logged, never blindly written.

## Hook sites (Feb-2017 client)
| Site | Address | Purpose | Convention |
|---|---|---|---|
| AddLine | `0x4851B0` | every chat-box line (4 callers) | thiscall, `ret 0x10` |
| sysmsg helper | `0x430640` | show text in chat box | `ECX = char*` |
| player menu | `0x42F1B0` | right-click menu on a name | ECX=name, EDX, 1 stack arg |
| pipe `je` | `0x4A2C0D` | `|` is not a line divider | NOP the 2-byte `je` |
| chat object ptr | `0x67442C` | null until the UI exists | data |

## Protocol notes used
base-95 (digits 32..126, MSB first) and base-220 (offset 35, LSB first) numbers; shortnames
(lower-case alnum, Latin-1 accents folded, `&amp;` stays literal text); lines are LF-terminated,
outbound lines longer than ~3 KB get the client dropped, so they are clipped.
