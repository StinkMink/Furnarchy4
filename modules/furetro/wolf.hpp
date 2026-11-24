#pragma once
// Wolfenstein 3D inside the Furetro: loads wolfcore.dll (Wolf4SDL, see third_party/wolf4sdl) as a private copy per game and talks to it.
// The game runs on its own thread inside that DLL with no window; this class pulls its picture and pushes keys and mouse. Windows only.
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "wolf_logic.hpp"
#include "private_copy.hpp"

namespace mapview::wolf {

class Engine {
 public:
  ~Engine() { stop(); }
  [[nodiscard]] bool loaded() const { return dll_ != nullptr; }
  [[nodiscard]] bool running() const { return dll_ != nullptr && status_ && status_() == 1; }
  [[nodiscard]] bool ended() const { return dll_ != nullptr && status_ && status_() == 2; }

  bool start(const std::string& core_dir, const std::string& data_dir, const std::string& game, int mission, std::string& err) {
    stop();
    const std::string src = core_dir + "\\wolfcore.dll";
    bool missing = false;
    std::string why;
    dll_ = load_private_copy(src, "furn_wolfcore_", copy_, why, missing);
    if (!dll_) { err = missing ? "wolfcore.dll is missing from the Furetro folder (" + src + ")" : "could not load wolfcore.dll (" + why + ")"; return false; }
    start_ = reinterpret_cast<StartFn>(GetProcAddress(dll_, "wolf_start"));
    status_ = reinterpret_cast<IntFn>(GetProcAddress(dll_, "wolf_status"));
    message_ = reinterpret_cast<MsgFn>(GetProcAddress(dll_, "wolf_message"));
    frame_ = reinterpret_cast<FrameFn>(GetProcAddress(dll_, "wolf_get_frame"));
    key_ = reinterpret_cast<KeyFn>(GetProcAddress(dll_, "wolf_key"));
    move_ = reinterpret_cast<MoveFn>(GetProcAddress(dll_, "wolf_mouse_move"));
    button_ = reinterpret_cast<KeyFn>(GetProcAddress(dll_, "wolf_mouse_button"));
    pause_ = reinterpret_cast<VoidIntFn>(GetProcAddress(dll_, "wolf_set_paused"));
    quit_ = reinterpret_cast<VoidFn>(GetProcAddress(dll_, "wolf_quit"));
    wait_ = reinterpret_cast<WaitFn>(GetProcAddress(dll_, "wolf_wait_end"));
    wants_ = reinterpret_cast<IntFn>(GetProcAddress(dll_, "wolf_mouse_wanted_export"));
    if (!start_ || !status_ || !message_ || !frame_ || !key_ || !move_ || !button_ || !pause_ || !quit_ || !wait_ || !wants_) { err = "wolfcore.dll is the wrong version"; stop(); return false; }
    if (!start_(data_dir.c_str(), game.c_str(), mission)) { err = message(); if (err.empty()) err = "the game would not start"; stop(); return false; }
    pix_.assign(static_cast<std::size_t>(kMaxW) * kMaxH, 0);
    w_ = h_ = 0;
    held_.clear();
    for (auto& b : btn_) b = false;
    return true;
  }
  /// Asks the game to quit (it saves its settings), waits briefly, then unloads.
  void stop() {
    if (dll_) {
      release_all();
      if (status_ && status_() == 1) quit_();
      if (wait_) wait_(2500);
      FreeLibrary(dll_);
      dll_ = nullptr;
    }
    cleanup();
  }
  [[nodiscard]] std::string message() const { return message_ ? message_() : ""; }
  [[nodiscard]] bool wants_mouse() const { return running() && wants_() != 0; }
  void set_paused(bool on) { if (loaded()) pause_(on ? 1 : 0); }

  /// Mirrors the physically held keys and mouse buttons into the game; `active` false releases everything.
  void sync(bool active, bool wasd) {
    if (!running()) return;
    std::vector<int> want;
    if (active) want = held_scancodes([](unsigned vk) { return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0; }, wasd);
    for (int sc : held_) {
      bool still = false;
      for (int w : want) if (w == sc) still = true;
      if (!still) key_(sc, 0);
    }
    for (int sc : want) {
      bool had = false;
      for (int h : held_) if (h == sc) had = true;
      if (!had) key_(sc, 1);
    }
    held_ = want;
    static const int kVk[3] = {VK_LBUTTON, VK_MBUTTON, VK_RBUTTON};  // SDL buttons 1 left, 2 middle, 3 right
    for (int i = 0; i < 3; ++i) {
      const bool down = active && (GetAsyncKeyState(kVk[i]) & 0x8000);
      if (down != btn_[i]) { btn_[i] = down; button_(i + 1, down ? 1 : 0); }
    }
  }
  void release_all() { sync(false, false); }
  void mouse(int dx, int dy) { if (running() && (dx || dy)) move_(dx, dy); }

  /// Draws the picture (aspect kept, centred in `into`). False until the first frame exists.
  bool draw(HDC dc, const RECT& into) {
    if (!loaded()) return false;
    int w = 0, h = 0, seq = 0;
    if (frame_(pix_.data(), kMaxW, kMaxH, &w, &h, &seq)) { w_ = w; h_ = h; }
    if (w_ <= 0 || h_ <= 0) return false;
    const int aw = into.right - into.left, ah = into.bottom - into.top;
    int dw = aw, dh = aw * 6 / 8;  // Wolfenstein's 320x200 is shown at 4:3
    if (dh > ah) { dh = ah; dw = ah * 8 / 6; }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w_;
    bi.bmiHeader.biHeight = -h_;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, into.left + (aw - dw) / 2, into.top + (ah - dh) / 2, dw, dh, 0, 0, w_, h_, pix_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    return true;
  }

 private:
  static constexpr int kMaxW = 1280, kMaxH = 800;
  using StartFn = int(__cdecl*)(const char*, const char*, int);
  using IntFn = int(__cdecl*)();
  using MsgFn = const char*(__cdecl*)();
  using FrameFn = int(__cdecl*)(std::uint32_t*, int, int, int*, int*, int*);
  using KeyFn = void(__cdecl*)(int, int);
  using MoveFn = void(__cdecl*)(int, int);
  using VoidIntFn = void(__cdecl*)(int);
  using VoidFn = void(__cdecl*)();
  using WaitFn = int(__cdecl*)(int);
  void cleanup() {
    start_ = nullptr; status_ = nullptr; message_ = nullptr; frame_ = nullptr; key_ = nullptr; move_ = nullptr; button_ = nullptr;
    pause_ = nullptr; quit_ = nullptr; wait_ = nullptr; wants_ = nullptr;
    if (!copy_.empty()) { DeleteFileA(copy_.c_str()); copy_.clear(); }
    held_.clear();
  }
  HMODULE dll_ = nullptr;
  std::string copy_;
  StartFn start_ = nullptr;
  IntFn status_ = nullptr, wants_ = nullptr;
  MsgFn message_ = nullptr;
  FrameFn frame_ = nullptr;
  KeyFn key_ = nullptr, button_ = nullptr;
  MoveFn move_ = nullptr;
  VoidIntFn pause_ = nullptr;
  VoidFn quit_ = nullptr;
  WaitFn wait_ = nullptr;
  std::vector<std::uint32_t> pix_;
  int w_ = 0, h_ = 0;
  std::vector<int> held_;
  bool btn_[3] = {false, false, false};
};

}  // namespace mapview::wolf
