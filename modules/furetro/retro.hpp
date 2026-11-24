#pragma once
// A libretro front end inside the Furetro: loads a libretro core DLL (you supply the cores and the games), runs it on the overlay's timer,
// shows its picture, plays its sound through waveOut and feeds it the keyboard and a gamepad. Software-rendered cores only (no OpenGL/D3D cores).
// Windows only; the pure parts are in retro_logic.hpp.
#include <windows.h>

#include "furn/sys_load.hpp"
#include <mmsystem.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "retro_gl.hpp"
#include "retro_d3d.hpp"
#include "retro_vk.hpp"
#include "retro_logic.hpp"
#include "retro_remote.hpp"

namespace mapview::retro {

// ---- the pieces of libretro.h we use (the API is stable: version 1) ----
struct SystemInfo { const char* library_name; const char* library_version; const char* valid_extensions; bool need_fullpath; bool block_extract; };
struct GameInfo { const char* path; const void* data; std::size_t size; const char* meta; };
struct GameGeometry { unsigned base_width, base_height, max_width, max_height; float aspect_ratio; };
struct SystemTiming { double fps, sample_rate; };
struct SystemAvInfo { GameGeometry geometry; SystemTiming timing; };
struct Variable { const char* key; const char* value; };
struct LogCallback { void(__cdecl* log)(int level, const char* fmt, ...); };

struct OptionValue { const char* value; const char* label; };
struct OptionDef { const char* key; const char* desc; const char* info; OptionValue values[128]; const char* default_value; };
struct OptionDefV2 { const char* key; const char* desc; const char* desc_categorized; const char* info; const char* info_categorized; const char* category_key; OptionValue values[128]; const char* default_value; };
struct OptionCategoryV2 { const char* key; const char* desc; const char* info; };
struct OptionsV2 { OptionCategoryV2* categories; OptionDefV2* definitions; };
struct InputDescriptor { unsigned port, device, index, id; const char* description; };
struct HwRenderCallback {  // retro_hw_render_callback
  unsigned context_type;
  void(__cdecl* context_reset)();
  std::uintptr_t(__cdecl* get_current_framebuffer)();
  void*(__cdecl* get_proc_address)(const char*);
  bool depth, stencil, bottom_left_origin;
  unsigned version_major, version_minor;
  bool cache_context;
  void(__cdecl* context_destroy)();
  bool debug_context;
};
struct OptionDisplay { const char* key; bool visible; };

struct CoreInfo {
  std::string file;  // full path of the DLL
  std::string name, version, exts;
  bool need_fullpath = false, block_extract = false, ok = false;
  std::string error;  // why a probe failed (for browser.log)
};

/// First connected Xbox-style pad (XInput is loaded on demand, so there is no import; a missing pad is polled only once a second).
class XInputPad {
 public:
  struct State { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
  bool poll(unsigned& buttons, int& lx, int& ly) {
    if (!tried_) {
      tried_ = true;
      for (const char* n : {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"}) { lib_ = furn::sys::load_system_library(n); if (lib_) break; }
      if (lib_) get_ = reinterpret_cast<Get>(GetProcAddress(lib_, "XInputGetState"));
    }
    if (!get_) return false;
    const DWORD now = GetTickCount();
    if (!connected_ && now - last_ < 1000) return false;
    last_ = now;
    State s{};
    connected_ = false;
    for (DWORD i = 0; i < 4; ++i) if (get_(i, &s) == ERROR_SUCCESS) { connected_ = true; break; }
    if (connected_) { buttons = s.buttons; lx = s.lx; ly = s.ly; }
    return connected_;
  }

 private:
  using Get = DWORD(WINAPI*)(DWORD, State*);
  HMODULE lib_ = nullptr;
  Get get_ = nullptr;
  bool tried_ = false, connected_ = false;
  DWORD last_ = 0;
};

/// Plays 16-bit stereo through waveOut from a small ring, polled from the overlay's timer (no extra thread).
class AudioOut {
 public:
  ~AudioOut() { close(); }
  bool open(int rate) {
    close();
    if (rate < 8000 || rate > 96000) rate = 44100;
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = static_cast<DWORD>(rate); f.wBitsPerSample = 16;
    f.nBlockAlign = 4; f.nAvgBytesPerSec = static_cast<DWORD>(rate) * 4;
    if (waveOutOpen(&wo_, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { wo_ = nullptr; return false; }
    chunk_ = static_cast<std::size_t>(rate) / 25;  // 40 ms
    ring_.assign(chunk_ * 12 * 2, 0);
    head_ = tail_ = fill_ = 0;
    for (int i = 0; i < kBufs; ++i) {
      data_[i].assign(chunk_ * 2, 0);
      hdr_[i] = {};
      hdr_[i].lpData = reinterpret_cast<LPSTR>(data_[i].data());
      hdr_[i].dwBufferLength = static_cast<DWORD>(data_[i].size() * 2);
      waveOutPrepareHeader(wo_, &hdr_[i], sizeof hdr_[i]);
      waveOutWrite(wo_, &hdr_[i], sizeof hdr_[i]);  // silence primes the queue
    }
    return true;
  }
  void close() {
    if (!wo_) return;
    waveOutReset(wo_);
    for (auto& h : hdr_) waveOutUnprepareHeader(wo_, &h, sizeof h);
    waveOutClose(wo_);
    wo_ = nullptr;
  }
  [[nodiscard]] bool is_open() const { return wo_ != nullptr; }
  void set_volume(int percent) { vol_ = std::clamp(percent, 0, 100); }
  void push(const std::int16_t* s, std::size_t frames) {
    if (!wo_) return;
    const std::size_t cap = ring_.size() / 2;
    for (std::size_t i = 0; i < frames; ++i) {
      if (fill_ == cap) { head_ = (head_ + 1) % cap; --fill_; }  // too far ahead: drop the oldest
      ring_[tail_ * 2] = s[i * 2];
      ring_[tail_ * 2 + 1] = s[i * 2 + 1];
      tail_ = (tail_ + 1) % cap;
      ++fill_;
    }
  }
  /// Refills the buffers waveOut has finished with.
  void pump() {
    if (!wo_) return;
    const std::size_t cap = ring_.size() / 2;
    for (int i = 0; i < kBufs; ++i) {
      if (!(hdr_[i].dwFlags & WHDR_DONE)) continue;
      std::int16_t* d = data_[i].data();
      for (std::size_t f = 0; f < chunk_; ++f) {
        if (fill_ > 0) {
          d[f * 2] = static_cast<std::int16_t>(ring_[head_ * 2] * vol_ / 100);
          d[f * 2 + 1] = static_cast<std::int16_t>(ring_[head_ * 2 + 1] * vol_ / 100);
          head_ = (head_ + 1) % cap; --fill_;
        }
        else { d[f * 2] = d[f * 2 + 1] = 0; }
      }
      waveOutWrite(wo_, &hdr_[i], sizeof hdr_[i]);
    }
  }
  void pause(bool on) {
    if (!wo_ || on == paused_) return;
    paused_ = on;
    if (on) waveOutPause(wo_); else waveOutRestart(wo_);
  }

 private:
  static constexpr int kBufs = 4;
  HWAVEOUT wo_ = nullptr;
  WAVEHDR hdr_[kBufs]{};
  std::vector<std::int16_t> data_[kBufs];
  std::vector<std::int16_t> ring_;
  std::size_t chunk_ = 1764, head_ = 0, tail_ = 0, fill_ = 0;
  bool paused_ = false;
  int vol_ = 100;
};

class Core {
 public:
  ~Core() { stop(); }
  [[nodiscard]] bool running() const { return remote_ ? remote_->running() : lib_ != nullptr && loaded_; }
  [[nodiscard]] const std::string& core_name() const { return remote_ ? remote_->name() : name_; }
  [[nodiscard]] std::string last_log() const { return remote_ ? remote_->log() : log_; }
  [[nodiscard]] bool shutdown_requested() const { return remote_ ? remote_->ended() : shutdown_; }
  /// True when this core runs in the 64-bit helper process.
  [[nodiscard]] bool is_remote() const { return remote_ != nullptr; }

  /// Reads a core's name and the file types it plays, without starting it.
  static CoreInfo probe(const std::string& dll) {
    static std::mutex probe_mutex;  // one core loaded at a time, whichever thread asks
    std::lock_guard<std::mutex> lock(probe_mutex);
    CoreInfo ci;
    ci.file = dll;
    if (!in_helper() && pe_machine(dll) == 0x8664) {  // a 64-bit core: ask the helper
      const auto pr = ipc::probe_with_helper(helper_path(), dll);
      ci.error = pr.error; ci.ok = pr.ok; ci.name = pr.name; ci.version = pr.version; ci.exts = pr.exts; ci.need_fullpath = pr.need_fullpath; ci.block_extract = pr.block_extract;
      return ci;
    }
    HMODULE m = LoadLibraryExA(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) { ci.error = "LoadLibrary failed, error " + std::to_string(GetLastError()) + (pe_machine(dll) == 0x8664 ? " (64-bit core, loaded by the helper)" : ""); return ci; }
    using GetInfo = void(__cdecl*)(SystemInfo*);
    using Ver = unsigned(__cdecl*)();
    auto gi = reinterpret_cast<GetInfo>(GetProcAddress(m, "retro_get_system_info"));
    auto av = reinterpret_cast<Ver>(GetProcAddress(m, "retro_api_version"));
    if (gi && av && av() == 1 && GetProcAddress(m, "retro_run")) {
      SystemInfo si{};
      gi(&si);
      ci.name = si.library_name ? si.library_name : "";
      ci.version = si.library_version ? si.library_version : "";
      ci.exts = si.valid_extensions ? si.valid_extensions : "";
      ci.need_fullpath = si.need_fullpath;
      ci.block_extract = si.block_extract;
      ci.ok = true;
    } else ci.error = std::string("not a libretro core: ") + (gi ? "" : "retro_get_system_info ") + (av ? "" : "retro_api_version ") + "missing, or the API version is not 1";
    FreeLibrary(m);
    return ci;
  }

  /// `firmware_dirs`: folders (cores, games...) searched for BIOS/firmware files, which are copied into `system_dir` where cores look for them.
  bool start(const std::string& core_dll, const std::string& rom, const std::string& system_dir, const std::string& save_dir, const std::string& options_dir,
             const std::vector<std::string>& firmware_dirs, std::string& err) {
    note_.clear();
    if (!in_helper() && pe_machine(core_dll) == 0x8664) return start_remote(core_dll, rom, system_dir, save_dir, options_dir, firmware_dirs, err);
    hw_setup_failed_ = false;
    const bool first_ok = start_impl(core_dll, rom, system_dir, save_dir, options_dir, firmware_dirs, err);
    if (!first_ok && !(hw_setup_failed_ && allow_hw_)) return false;
    if (!first_ok || (hw_requested_ && !hw_active_)) {
      // The core wants an OpenGL/Vulkan context, which this front end cannot give it. Cores with a software renderer fall back to it, but their save
      // states then read video memory that does not exist - so switch such a core's renderer option to Software and start it again.
      // (the 64-bit helper can give OpenGL, so a core that insisted on Vulkan or Direct3D is moved to its OpenGL renderer when it has one)
      std::string key, want = "software";
      if (allow_hw_) for (const auto& o : opts_) {
        if (lower(o.key).find("renderer") == std::string::npos) continue;
        for (const auto& v : o.values) if (lower(v) == "opengl" && o.cur != v) { key = o.key; want = v; break; }
        if (!key.empty()) break;
      }
      if (key.empty()) for (const auto& o : opts_) if (lower(o.key).find("renderer") != std::string::npos && o.has_value("software") && o.cur != "software") { key = o.key; break; }
      if (!key.empty()) {
        set_option(key, want);
        diag("core asked for a hardware renderer this front end lacks: switched option " + key + " to " + want + " and restarting it");
        const std::string n = want != "software" ? "This core's Vulkan/Direct3D renderer could not be started on this computer (see retro.log), so its renderer option (" + key + ") was set to OpenGL and the game restarted."
                                               : "This core asked for a hardware (OpenGL/Vulkan) renderer, which this front end cannot provide, so its renderer option (" + key + ") was set to Software and the game restarted. Save states need it.";
        stop();
        const bool ok = start_impl(core_dll, rom, system_dir, save_dir, options_dir, firmware_dirs, err);
        note_ = n;
        return ok;
      }
      if (!first_ok) return false;  // the Direct3D/Vulkan renderer could not start and the core has no other renderer to fall back to: err says why
      note_ = "This core asked for a hardware (OpenGL/Vulkan) renderer, which this front end cannot provide, and it has no Software renderer option; it may run poorly or fail to save states.";
    }
    return true;
  }
  /// Lets cores that ask for an OpenGL renderer have one (the 64-bit helper does; the in-process 32-bit host stays software-only).
  void set_allow_hw(bool on) { allow_hw_ = on; }
  [[nodiscard]] bool hw_active() const { return hw_active_; }
  /// The newest picture (0x00RRGGBB, top row first), its size and a counter that grows with every new frame - for the helper to hand to the module.
  [[nodiscard]] const std::vector<std::uint32_t>& frame() const { return frame_; }
  [[nodiscard]] int frame_w() const { return fw_; }
  [[nodiscard]] int frame_h() const { return fh_; }
  [[nodiscard]] double aspect() const { return aspect_; }
  [[nodiscard]] unsigned long frame_serial() const { return frame_serial_; }
  /// A one-off message about how the core was started (cleared when read).
  std::string take_note() {
    std::string n;
    n.swap(note_);
    if (remote_ && n.empty() && !remote_note_taken_) { n = remote_->note(); remote_note_taken_ = true; }
    return n;
  }
  bool start_remote(const std::string& core_dll, const std::string& rom, const std::string& system_dir, const std::string& save_dir, const std::string& options_dir,
                    const std::vector<std::string>& firmware_dirs, std::string& err) {
    stop();
    system_dir_ = system_dir; save_dir_ = save_dir; core_path_ = core_dll; rom_ = rom;
    diag_path_ = (std::filesystem::path(system_dir).parent_path() / "retro.log").string();
    turbo_ = false; measured_fps_ = 0; fw_ = fh_ = 0; frame_.clear();
    remote_ = std::make_unique<ipc::RemoteCore>();
    diag("start (64-bit helper): core " + core_dll + ", game " + rom);
    if (!remote_->start(helper_path(), core_dll, rom, system_dir, save_dir, options_dir, firmware_dirs, err)) { diag("64-bit helper start failed: " + err); remote_.reset(); return false; }
    remote_->set_binds(binds_);
    remote_->set_volume(volume_pct_);
    remote_note_taken_ = false;
    return true;
  }

 private:
  bool start_impl(const std::string& core_dll, const std::string& rom, const std::string& system_dir, const std::string& save_dir, const std::string& options_dir,
                  const std::vector<std::string>& firmware_dirs, std::string& err) {
    stop();
    hw_requested_ = false; hw_active_ = false; hw_cb_ = {}; hw_ready_ = false; ext_.reset(); neg_ptr_ = nullptr; quirks_ = 0; cheats_sent_ = 0;
    if (!veh_) veh_ = AddVectoredExceptionHandler(1, &Core::crash_filter);
    system_dir_ = system_dir; save_dir_ = save_dir; core_path_ = core_dll; rom_ = rom;
    opts_.clear(); descs_.clear(); overrides_.clear(); dirty_ = false;
    opt_path_ = options_dir + "\\" + stem_of(core_dll) + ".ini";
    diag_path_ = (std::filesystem::path(system_dir).parent_path() / "retro.log").string();
    save_hash_[0] = save_hash_[1] = 0; save_note_.clear();
    log_.clear(); shutdown_ = false; keys_ = false; fmt_ = kFmt0RGB1555; frame_.clear(); fw_ = fh_ = 0; aspect_ = 0; acc_ = 0; pad_ = 0; sram_ms_ = GetTickCount();
    {
      // nested folders (modules\furetro\retro\saves) must be created level by level - a plain CreateDirectory silently fails when "retro" does not exist yet
      std::error_code ec;
      std::filesystem::create_directories(system_dir, ec);
      if (ec) diag("could not create the system folder " + system_dir + ": " + ec.message());
      std::filesystem::create_directories(save_dir, ec);
      if (ec) diag("could not create the saves folder " + save_dir + ": " + ec.message());
      std::filesystem::create_directories(options_dir, ec);
    }
    const int staged = stage_firmware(firmware_dirs, system_dir);
    {
      auto fwd = [](std::string d) { for (auto& ch : d) if (ch == '\\') ch = '/'; while (d.size() > 3 && d.back() == '/') d.pop_back(); return d; };
      (void)fwd; system_fwd_ = system_dir; save_fwd_ = save_dir;  // Windows paths stay with backslashes, exactly as the folders were chosen
      // what the core will find where it looks for a BIOS (sizes tell a real 4 MB PS2 BIOS dump from a stray file)
      for (const char* sub : {"", "\\pcsx2\\bios", "\\bios"}) {
        std::error_code e;
        const std::filesystem::path d = std::filesystem::path(system_dir + sub);
        if (!std::filesystem::is_directory(d, e)) { if (*sub) diag(std::string("no folder ") + d.string()); continue; }
        std::string l = "files in " + d.string() + ":";
        int n = 0;
        for (const auto& it : safe_list(d, 200)) {
          if (!it.is_regular_file(e)) continue;
          if (!*sub && n >= 30) break;
          l += " " + it.path().filename().string() + " (" + std::to_string(it.file_size(e)) + ")";
          ++n;
        }
        diag(l + (n ? "" : " (none)"));
      }
    }
    diag("start: core " + core_dll + ", game " + rom + ", system folder " + system_dir + ", saves folder " + save_dir + (staged ? ", copied " + std::to_string(staged) + " firmware file(s) into the system folder" : std::string()));
    load_overrides();
    lib_ = LoadLibraryExA(core_dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!lib_) { err = "could not load the core (error " + std::to_string(GetLastError()) + "): " + core_dll + ". Cores must be 32-bit to match Furcadia."; return false; }
    auto sym = [&](const char* n) { return GetProcAddress(lib_, n); };
    fn_.init = reinterpret_cast<VoidFn>(sym("retro_init"));
    fn_.deinit = reinterpret_cast<VoidFn>(sym("retro_deinit"));
    fn_.api = reinterpret_cast<ApiFn>(sym("retro_api_version"));
    fn_.info = reinterpret_cast<InfoFn>(sym("retro_get_system_info"));
    fn_.av = reinterpret_cast<AvFn>(sym("retro_get_system_av_info"));
    fn_.reset = reinterpret_cast<VoidFn>(sym("retro_reset"));
    fn_.run = reinterpret_cast<VoidFn>(sym("retro_run"));
    fn_.load = reinterpret_cast<LoadFn>(sym("retro_load_game"));
    fn_.unload = reinterpret_cast<VoidFn>(sym("retro_unload_game"));
    fn_.ser_size = reinterpret_cast<SizeFn>(sym("retro_serialize_size"));
    fn_.ser = reinterpret_cast<SerFn>(sym("retro_serialize"));
    fn_.unser = reinterpret_cast<UnserFn>(sym("retro_unserialize"));
    fn_.cheat_reset = reinterpret_cast<VoidFn>(sym("retro_cheat_reset"));
    fn_.cheat_set = reinterpret_cast<CheatFn>(sym("retro_cheat_set"));
    fn_.mem_data = reinterpret_cast<MemDataFn>(sym("retro_get_memory_data"));
    fn_.mem_size = reinterpret_cast<MemSizeFn>(sym("retro_get_memory_size"));
    auto set_env = reinterpret_cast<void(__cdecl*)(EnvFn)>(sym("retro_set_environment"));
    auto set_video = reinterpret_cast<void(__cdecl*)(VideoFn)>(sym("retro_set_video_refresh"));
    auto set_audio = reinterpret_cast<void(__cdecl*)(AudioFn)>(sym("retro_set_audio_sample"));
    auto set_batch = reinterpret_cast<void(__cdecl*)(BatchFn)>(sym("retro_set_audio_sample_batch"));
    auto set_poll = reinterpret_cast<void(__cdecl*)(PollFn)>(sym("retro_set_input_poll"));
    auto set_state = reinterpret_cast<void(__cdecl*)(StateFn)>(sym("retro_set_input_state"));
    if (!fn_.init || !fn_.deinit || !fn_.api || !fn_.info || !fn_.av || !fn_.run || !fn_.load || !fn_.unload || !set_env || !set_video || !set_audio || !set_batch || !set_poll || !set_state) {
      err = "that file is not a libretro core (a retro_* function is missing)";
      unload_lib();
      return false;
    }
    if (fn_.api() != 1) { err = "the core uses an unsupported libretro API version"; unload_lib(); return false; }
    g_ = this;
    set_env(&env_cb);
    set_video(&video_cb);
    set_audio(&audio_cb);
    set_batch(&batch_cb);
    set_poll(&poll_cb);
    set_state(&state_cb);
    fn_.init();
    inited_ = true;
    SystemInfo si{};
    fn_.info(&si);
    name_ = si.library_name ? si.library_name : "core";
    GameInfo gi{};
    gi.path = rom.c_str();
    std::vector<char> data;
    if (!si.need_fullpath) {
      std::ifstream f(rom, std::ios::binary);
      if (!f) { err = "could not read " + rom; shutdown_core(); return false; }
      data.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
      gi.data = data.data();
      gi.size = data.size();
    }
    if (!fn_.load(&gi)) {
      err = name_ + " would not load this game." + (log_.empty() ? std::string(" (If it is a console with a BIOS, the firmware file must be in the system folder: " + system_dir + ")") : " (" + tail(log_) + ")") + (lower(log_).find("bios") != std::string::npos ? bios_hint() : std::string());
      diag("load failed: " + err);
      shutdown_core();
      return false;
    }
    loaded_ = true;
    SystemAvInfo av{};
    fn_.av(&av);
    if (hw_active_ && ext_) {
      const int mw = static_cast<int>(std::max(av.geometry.max_width, av.geometry.base_width)), mh = static_cast<int>(std::max(av.geometry.max_height, av.geometry.base_height));
      if (neg_ptr_) ext_->negotiate_ptr(neg_ptr_);
      std::string e2;
      if (!ext_->setup(mw, mh, e2)) {
        err = std::string("the ") + ext_->name() + " renderer could not be set up: " + e2;
        diag(err);
        hw_setup_failed_ = true;
        shutdown_core();
        ext_.reset();
        hw_active_ = false;
        return false;
      }
      hw_ready_ = true;
      g_ = this;
      phase("context_reset");
      if (hw_cb_.context_reset) hw_cb_.context_reset();
      phase("");
      diag(std::string(ext_->name()) + " renderer ready for " + name_ + " (" + std::to_string(mw) + "x" + std::to_string(mh) + ")");
    } else if (hw_active_) {
      const int mw = static_cast<int>(std::max(av.geometry.max_width, av.geometry.base_width)), mh = static_cast<int>(std::max(av.geometry.max_height, av.geometry.base_height));
      hw_.make_current();
      if (!hw_.make_target(std::max(mw, 64), std::max(mh, 64), hw_cb_.depth, hw_cb_.stencil)) {
        err = "the OpenGL renderer could not be set up: " + hw_.error();
        diag(err);
        shutdown_core();
        return false;
      }
      hw_ready_ = true;
      g_ = this;
      phase("context_reset");
      if (hw_cb_.context_reset) hw_cb_.context_reset();
      phase("");
      diag("OpenGL renderer ready for " + name_ + " (" + std::to_string(mw) + "x" + std::to_string(mh) + ")");
    }
    fps_ = av.timing.fps > 10 && av.timing.fps < 250 ? av.timing.fps : 60.0;
    aspect_ = av.geometry.aspect_ratio;
    audio_.open(static_cast<int>(av.timing.sample_rate > 8000 ? av.timing.sample_rate : 44100));
    load_saves();
    diag(name_ + " loaded the game. Save RAM " + std::to_string(region_size(0)) + " bytes, RTC " + std::to_string(region_size(1)) + " bytes, state size " + std::to_string(fn_.ser_size ? fn_.ser_size() : 0) + " bytes, " + std::to_string(opts_.size()) + " core option(s)");
    return true;
  }


 public:
  void stop() {
    if (remote_) { remote_->shutdown(); remote_.reset(); return; }
    if (veh_) { RemoveVectoredExceptionHandler(veh_); veh_ = nullptr; }
    if (lib_) {
      if (loaded_) flush_saves(false, nullptr);
      if (hw_active_ && hw_cb_.context_destroy) { if (!ext_) hw_.make_current(); hw_cb_.context_destroy(); }
      shutdown_core();
    }
    audio_.close();
    if (hw_active_ && ext_) { ext_.reset(); hw_active_ = false; hw_ready_ = false; }
    else if (hw_active_) { hw_.make_current(); hw_.destroy(); hw_active_ = false; hw_ready_ = false; }
    g_ = g_ == this ? nullptr : g_;
  }

  /// Advances the emulation by `dt_ms` of wall time. `keys` lets the keyboard and gamepad reach the core.
  void tick(int dt_ms, bool keys, bool muted) {
    if (remote_) { remote_->tick(dt_ms, keys, muted); turbo_ = remote_->turbo(); measured_fps_ = remote_->fps(); return; }
    if (!running()) return;
    g_ = this;
    keys_ = keys;
    muted_ = muted;
    audio_.pause(false);
    acc_ += dt_ms;
    const double period = 1000.0 / fps_;
    turbo_ = keys && turbo_pressed();
    const int cap = turbo_ ? kTurboFactor : 4;
    int n = 0;
    if (turbo_) { acc_ += dt_ms * (kTurboFactor - 1); }  // run kTurboFactor times faster than real time
    while (acc_ >= period && n < cap) { if (hw_ready_) { if (ext_) ext_->begin_frame(); else hw_.begin_frame(); } fn_.run(); acc_ -= period; ++n; }
    if (acc_ > period * cap) acc_ = 0;
    count_frames(n);
    audio_.pump();
    if (GetTickCount() - sram_ms_ > 15000) { sram_ms_ = GetTickCount(); flush_saves(false, nullptr); }
  }
  void set_volume(int percent) { volume_pct_ = percent; if (remote_) remote_->set_volume(percent); else audio_.set_volume(percent); }
  void halt() { if (remote_) { remote_->halt(); return; } keys_ = false; pad_ = 0; audio_.pause(true); if (loaded_) flush_saves(false, nullptr); }  // pausing writes the save to disk
  void reset() { if (remote_) { remote_->reset(); return; } if (running() && fn_.reset) { g_ = this; fn_.reset(); } }

  /// Draws the latest picture (aspect kept, centred). False until the first frame exists.
  bool draw(HDC dc, const RECT& into) {
    if (remote_) {
      if (!remote_->running()) return false;
      remote_->frame(frame_, fw_, fh_, aspect_);  // if the helper is mid-write this time, the previous picture is drawn again (never the 'no game' message)
    }
    if (!running() || fw_ <= 0 || fh_ <= 0 || frame_.size() < static_cast<std::size_t>(fw_) * static_cast<std::size_t>(fh_)) return false;
    const int aw = into.right - into.left, ah = into.bottom - into.top;
    int dw = 0, dh = 0;
    fit(aw, ah, fw_, fh_, aspect_, dw, dh);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = fw_;
    bi.bmiHeader.biHeight = -fh_;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, into.left + (aw - dw) / 2, into.top + (ah - dh) / 2, dw, dh, 0, 0, fw_, fh_, frame_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    return true;
  }

  // ---- core options, button names, controls, diagnostics ----
  [[nodiscard]] const std::vector<Option>& options() const { return remote_ ? remote_->options() : opts_; }
  [[nodiscard]] std::string button_label(unsigned id) const {
    if (remote_) return remote_->label(id);
    const auto it = descs_.find(std::to_string(id));
    return it == descs_.end() ? std::string() : it->second;
  }
  void set_binds(const Binds& b) { binds_ = b; if (remote_) remote_->set_binds(b); }
  [[nodiscard]] bool turbo() const { return turbo_; }
  /// Emulated frames per second over the last half second.
  [[nodiscard]] double measured_fps() const { return measured_fps_; }
  [[nodiscard]] const std::string& core_file() const { return core_path_; }
  [[nodiscard]] const std::string& save_dir() const { return save_dir_; }
  /// Changes a core option (and remembers it for this core). False if the option or value does not exist.
  bool set_option(const std::string& key, const std::string& value, bool persist = true) {
    if (remote_) return remote_->set_option(key, value, persist);
    for (auto& o : opts_) {
      if (o.key != key) continue;
      if (!o.has_value(value)) return false;
      o.cur = value;
      dirty_ = true;
      if (value == o.def) overrides_.erase(key); else overrides_[key] = value;
      if (persist) save_overrides();
      return true;
    }
    return false;
  }
  void reset_options() {
    if (remote_) { remote_->reset_options(); return; }
    for (auto& o : opts_) o.cur = o.def;
    overrides_.clear();
    dirty_ = true;
    save_overrides();
  }
  /// Writes the save memory now (even if unchanged) and says what happened.
  std::string save_now() {
    if (!running()) return "no game is running";
    if (remote_) return remote_->text_call(ipc::kSaveNow, std::string(), 20000, "the helper did not answer");
    std::string r;
    flush_saves(true, &r);
    return r;
  }
  /// Save files that exist for the current game, one line each (to check that saves really reach the disk).
  [[nodiscard]] std::string save_listing() const {
    std::string out;
    for (const char* e : {".srm", ".rtc", ".state"}) {
      const std::string p = save_name(save_dir_, rom_, e);
      WIN32_FILE_ATTRIBUTE_DATA fa{};
      if (GetFileAttributesExA(p.c_str(), GetFileExInfoStandard, &fa)) {
        SYSTEMTIME st{};
        FileTimeToLocalFileTime(&fa.ftLastWriteTime, &fa.ftLastWriteTime);
        FileTimeToSystemTime(&fa.ftLastWriteTime, &st);
        char b[160];
        snprintf(b, sizeof b, "  %s - %lu bytes, %04d-%02d-%02d %02d:%02d\n", file_name_of(p).c_str(), static_cast<unsigned long>(fa.nFileSizeLow), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
        out += b;
      }
    }
    return out.empty() ? "  (no save files for this game yet)\n" : out;
  }
  /// Appends a line to retro.log (beside the saves folder) - what the core was given and what it wrote.
  void diag(const std::string& line) const {
    if (diag_path_.empty()) return;
    std::error_code ec;
    if (std::filesystem::exists(diag_path_, ec) && std::filesystem::file_size(diag_path_, ec) > 262144) std::filesystem::remove(diag_path_, ec);
    std::ofstream f(diag_path_, std::ios::app);
    if (!f) return;
    const std::time_t t = std::time(nullptr);
    char ts[32] = {};
    std::strftime(ts, sizeof ts, "%H:%M:%S ", std::localtime(&t));
    f << ts << line << "\n";
  }

  /// Save states: F5 writes, F8 reads, one slot per game.
  /// Hands the switched-on cheat codes (code, enabled) to the core; they replace any it had. Cheats that are off are never sent (some cores choke on codes
  /// they cannot parse, and nothing needs to be sent for a code that is not in use). False if the core has no cheat support.
  bool set_cheats(const std::vector<std::pair<std::string, bool>>& v) {
    if (remote_) return remote_->set_cheats(v);
    if (!running() || !fn_.cheat_set) return false;
    std::vector<const std::string*> on;
    for (const auto& c : v) if (c.second && !c.first.empty()) on.push_back(&c.first);
    if (on.empty() && cheats_sent_ == 0) return true;  // nothing was given to the core, so there is nothing to take back
    g_ = this;
    phase("retro_cheat_reset");
    if (fn_.cheat_reset) fn_.cheat_reset();
    unsigned i = 0;
    for (const std::string* code : on) {
      diag("cheat " + std::to_string(i) + ": " + *code);  // if a core crashes on a code, this is the last line in the log
      phase("retro_cheat_set");
      fn_.cheat_set(i++, true, code->c_str());
    }
    phase("");
    cheats_sent_ = static_cast<int>(on.size());
    diag("cheats: " + std::to_string(on.size()) + " code(s) switched on in the core");
    return true;
  }
  // States are written with a small header (core, size, checksum) so a file that is damaged or belongs to another core is refused with a clear
  // message instead of being handed to the core. The core's own serialize/unserialize run on a thread with a large stack, and a vectored
  // exception handler writes any crash (address, module, which call) to retro.log.
  std::string save_state() {
    if (remote_) return remote_->text_call(ipc::kSaveState, std::string(), 60000, "the helper did not answer while saving the state");
    if (!running() || !fn_.ser_size || !fn_.ser) return "this core cannot save states";
    g_ = this;
    std::string msg;
    std::vector<char> payload;
    bool ok = false;
    state_call([&] {
      phase("retro_serialize_size");
      const std::size_t n = fn_.ser_size();
      diag("save state: the core reports a state size of " + std::to_string(n) + " bytes");
      if (!n || n > (512u << 20)) { msg = "this core cannot save states (it reports a state size of " + std::to_string(n) + ")"; return; }
      constexpr std::size_t kSlack = 1u << 20;  // a core that writes more than it announced lands here instead of on the heap
      std::vector<unsigned char> b(n + kSlack, 0xA5);
      phase("retro_serialize");
      const bool r = fn_.ser(b.data(), n);
      phase("");
      if (!r) { msg = "the core refused to save a state"; return; }
      std::size_t used = n;
      while (used < b.size() && b[used] != 0xA5) ++used;  // bytes written past the announced size
      if (used > n) { std::size_t e = b.size(); while (e > n && b[e - 1] == 0xA5) --e; used = e; diag("save state: the core wrote " + std::to_string(used - n) + " bytes past its announced size"); }
      payload.assign(reinterpret_cast<const char*>(b.data()), reinterpret_cast<const char*>(b.data()) + used);
      ok = true;
    });
    if (!ok) { diag("save state failed: " + msg); return msg; }
    const std::string path = save_name(save_dir_, rom_, ".state");
    const std::string file = state_wrap(payload, name_);
    std::uint64_t h = 0;
    std::string err;
    if (save_region(path, file.data(), file.size(), h, err, true) < 0) { diag("save state failed: " + err); return "could not write the state: " + err; }
    diag("wrote " + path + " (" + std::to_string(file.size()) + " bytes)");
    return "State saved (" + std::to_string(payload.size() / 1024) + " KB) to " + path;
  }
  std::string load_state() {
    if (remote_) return remote_->text_call(ipc::kLoadState, std::string(), 60000, "the helper did not answer while loading the state");
    if (!running() || !fn_.unser) return "this core cannot load states";
    const std::string path = save_name(save_dir_, rom_, ".state");
    std::ifstream f(path, std::ios::binary);
    if (!f) return "no saved state for this game yet (F5 saves one): " + path;
    const std::string file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::string payload, why;
    if (!state_unwrap(file, name_, payload, why)) { diag("load state refused: " + why + " (" + path + ")"); return "that state file cannot be used: " + why + ". Save a new one with F5."; }
    g_ = this;
    bool ok = false;
    state_call([&] {
      phase("retro_unserialize");
      ok = fn_.unser(payload.data(), payload.size());
      phase("");
    });
    diag(std::string("load state: ") + (ok ? "ok" : "the core refused it") + ", " + std::to_string(payload.size()) + " bytes");
    return ok ? "State loaded." : "the core refused that state";
  }

 private:
  using VoidFn = void(__cdecl*)();
  using ApiFn = unsigned(__cdecl*)();
  using InfoFn = void(__cdecl*)(SystemInfo*);
  using AvFn = void(__cdecl*)(SystemAvInfo*);
  using LoadFn = bool(__cdecl*)(const GameInfo*);
  using SizeFn = std::size_t(__cdecl*)();
  using SerFn = bool(__cdecl*)(void*, std::size_t);
  using UnserFn = bool(__cdecl*)(const void*, std::size_t);
  using CheatFn = void(__cdecl*)(unsigned, bool, const char*);
  using MemDataFn = void*(__cdecl*)(unsigned);
  using MemSizeFn = std::size_t(__cdecl*)(unsigned);
  using EnvFn = bool(__cdecl*)(unsigned, void*);
  using VideoFn = void(__cdecl*)(const void*, unsigned, unsigned, std::size_t);
  using AudioFn = void(__cdecl*)(std::int16_t, std::int16_t);
  using BatchFn = std::size_t(__cdecl*)(const std::int16_t*, std::size_t);
  using PollFn = void(__cdecl*)();
  using StateFn = std::int16_t(__cdecl*)(unsigned, unsigned, unsigned, unsigned);
  struct Fns { VoidFn init = nullptr, deinit = nullptr, reset = nullptr, run = nullptr, unload = nullptr; ApiFn api = nullptr; InfoFn info = nullptr; AvFn av = nullptr; LoadFn load = nullptr;
               SizeFn ser_size = nullptr; SerFn ser = nullptr; UnserFn unser = nullptr; MemDataFn mem_data = nullptr; MemSizeFn mem_size = nullptr; VoidFn cheat_reset = nullptr; CheatFn cheat_set = nullptr; };

  void phase(const char* what) { phase_ = what; }
  /// Save-state calls: normally on a big-stack thread, but a core with a hardware renderer must make them on the thread that owns its OpenGL context
  /// (the helper's main thread, which is linked with a 32 MB stack), or its GPU state is lost and the picture goes black or freezes.
  template <typename F>
  void state_call(F f) {
    if (hw_active_ && ext_) {  // Direct3D / Vulkan: no thread-bound context, but keep the call on the helper's big-stack main thread
      f();
      diag(std::string("after the state call (") + ext_->name() + "): " + std::to_string(ext_->bad_reads()) + " failed read-backs so far");
    } else if (hw_active_) {
      hw_.make_current();
      f();
      hw_.make_current();
      diag("after the state call: " + hw_.last_state() + " (" + std::to_string(hw_.bad_reads()) + " failed read-backs so far)");
    } else on_big_stack(f);
  }
  /// Runs `f` on a thread with a 32 MB stack and waits for it (cores such as the PlayStation ones can need far more than the default 1 MB).
  template <typename F>
  static void on_big_stack(F f) {
    struct Box { F* f; };
    struct T { static DWORD WINAPI run(LPVOID p) { (*static_cast<Box*>(p)->f)(); return 0; } };
    Box box{&f};
    HANDLE t = CreateThread(nullptr, 32u << 20, &T::run, &box, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!t) { f(); return; }
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
  }
  /// Logs the details of a crash inside the core (which call, address, module + offset) to retro.log before Windows ends the process.
  static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep) {
    Core* c = g_;
    if (c && ep && ep->ExceptionRecord) {
      const DWORD code = ep->ExceptionRecord->ExceptionCode;
      if (code == 0xC0000005u || code == 0xC00000FDu || code == 0xC0000094u || code == 0xC000001Du || code == 0xC0000374u) {
        void* addr = ep->ExceptionRecord->ExceptionAddress;
        HMODULE m = nullptr;
        char mod[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(addr), &m) && m) GetModuleFileNameA(m, mod, MAX_PATH);
        char buf[600];
        std::snprintf(buf, sizeof buf, "CRASH code 0x%08lX at %p (%s + 0x%lX) during \"%s\"%s", static_cast<unsigned long>(code), addr, mod,
                      static_cast<unsigned long>(reinterpret_cast<std::uintptr_t>(addr) - reinterpret_cast<std::uintptr_t>(m)), c->phase_ ? c->phase_ : "run",
                      code == 0xC00000FDu ? " (stack overflow)" : "");
        c->diag(buf);
      }
    }
    return EXCEPTION_CONTINUE_SEARCH;
  }
  // ---- option tables the core hands over (copied: the core may free them) ----
  const Option* find_option(const std::string& key) const {
    for (const auto& o : opts_) if (o.key == key) return &o;
    return nullptr;
  }
  void add_option(Option o) {
    if (o.key.empty() || o.values.empty()) return;
    if (o.labels.size() < o.values.size()) o.labels.resize(o.values.size());
    for (std::size_t i = 0; i < o.values.size(); ++i) if (o.labels[i].empty()) o.labels[i] = o.values[i];
    if (o.def.empty() || !o.has_value(o.def)) o.def = o.values[0];
    o.cur = o.def;
    const auto ov = overrides_.find(o.key);
    if (ov != overrides_.end() && o.has_value(ov->second)) o.cur = ov->second;
    for (auto& e : opts_) if (e.key == o.key) { e = std::move(o); dirty_ = true; return; }
    opts_.push_back(std::move(o));
    dirty_ = true;
  }
  void define_v0(const Variable* v) {
    for (; v && v->key; ++v) {
      Option o;
      if (v->value && parse_variable(v->key, v->value, o)) add_option(std::move(o));
    }
  }
  void define_v1(const OptionDef* d) {
    for (; d && d->key; ++d) {
      Option o;
      o.key = d->key;
      o.desc = d->desc ? d->desc : d->key;
      o.info = d->info ? d->info : "";
      for (const auto& v : d->values) {
        if (!v.value) break;
        o.values.push_back(v.value);
        o.labels.push_back(v.label ? v.label : v.value);
      }
      if (d->default_value) o.def = d->default_value;
      add_option(std::move(o));
    }
  }
  void define_v2(const OptionsV2* t) {
    if (!t) return;
    std::map<std::string, std::string> cats;
    for (const OptionCategoryV2* c = t->categories; c && c->key; ++c) cats[c->key] = c->desc ? c->desc : c->key;
    for (const OptionDefV2* d = t->definitions; d && d->key; ++d) {
      Option o;
      o.key = d->key;
      o.desc = d->desc ? d->desc : d->key;
      o.info = d->info ? d->info : "";
      if (d->category_key && cats.count(d->category_key)) o.category = cats[d->category_key];
      for (const auto& v : d->values) {
        if (!v.value) break;
        o.values.push_back(v.value);
        o.labels.push_back(v.label ? v.label : v.value);
      }
      if (d->default_value) o.def = d->default_value;
      add_option(std::move(o));
    }
  }
  void load_overrides() {
    overrides_.clear();
    std::ifstream f(opt_path_, std::ios::binary);
    if (!f) return;
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    for (auto& kv : options_parse(text)) overrides_[kv.first] = kv.second;
  }
  void save_overrides() {
    std::vector<std::pair<std::string, std::string>> v(overrides_.begin(), overrides_.end());
    const std::string text = options_serialize(v);
    std::uint64_t h = 0;
    std::string err;
    if (save_region(opt_path_, text.data(), text.size(), h, err, true) < 0) diag("could not save the core options: " + err);
    if (text.empty()) { std::error_code ec; std::filesystem::remove(opt_path_, ec); }
  }
  /// Why a console BIOS may not be found, from what is actually in the folders: archives the core cannot open, PlayStation 1 BIOS files (512 KB) where a PlayStation 2 one (4 MB) is needed.
  [[nodiscard]] std::string bios_hint() const {
    namespace fs = std::filesystem;
    std::string zips, small_ps1, big;
    for (const char* sub : {"\\pcsx2\\bios", "", "\\bios"}) {
      std::error_code e;
      const fs::path d = fs::path(system_dir_ + sub);
      if (!fs::is_directory(d, e)) continue;
      for (const auto& it : safe_list(d, 200)) {
        if (!it.is_regular_file(e)) continue;
        const std::string n = it.path().filename().string(), x = lower(extension_of(n));
        const auto sz = it.file_size(e);
        if (x == "zip" || x == "7z" || x == "rar") zips += (zips.empty() ? "" : ", ") + n;
        else if (sz == 524288) small_ps1 += (small_ps1.empty() ? "" : ", ") + n;
        else if (sz >= 4000000 && sz <= 4300000) big += n + " ";
      }
    }
    std::string h;
    if (!zips.empty()) h += " " + zips + " is a compressed archive - cores cannot read inside it; unzip it into the BIOS folder.";
    if (!small_ps1.empty()) h += " " + small_ps1 + " is 512 KB: that is a PlayStation 1 BIOS. PlayStation 2 cores need a PS2 BIOS dump (about 4 MB, e.g. scph39001.bin, scph70012.bin).";
    if (h.empty() && big.empty()) h = " No file of about 4 MB (the size of a PS2 BIOS dump) is in the BIOS folder.";
    return h;
  }
  static std::string tail(const std::string& s) { return s.size() > 200 ? s.substr(s.size() - 200) : s; }
  void shutdown_core() {
    if (loaded_ && fn_.unload) fn_.unload();
    loaded_ = false;
    if (inited_ && fn_.deinit) fn_.deinit();
    inited_ = false;
    unload_lib();
  }
  void unload_lib() {
    if (lib_) { FreeLibrary(lib_); lib_ = nullptr; }
    fn_ = Fns{};
  }
  [[nodiscard]] std::size_t region_size(unsigned id) const { return fn_.mem_size ? fn_.mem_size(id) : 0; }
  [[nodiscard]] static const char* region_ext(unsigned id) { return id == 0 ? ".srm" : ".rtc"; }
  void load_saves() {
    if (!fn_.mem_data || !fn_.mem_size) return;
    for (unsigned id = 0; id < 2; ++id) {
      const std::size_t n = fn_.mem_size(id);
      void* p = fn_.mem_data(id);
      if (!n || !p) continue;
      const std::string path = save_name(save_dir_, rom_, region_ext(id));
      const std::size_t got = load_region(path, p, n);
      save_hash_[id] = hash_bytes(p, n);
      diag(got ? "loaded " + std::to_string(got) + " bytes from " + path : "no save file yet at " + path);
    }
  }
  /// Writes the cores' save memory (battery RAM, memory cards, RTC) when it changed (or always, if `force`). `report` gets a one-line summary.
  int flush_saves(bool force, std::string* report) {
    int written = 0;
    std::string note;
    if (fn_.mem_data && fn_.mem_size) {
      for (unsigned id = 0; id < 2; ++id) {
        const std::size_t n = fn_.mem_size(id);
        void* p = fn_.mem_data(id);
        if (!n || !p) continue;
        const std::string path = save_name(save_dir_, rom_, region_ext(id));
        std::string err;
        const int r = save_region(path, p, n, save_hash_[id], err, force);
        if (r > 0) { ++written; note += (note.empty() ? "" : ", ") + std::string("wrote ") + path + " (" + std::to_string(n) + " bytes)"; diag("wrote " + path + " (" + std::to_string(n) + " bytes)"); }
        else if (r < 0) { note += (note.empty() ? "" : ", ") + std::string("FAILED: ") + err; diag("save failed: " + err); }
      }
    }
    if (report) {
      if (!note.empty()) *report = note;
      else if (!fn_.mem_size || (!fn_.mem_size(0) && !fn_.mem_size(1))) *report = "this core reports no save memory (it either keeps no saves, or writes its own files into " + save_dir_ + ")";
      else *report = "nothing changed since the last save";
    }
    return written;
  }

  static constexpr int kTurboFactor = 4;
  bool turbo_pressed() {
    unsigned b = 0;
    int lx = 0, ly = 0;
    if (!xi_.poll(b, lx, ly)) b = 0;
    return turbo_held(binds_, [](unsigned vk) { return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0; }, b);
  }
  void count_frames(int n) {
    const DWORD now = GetTickCount();
    if (!fps_stamp_) fps_stamp_ = now;
    fps_count_ += n;
    if (now - fps_stamp_ >= 500) { measured_fps_ = fps_count_ * 1000.0 / (now - fps_stamp_); fps_count_ = 0; fps_stamp_ = now; }
  }

  std::uint16_t pad_state() {
    std::uint16_t m = 0;
    if (!keys_) return 0;
    m = pad_from_keys(binds_, [](unsigned vk) { return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0; });
    unsigned b = 0;
    int lx = 0, ly = 0;
    if (xi_.poll(b, lx, ly)) m = static_cast<std::uint16_t>(m | pad_from_pad(binds_, b, lx, ly));
    return m;
  }

  // ---- callbacks (cores are single-instance, so a static pointer is enough) ----
  static void __cdecl log_cb(int level, const char* fmt, ...) {
    if (!g_ || !fmt) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    { std::string line = buf; while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back(); if (!line.empty()) g_->diag("core: " + line); }
    if (level < 2) return;
    g_->log_ += buf;
    if (g_->log_.size() > 4000) g_->log_.erase(0, g_->log_.size() - 2000);
  }
  static bool __cdecl env_cb(unsigned cmd, void* data) {
    Core* c = g_;
    if (!c) return false;
    switch (cmd & 0xFFFF) {
      case 3: *static_cast<bool*>(data) = true; return true;                       // GET_CAN_DUPE
      case 2: *static_cast<bool*>(data) = false; return true;                      // GET_OVERSCAN
      case 9: *static_cast<const char**>(data) = c->system_fwd_.c_str(); return true;   // GET_SYSTEM_DIRECTORY
      case 31: *static_cast<const char**>(data) = c->save_fwd_.c_str(); return true;    // GET_SAVE_DIRECTORY
      case 30: *static_cast<const char**>(data) = c->system_fwd_.c_str(); return true;  // GET_CORE_ASSETS_DIRECTORY
      case 19: *static_cast<const char**>(data) = c->core_path_.c_str(); return true;   // GET_LIBRETRO_PATH
      case 10: {                                                                    // SET_PIXEL_FORMAT
        const int f = *static_cast<const int*>(data);
        if (f < 0 || f > 2) return false;
        c->fmt_ = f;
        return true;
      }
      case 27: static_cast<LogCallback*>(data)->log = &log_cb; return true;         // GET_LOG_INTERFACE
      case 15: {                                                                    // GET_VARIABLE
        auto* v = static_cast<Variable*>(data);
        const Option* o = v->key ? c->find_option(v->key) : nullptr;
        v->value = o ? o->cur.c_str() : nullptr;
        return o != nullptr;
      }
      case 17: { *static_cast<bool*>(data) = c->dirty_; c->dirty_ = false; return true; }  // GET_VARIABLE_UPDATE
      case 16: c->define_v0(static_cast<const Variable*>(data)); return true;       // SET_VARIABLES
      case 52: *static_cast<unsigned*>(data) = 2; return true;                      // GET_CORE_OPTIONS_VERSION
      case 53: c->define_v1(static_cast<const OptionDef*>(data)); return true;      // SET_CORE_OPTIONS
      case 54: c->define_v1(*static_cast<OptionDef* const*>(data)); return true;    // SET_CORE_OPTIONS_INTL (the "us" table)
      case 67: c->define_v2(static_cast<const OptionsV2*>(data)); return true;      // SET_CORE_OPTIONS_V2
      case 68: c->define_v2(*static_cast<OptionsV2* const*>(data)); return true;    // SET_CORE_OPTIONS_V2_INTL
      case 55: {                                                                    // SET_CORE_OPTIONS_DISPLAY
        const auto* d = static_cast<const OptionDisplay*>(data);
        if (d && d->key) for (auto& o : c->opts_) if (o.key == d->key) o.visible = d->visible;
        return true;
      }
      case 70: {                                                                    // SET_VARIABLE (a core changing its own option)
        const auto* v = static_cast<const Variable*>(data);
        return v && v->key && v->value && c->set_option(v->key, v->value, false);
      }
      case 11: {                                                                    // SET_INPUT_DESCRIPTORS: what each button does in this game
        for (const auto* d = static_cast<const InputDescriptor*>(data); d && d->description; ++d)
          if (d->port == 0 && (d->device & 0xFF) == 1 && d->id < 16) c->descs_[std::to_string(d->id)] = d->description;
        return true;
      }
      case 8: case 18: case 35: case 13: case 12: case 1: case 6: return true;      // accepted and ignored
      case 32: case 37: {                                                           // SET_SYSTEM_AV_INFO / SET_GEOMETRY
        const auto* g = cmd == 37 ? static_cast<const GameGeometry*>(data) : &static_cast<const SystemAvInfo*>(data)->geometry;
        c->aspect_ = g->aspect_ratio;
        if (cmd == 32) { const double f = static_cast<const SystemAvInfo*>(data)->timing.fps; if (f > 10 && f < 250) c->fps_ = f; }
        return true;
      }
      case 14: return c->hw_render(static_cast<HwRenderCallback*>(data));            // SET_HW_RENDER
      case 41:                                                                      // GET_HW_RENDER_INTERFACE
        if (!c->ext_ || !data) return false;
        *static_cast<void**>(data) = c->ext_->iface();
        return true;
      case 43: {                                                                    // SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE
        if (!c->allow_hw_ || !data) return false;
        c->neg_ptr_ = data;
        if (c->ext_) c->apply_negotiation();
        return true;
      }
      case 73: {                                                                    // GET_..._NEGOTIATION_INTERFACE_SUPPORT: type, then the version we support
        if (!c->allow_hw_ || !data) return false;
        auto* q = static_cast<unsigned*>(data);
        q[1] = q[0] == 0 ? 2u : (q[0] == 1 || q[0] == 2) ? 1u : 0u;  // 0 Vulkan, 1 Direct3D 12, 2 Direct3D 11
        return true;
      }
      case 56: if (!c->allow_hw_) return false; *static_cast<unsigned*>(data) = 1; return true;  // GET_PREFERRED_HW_RENDER: plain OpenGL
      case 33: return false;                                                         // SET_HW_SHARED_CONTEXT: not supported
      case 44: c->quirks_ = data ? *static_cast<const std::uint64_t*>(data) : 0; return true;  // SET_SERIALIZATION_QUIRKS
      case 7: c->shutdown_ = true; return true;                                     // SHUTDOWN
      default: return false;                                                        // hardware rendering and anything newer: not supported
    }
  }
  /// SET_HW_RENDER: accepted for OpenGL / OpenGL core when allowed (the helper), refused otherwise.
  bool hw_render(HwRenderCallback* cb) {
    hw_requested_ = true;
    if (!cb) return false;
    const bool gl_type = cb->context_type == 1 || cb->context_type == 3;
#ifdef FURETRO_HAVE_D3D
    if (allow_hw_ && (cb->context_type == 6 || cb->context_type == 7 || cb->context_type == 9)) {  // Vulkan, Direct3D 11, Direct3D 12
      std::string e;
      ext_ = cb->context_type == 7 ? d3dx::make_d3d11(e) : cb->context_type == 9 ? d3dx::make_d3d12(e) : vkx::make_vulkan(e);
      if (!ext_) { diag(std::string("core requested ") + (cb->context_type == 7 ? "Direct3D 11" : cb->context_type == 9 ? "Direct3D 12" : "Vulkan") + ": " + e + " - refused"); return false; }
      hw_cb_ = *cb;
      hw_active_ = true;
      if (neg_ptr_) apply_negotiation();
      diag(std::string("core requested ") + ext_->name() + ": accepted");
      return true;
    }
#endif
    if (!allow_hw_ || !gl_type) {
      diag(std::string("core requested a hardware renderer (type ") + std::to_string(cb->context_type) + "); " + (allow_hw_ ? "this type is not supported - refused" : "refused (software only)"));
      return false;
    }
    if (!hw_.create_context(cb->context_type == 3, cb->version_major, cb->version_minor)) { diag("OpenGL context failed: " + hw_.error()); return false; }
    cb->get_current_framebuffer = &hw_fbo_cb;
    cb->get_proc_address = &hw_proc_cb;
    hw_cb_ = *cb;
    hw_active_ = true;
    diag("core requested OpenGL (type " + std::to_string(cb->context_type) + ", version " + std::to_string(cb->version_major) + "." + std::to_string(cb->version_minor) + "): accepted");
    return true;
  }
  /// The core's negotiation struct arrived (before or after SET_HW_RENDER): tell the Direct3D / Vulkan backend. Layout: type, version, then (Direct3D) the highest interface version the core can use.
  void apply_negotiation() {
    if (!ext_ || !neg_ptr_) return;
    ext_->negotiate_ptr(neg_ptr_);
    const auto* q = static_cast<const unsigned*>(neg_ptr_);
    if (q[0] == 1 || q[0] == 2) ext_->negotiate(q[2]);
  }
  static std::uintptr_t __cdecl hw_fbo_cb() { return g_ ? g_->hw_.fbo() : 0; }
  static void* __cdecl hw_proc_cb(const char* n) { return HwGl::proc(n); }
  static void diag_hw(Core* c) { c->diag("core requested a hardware (OpenGL/Vulkan) renderer; refused"); }
  static void __cdecl video_cb(const void* data, unsigned w, unsigned h, std::size_t pitch) {
    Core* c = g_;
    if (c && c->hw_ready_ && c->ext_ && data == reinterpret_cast<const void*>(static_cast<INT_PTR>(-1))) {  // Direct3D / Vulkan: copy the frame out of the GPU
      if (c->ext_->read_frame(static_cast<int>(w), static_cast<int>(h), c->frame_)) { c->fw_ = static_cast<int>(w); c->fh_ = static_cast<int>(h); ++c->frame_serial_; }
      else if (c->ext_->bad_reads() <= 5) c->diag(std::string(c->ext_->name()) + " read-back failed: " + c->ext_->last_error());
      return;
    }
    if (c && c->hw_ready_ && data == reinterpret_cast<const void*>(static_cast<INT_PTR>(-1))) {  // -1 = "the frame is in the GPU": read it back
      if (static_cast<int>(w) > c->hw_.width() || static_cast<int>(h) > c->hw_.height()) {  // the core grew its picture (a restored state can do that): make room
        const int nw = std::max<int>(c->hw_.width(), static_cast<int>(w)), nh = std::max<int>(c->hw_.height(), static_cast<int>(h));
        c->diag("the core's picture grew to " + std::to_string(nw) + "x" + std::to_string(nh) + ": enlarging the render target");
        if (!c->hw_.make_target(nw, nh, c->hw_cb_.depth, c->hw_cb_.stencil)) c->diag("could not enlarge the render target: " + c->hw_.error());
        return;
      }
      if (c->hw_.read_frame(static_cast<int>(w), static_cast<int>(h), c->hw_cb_.bottom_left_origin, c->frame_)) { c->fw_ = static_cast<int>(w); c->fh_ = static_cast<int>(h); ++c->frame_serial_; }
      return;
    }
    if (!c || !data || data == reinterpret_cast<const void*>(static_cast<INT_PTR>(-1))) return;
    if (convert_frame(data, c->fmt_, static_cast<int>(w), static_cast<int>(h), pitch, c->frame_)) { c->fw_ = static_cast<int>(w); c->fh_ = static_cast<int>(h); ++c->frame_serial_; }
  }
  static void __cdecl audio_cb(std::int16_t l, std::int16_t r) {
    if (!g_ || (g_->muted_ || g_->turbo_)) return;
    const std::int16_t s[2] = {l, r};
    g_->audio_.push(s, 1);
  }
  static std::size_t __cdecl batch_cb(const std::int16_t* d, std::size_t frames) {
    if (g_ && !g_->muted_ && !g_->turbo_) g_->audio_.push(d, frames);
    return frames;
  }
  static void __cdecl poll_cb() { if (g_) g_->pad_ = g_->pad_state(); }
  static std::int16_t __cdecl state_cb(unsigned port, unsigned device, unsigned, unsigned id) {
    if (!g_ || port != 0 || (device & 0xFF) != 1) return 0;  // RETRO_DEVICE_JOYPAD, player 1
    if (id == 256) return static_cast<std::int16_t>(g_->pad_);  // RETRO_DEVICE_ID_JOYPAD_MASK
    return id < 16 ? static_cast<std::int16_t>((g_->pad_ >> id) & 1) : 0;
  }

  inline static Core* g_ = nullptr;
  HMODULE lib_ = nullptr;
  Fns fn_;
  bool loaded_ = false, inited_ = false, shutdown_ = false, keys_ = false, muted_ = false;
  std::string name_, system_dir_, save_dir_, core_path_, rom_, log_;
  int fmt_ = kFmt0RGB1555, fw_ = 0, fh_ = 0;
  double aspect_ = 0, fps_ = 60.0, acc_ = 0;
  std::vector<std::uint32_t> frame_;
  std::uint16_t pad_ = 0;
  DWORD sram_ms_ = 0;
  AudioOut audio_;
  XInputPad xi_;
  Binds binds_ = default_binding();
  bool turbo_ = false;
  std::unique_ptr<ipc::RemoteCore> remote_;
  int volume_pct_ = 100;
  bool remote_note_taken_ = false;
  bool allow_hw_ = false, hw_active_ = false, hw_ready_ = false;
  HwGl hw_;
  std::unique_ptr<HwBackend> ext_;  // Direct3D 11/12 or Vulkan renderer (64-bit helper); null for OpenGL and software
  const void* neg_ptr_ = nullptr;   // the core's SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE struct
  bool hw_setup_failed_ = false;
  std::string system_fwd_, save_fwd_;  // the system / saves folders written with forward slashes, as handed to cores
  HwRenderCallback hw_cb_{};
  unsigned long frame_serial_ = 0;
  double measured_fps_ = 0;
  int fps_count_ = 0;
  DWORD fps_stamp_ = 0;
  std::vector<Option> opts_;
  std::map<std::string, std::string> overrides_, descs_;
  std::string opt_path_, diag_path_, save_note_;
  std::uint64_t save_hash_[2] = {0, 0};
  int cheats_sent_ = 0;
  bool dirty_ = false, hw_requested_ = false;
  const char* phase_ = nullptr;
  void* veh_ = nullptr;
  std::uint64_t quirks_ = 0;
  std::string note_;
};

}  // namespace mapview::retro
