# Writing a module

```cpp
#include "furn/module.hpp"
class Hello final : public furn::Module {
 public:
  explicit Hello(const FurnHost& h) : Module(h) {}
  void on_start() override { speak("loaded"); }
  bool on_command(const std::vector<std::string_view>& argv) override {
    if (argv[0] != "hello") return false;
    speak("hi!"); return true;
  }
};
FURN_DEFINE_MODULE(Hello, "Hello", "1.0", "me", "demo")
```
Folder layout: `modules/<folder>/module.ini` + `<folder>.dll`:
```
name=Hello
uuid={6c1f4a52-7d0e-4d54-9b16-2f8a3c5e0a01}   # generate your own
adapter=native
```
Callbacks: `on_start/stop/enable/tick/connected/disconnected/logged_in`, `on_chatbox` (return
true to block), `on_inbound/on_outbound` (called for Draft, Revising and Final passes; check
`line.revision`), `on_command`. Inside a line callback use `revise_line()` / `hide_line()`.
Never let exceptions escape: the SDK wraps every callback, but keep that in mind if you write
the C ABI by hand. Build with `furn_module(<name> sources...)` in `modules/CMakeLists.txt`.

Markup in `speak()` uses the client's single-quote style (`<font color='success'>`).
`@modon <folder|uuid>`, `@modoff`, `@modls` manage modules; the enabled set persists in
`enabled_modules.txt`.
