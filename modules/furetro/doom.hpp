#pragma once
// The built-in Doom for the Furetro: loads doomcore.dll (a PureDOOM engine, see third_party/puredoom) as a private
// copy per game, feeds it keys and mouse, and hands back its 320x200 picture. Windows only.
#include <windows.h>
#include <mmsystem.h>

#include <cstring>
#include <string>

#include "doom_logic.hpp"
#include "private_copy.hpp"

namespace mapview::doom {

class Engine {
 public:
  ~Engine() { stop(); }
  [[nodiscard]] bool running() const { return dll_ != nullptr && !ended_; }
  [[nodiscard]] bool loaded() const { return dll_ != nullptr; }

  /// Loads a fresh copy of doomcore.dll (the engine keeps everything in globals, so it cannot be restarted in place).
  bool start(const std::string& core_dir, const std::string& iwad, const std::string& pwad, const std::string& save_dir, std::string& err) {
    stop();
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    sweep(tmp);
    const std::string src = core_dir + "\\doomcore.dll";
    bool missing = false;
    std::string why;
    dll_ = load_private_copy(src, "furn_doomcore_", copy_, why, missing);
    if (!dll_) { err = missing ? "doomcore.dll is missing from the Furetro folder (" + src + ")" : "could not load doomcore.dll (" + why + ")"; return false; }
    start_ = reinterpret_cast<StartFn>(GetProcAddress(dll_, "dc_start"));
    update_ = reinterpret_cast<UpdateFn>(GetProcAddress(dll_, "dc_update"));
    frame_ = reinterpret_cast<FrameFn>(GetProcAddress(dll_, "dc_frame"));
    key_ = reinterpret_cast<KeyFn>(GetProcAddress(dll_, "dc_key"));
    mouse_ = reinterpret_cast<MouseFn>(GetProcAddress(dll_, "dc_mouse"));
    button_ = reinterpret_cast<KeyFn>(GetProcAddress(dll_, "dc_button"));
    menu_ = reinterpret_cast<IntFn>(GetProcAddress(dll_, "dc_menu_active"));
    msg_ = reinterpret_cast<MsgFn>(GetProcAddress(dll_, "dc_message"));
    resync_ = reinterpret_cast<VoidFn>(GetProcAddress(dll_, "dc_resync"));
    sound_ = reinterpret_cast<SoundFn>(GetProcAddress(dll_, "dc_sound"));
    midi_ = reinterpret_cast<MidiFn>(GetProcAddress(dll_, "dc_midi"));
    if (!start_ || !update_ || !frame_ || !key_ || !mouse_ || !button_ || !menu_ || !msg_) { err = "doomcore.dll is the wrong version"; stop(); return false; }
    char e[400] = {};
    if (start_(iwad.c_str(), pwad.c_str(), save_dir.c_str(), e, sizeof e) != 0) { err = e; stop(); return false; }
    ended_ = false;
    for (auto& h : held_) h = false;
    return true;
  }
  void stop() {
    audio_close();
    if (dll_) { FreeLibrary(dll_); dll_ = nullptr; }
    cleanup();
    ended_ = false;
  }
  /// Runs the game for however many 35 Hz tics are due. False once Doom has quit.
  bool update() {
    if (!running()) return false;
    if (!update_()) { ended_ = true; return false; }
    return true;
  }
  /// Draws the picture (aspect kept, centred in `into`).
  bool draw(HDC dc, const RECT& into) {
    if (!loaded()) return false;
    int w = 0, h = 0;
    const unsigned* px = frame_(&w, &h);
    if (!px) return false;
    const int aw = into.right - into.left, ah = into.bottom - into.top;
    int dw = aw, dh = aw * 3 / 4;  // Doom's 320x200 is shown at 4:3
    if (dh > ah) { dh = ah; dw = ah * 4 / 3; }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, into.left + (aw - dw) / 2, into.top + (ah - dh) / 2, dw, dh, 0, 0, w, h, px, &bi, DIB_RGB_COLORS, SRCCOPY);
    return true;
  }
  [[nodiscard]] bool menu_active() const { return running() && menu_() != 0; }
  [[nodiscard]] std::string message() const { return msg_ ? msg_() : ""; }

  void tap(int doom_key) { if (running()) { key_(doom_key, 1); pending_up_ = doom_key; } }
  /// Mirrors the physically held Num keys (and mouse buttons) into the game; `active` false releases everything.
  void sync(bool active) {
    if (!running()) return;
    if (pending_up_) { key_(pending_up_, 0); pending_up_ = 0; }
    for (std::size_t i = 0; i < binds().size() && i < kMaxKeys; ++i) {
      const auto& b = binds()[i];
      const bool down = active && (GetAsyncKeyState(static_cast<int>(b.vk)) & 0x8000) != 0;
      if (down != held_[i]) { held_[i] = down; key_(target_for(b.vk, b.to, wasd_), down ? 1 : 0); }
    }
    static const int kBtn[3] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
    for (int i = 0; i < 3; ++i) {
      const bool down = active && (GetAsyncKeyState(kBtn[i]) & 0x8000);
      if (down != btn_[i]) { btn_[i] = down; button_(i, down ? 1 : 0); }
    }
  }
  void release_all() { sync(false); }
  void set_wasd(bool on) { if (on != wasd_) { release_all(); wasd_ = on; } }

  // ---- audio: effects through waveOut (11025 Hz, 16-bit stereo, 512-sample blocks), music as MIDI messages at 140 Hz ----
  /// Starts or silences playback. Call pump_audio() every timer tick while active.
  void set_audio(bool on) {
    if (on == audio_on_ || !running()) { if (!on) audio_off(); return; }
    audio_on_ = true;
    if (!wo_) {
      WAVEFORMATEX f{};
      f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = 11025; f.wBitsPerSample = 16;
      f.nBlockAlign = 4; f.nAvgBytesPerSec = 11025 * 4;
      if (waveOutOpen(&wo_, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR) {
        for (auto& h : hdr_) { h = {}; h.lpData = reinterpret_cast<LPSTR>(buf_[&h - hdr_]); h.dwBufferLength = sizeof buf_[0]; waveOutPrepareHeader(wo_, &h, sizeof h); h.dwFlags |= WHDR_DONE; }
      } else wo_ = nullptr;
    }
    if (!mo_ && midiOutOpen(&mo_, MIDI_MAPPER, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) mo_ = nullptr;
    if (wo_) waveOutRestart(wo_);
    midi_last_ = GetTickCount();
  }
  void pump_audio() {
    if (!audio_on_ || !running()) return;
    if (wo_ && sound_) {
      for (auto& h : hdr_) {
        if (!(h.dwFlags & WHDR_DONE)) continue;
        if (const short* p = sound_()) std::memcpy(buf_[&h - hdr_], p, sizeof buf_[0]); else std::memset(buf_[&h - hdr_], 0, sizeof buf_[0]);
        if (vol_ < 100) { short* b = reinterpret_cast<short*>(buf_[&h - hdr_]); for (std::size_t i = 0; i < sizeof buf_[0] / sizeof(short); ++i) b[i] = static_cast<short>(b[i] * vol_ / 100); }
        h.dwFlags &= ~static_cast<DWORD>(WHDR_DONE);
        waveOutWrite(wo_, &h, sizeof h);
      }
    }
    if (mo_ && midi_) {
      const DWORD now = GetTickCount();
      int due = static_cast<int>((now - midi_last_) * 140 / 1000);
      if (due > 0) {
        midi_last_ += static_cast<DWORD>(due) * 1000 / 140;
        if (due > 40) due = 40;
        while (due-- > 0) for (int guard = 0; guard < 64; ++guard) { const unsigned long m = midi_(); if (!m) break; send_midi(static_cast<DWORD>(m)); }
      }
    }
  }
  /// Master volume 0-100 for sound effects and (as scaled channel-volume messages) music.
  void set_volume(int percent) {
    vol_ = percent < 0 ? 0 : (percent > 100 ? 100 : percent);
    if (mo_) for (DWORD ch = 0; ch < 16; ++ch) if (ch_vol_[ch] >= 0) midiOutShortMsg(mo_, 0x07B0u | ch | (static_cast<DWORD>(ch_vol_[ch] * vol_ / 100) << 16));
  }
  void send_midi(DWORD m) {
    if ((m & 0xF0u) == 0xB0u && ((m >> 8) & 0xFFu) == 7u) {  // channel volume: remember what the game asked for, send it scaled
      const DWORD ch = m & 0x0Fu;
      ch_vol_[ch] = static_cast<int>((m >> 16) & 0x7Fu);
      m = (m & 0xFFFFu) | (static_cast<DWORD>(ch_vol_[ch] * vol_ / 100) << 16);
    }
    midiOutShortMsg(mo_, m);
  }
  void audio_off() {
    if (!audio_on_) return;
    audio_on_ = false;
    if (wo_) waveOutPause(wo_);
    if (mo_) for (DWORD ch = 0; ch < 16; ++ch) midiOutShortMsg(mo_, 0x7BB0u | ch);  // all notes off
  }
  void audio_close() {
    audio_on_ = false;
    if (wo_) {
      waveOutReset(wo_);
      for (auto& h : hdr_) waveOutUnprepareHeader(wo_, &h, sizeof h);
      waveOutClose(wo_);
      wo_ = nullptr;
    }
    if (mo_) { midiOutReset(mo_); midiOutClose(mo_); mo_ = nullptr; }
  }
  void resync_time() { if (resync_) resync_(); }
  void mouse(int dx, int dy) { if (running() && (dx || dy)) mouse_(dx, dy); }
  /// After a pause: treat whatever is held right now as already held, so resuming does not fire a shot.
  void resync_buttons() {
    static const int kBtn[3] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
    for (int i = 0; i < 3; ++i) btn_[i] = (GetAsyncKeyState(kBtn[i]) & 0x8000) != 0;
    for (std::size_t i = 0; i < binds().size() && i < kMaxKeys; ++i) held_[i] = (GetAsyncKeyState(static_cast<int>(binds()[i].vk)) & 0x8000) != 0;
  }

 private:
  using StartFn = int (*)(const char*, const char*, const char*, char*, int);
  using UpdateFn = int (*)();
  using FrameFn = const unsigned* (*)(int*, int*);
  using KeyFn = void (*)(int, int);
  using MouseFn = void (*)(int, int);
  using IntFn = int (*)();
  using MsgFn = const char* (*)();
  using VoidFn = void (*)();
  using SoundFn = const short* (*)();
  using MidiFn = unsigned long (*)();
  static void sweep(const char* dir) {  // copies left behind by a crashed session
    WIN32_FIND_DATAA fd;
    const std::string pat = std::string(dir) + "furn_doomcore_*.dll";
    HANDLE h = FindFirstFileA(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do { DeleteFileA((std::string(dir) + fd.cFileName).c_str()); } while (FindNextFileA(h, &fd));
    FindClose(h);
  }
  void cleanup() { if (!copy_.empty()) { DeleteFileA(copy_.c_str()); copy_.clear(); } }

  HMODULE dll_ = nullptr;
  std::string copy_;
  StartFn start_ = nullptr;
  UpdateFn update_ = nullptr;
  FrameFn frame_ = nullptr;
  KeyFn key_ = nullptr, button_ = nullptr;
  MouseFn mouse_ = nullptr;
  IntFn menu_ = nullptr;
  MsgFn msg_ = nullptr;
  VoidFn resync_ = nullptr;
  SoundFn sound_ = nullptr;
  MidiFn midi_ = nullptr;
  bool ended_ = false;
  static constexpr std::size_t kMaxKeys = 128;
  bool held_[kMaxKeys]{};
  bool btn_[3]{};
  int pending_up_ = 0;
  bool audio_on_ = false, wasd_ = false;
  int vol_ = 100;
  int ch_vol_[16] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
  HWAVEOUT wo_ = nullptr;
  WAVEHDR hdr_[4]{};
  short buf_[4][1024]{};
  HMIDIOUT mo_ = nullptr;
  DWORD midi_last_ = 0;
};

}  // namespace mapview::doom
