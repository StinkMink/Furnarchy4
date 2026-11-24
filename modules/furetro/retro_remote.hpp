#pragma once
// Running 64-bit libretro cores: Furcadia is a 32-bit program and cannot load a 64-bit DLL, so such cores run in a small hidden helper program
// (furetro-helper64.exe: no window, no console). This file holds the message format both sides share and the module's side of the conversation.
//
//   module -> helper : messages on a pipe   [u32 length][u8 type][payload]   (TICK/HALT/... need no answer; the rest are answered by one reply message)
//   helper -> module : replies on a second pipe, and the picture + a few numbers in a shared memory block
//
// The helper does nothing on its own: it runs the emulation only when it is told to (TICK), exactly as the in-process host does, so pausing is just "stop
// sending TICK". If the helper dies (a crashing core takes only the helper with it) or the module dies (the pipe closes), the other side notices and ends.
#include <windows.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#include "retro_logic.hpp"

namespace mapview::retro::ipc {

enum Msg : unsigned char {
  kStart = 1, kStop, kTick, kHalt, kReset, kVolume, kBinds, kSetOption, kResetOptions, kSaveNow, kListing, kCheats, kSaveState, kLoadState, kReply = 100
};

constexpr int kMaxW = 3200, kMaxH = 2400;
struct Shm {
  volatile LONG serial;      // odd while the helper is writing a picture
  LONG w, h;
  double aspect;
  volatile LONG ticks_done;  // TICK messages the helper has finished
  volatile LONG turbo;
  volatile LONG running;     // a game is loaded
  volatile LONG shutdown;    // the core asked to shut down
  LONG hw;                   // the picture comes from an OpenGL renderer
  double fps;                // measured emulated frames per second
  std::uint32_t pixels[1];
};
constexpr std::size_t shm_bytes() { return sizeof(Shm) + static_cast<std::size_t>(kMaxW) * kMaxH * 4; }

struct Wr {
  std::string b;
  Wr& u8(unsigned v) { b.push_back(static_cast<char>(v)); return *this; }
  Wr& i32(std::int32_t v) { b.append(reinterpret_cast<const char*>(&v), 4); return *this; }
  Wr& str(const std::string& s) { i32(static_cast<std::int32_t>(s.size())); b += s; return *this; }
};
struct Rd {
  const std::string& b;
  std::size_t p = 0;
  bool bad = false;
  explicit Rd(const std::string& s) : b(s) {}
  unsigned u8() { if (p + 1 > b.size()) { bad = true; return 0; } return static_cast<unsigned char>(b[p++]); }
  std::int32_t i32() { if (p + 4 > b.size()) { bad = true; return 0; } std::int32_t v; std::memcpy(&v, b.data() + p, 4); p += 4; return v; }
  std::string str() {
    const std::int32_t n = i32();
    if (bad || n < 0 || p + static_cast<std::size_t>(n) > b.size()) { bad = true; return {}; }
    std::string s = b.substr(p, static_cast<std::size_t>(n));
    p += static_cast<std::size_t>(n);
    return s;
  }
};

inline bool write_all(HANDLE h, const void* d, std::size_t n) {
  const char* p = static_cast<const char*>(d);
  while (n) {
    DWORD w = 0;
    if (!WriteFile(h, p, static_cast<DWORD>(n > (1u << 20) ? (1u << 20) : n), &w, nullptr) || !w) return false;
    p += w; n -= w;
  }
  return true;
}
inline bool read_all(HANDLE h, void* d, std::size_t n) {
  char* p = static_cast<char*>(d);
  while (n) {
    DWORD r = 0;
    if (!ReadFile(h, p, static_cast<DWORD>(n > (1u << 20) ? (1u << 20) : n), &r, nullptr) || !r) return false;
    p += r; n -= r;
  }
  return true;
}
inline bool send_msg(HANDLE h, unsigned type, const std::string& payload) {
  std::string m;
  const std::uint32_t len = static_cast<std::uint32_t>(payload.size() + 1);
  m.append(reinterpret_cast<const char*>(&len), 4);
  m.push_back(static_cast<char>(type));
  m += payload;
  return write_all(h, m.data(), m.size());
}
/// Blocking read of one message (the helper uses this: it has nothing else to do while it waits).
inline bool recv_msg(HANDLE h, unsigned& type, std::string& payload) {
  std::uint32_t len = 0;
  if (!read_all(h, &len, 4) || len < 1 || len > (256u << 20)) return false;
  std::string buf(len, '\0');
  if (!read_all(h, buf.data(), len)) return false;
  type = static_cast<unsigned char>(buf[0]);
  payload.assign(buf, 1, std::string::npos);
  return true;
}

inline void put_options(Wr& w, const std::vector<Option>& opts, const std::vector<std::string>& labels16) {
  w.i32(static_cast<std::int32_t>(opts.size()));
  for (const auto& o : opts) {
    w.str(o.key).str(o.desc).str(o.info).str(o.category).str(o.def).str(o.cur).u8(o.visible ? 1 : 0);
    w.i32(static_cast<std::int32_t>(o.values.size()));
    for (std::size_t i = 0; i < o.values.size(); ++i) w.str(o.values[i]).str(i < o.labels.size() ? o.labels[i] : std::string());
  }
  w.i32(static_cast<std::int32_t>(labels16.size()));
  for (const auto& l : labels16) w.str(l);
}
inline bool get_options(Rd& r, std::vector<Option>& opts, std::vector<std::string>& labels16) {
  opts.clear(); labels16.clear();
  const int n = r.i32();
  if (r.bad || n < 0 || n > 20000) return false;
  for (int i = 0; i < n; ++i) {
    Option o;
    o.key = r.str(); o.desc = r.str(); o.info = r.str(); o.category = r.str(); o.def = r.str(); o.cur = r.str(); o.visible = r.u8() != 0;
    const int nv = r.i32();
    if (r.bad || nv < 0 || nv > 4096) return false;
    for (int k = 0; k < nv; ++k) { o.values.push_back(r.str()); o.labels.push_back(r.str()); }
    opts.push_back(std::move(o));
  }
  const int nl = r.i32();
  if (r.bad || nl < 0 || nl > 64) return false;
  for (int i = 0; i < nl; ++i) labels16.push_back(r.str());
  return !r.bad;
}

/// Result of asking the helper about a core file (name, version, file types).
struct ProbeResult { bool ok = false; std::string error, name, version, exts; bool need_fullpath = false, block_extract = false; };

/// Starts the helper hidden, runs `--probe <dll> <result file>` and reads the answer back. Used by the picker to list 64-bit cores.
inline ProbeResult probe_with_helper(const std::string& helper, const std::string& dll) {
  ProbeResult pr;
  if (helper.empty() || GetFileAttributesA(helper.c_str()) == INVALID_FILE_ATTRIBUTES) { pr.error = "the 64-bit helper (furetro-helper64.exe) was not found"; return pr; }
  char tmp[MAX_PATH] = {};
  GetTempPathA(MAX_PATH, tmp);
  const std::string out = std::string(tmp) + "furetro-probe-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount()) + ".txt";
  std::string cmd = "\"" + helper + "\" --probe \"" + dll + "\" \"" + out + "\"";
  STARTUPINFOA si{};
  si.cb = sizeof si;
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { pr.error = "could not start the helper, error " + std::to_string(GetLastError()); return pr; }
  const DWORD w = WaitForSingleObject(pi.hProcess, 20000);
  DWORD code = 0;
  if (w != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1); else GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  if (w == WAIT_OBJECT_0) {
    std::ifstream f(out);
    std::string line;
    while (std::getline(f, line)) {
      const auto eq = line.find('=');
      if (eq == std::string::npos) continue;
      const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
      if (k == "ok") pr.ok = v == "1";
      else if (k == "error") pr.error = v;
      else if (k == "name") pr.name = v;
      else if (k == "version") pr.version = v;
      else if (k == "exts") pr.exts = v;
      else if (k == "need_fullpath") pr.need_fullpath = v == "1";
      else if (k == "block_extract") pr.block_extract = v == "1";
    }
  }
  DeleteFileA(out.c_str());
  if (!pr.ok && pr.error.empty()) pr.error = w != WAIT_OBJECT_0 ? "the helper took longer than 20 s to look at this core" : "the helper ended (exit code " + std::to_string(code) + ") without an answer - the core may have crashed while loading";
  return pr;
}

/// The module's end of a helper process: starts it, forwards the calls Core makes, shows its picture.
class RemoteCore {
 public:
  ~RemoteCore() { shutdown(); }
  [[nodiscard]] bool alive() const { return proc_ && WaitForSingleObject(proc_, 0) == WAIT_TIMEOUT; }
  [[nodiscard]] bool running() { return alive() && shm_ && shm_->running; }
  [[nodiscard]] const std::string& name() const { return name_; }
  [[nodiscard]] const std::string& log() const { return log_; }
  [[nodiscard]] const std::string& note() const { return note_; }
  [[nodiscard]] const std::vector<Option>& options() const { return opts_; }
  [[nodiscard]] std::string label(unsigned id) const { return id < labels_.size() ? labels_[id] : std::string(); }
  /// True when the helper ended (a core crash, or the core asked to quit).
  [[nodiscard]] bool ended() { return started_ && (!alive() || (shm_ && shm_->shutdown)); }
  [[nodiscard]] bool turbo() const { return shm_ && shm_->turbo; }
  [[nodiscard]] double fps() const { return shm_ ? shm_->fps : 0.0; }
  [[nodiscard]] bool hw() const { return shm_ && shm_->hw; }

  bool start(const std::string& helper, const std::string& core_dll, const std::string& rom, const std::string& system_dir, const std::string& save_dir,
             const std::string& options_dir, const std::vector<std::string>& fw_dirs, std::string& err) {
    shutdown();
    if (GetFileAttributesA(helper.c_str()) == INVALID_FILE_ATTRIBUTES) { err = "this is a 64-bit core and the 64-bit helper (" + helper + ") is missing"; return false; }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};  // the helper's ends are inherited
    HANDLE cmd_r = nullptr, cmd_w = nullptr, rep_r = nullptr, rep_w = nullptr;
    if (!CreatePipe(&cmd_r, &cmd_w, &sa, 1 << 20) || !CreatePipe(&rep_r, &rep_w, &sa, 1 << 20)) { err = "could not create the helper's pipes"; return false; }
    SetHandleInformation(cmd_w, HANDLE_FLAG_INHERIT, 0);  // our ends are not
    SetHandleInformation(rep_r, HANDLE_FLAG_INHERIT, 0);
    shm_map_ = CreateFileMappingA(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, static_cast<DWORD>(shm_bytes()), nullptr);
    shm_ = shm_map_ ? static_cast<Shm*>(MapViewOfFile(shm_map_, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
    if (!shm_) { err = "could not create the shared picture buffer"; CloseHandle(cmd_r); CloseHandle(cmd_w); CloseHandle(rep_r); CloseHandle(rep_w); shutdown(); return false; }
    std::memset(shm_, 0, sizeof(Shm));
    std::string cmd = "\"" + helper + "\" --serve " + std::to_string(reinterpret_cast<std::uintptr_t>(cmd_r)) + " " + std::to_string(reinterpret_cast<std::uintptr_t>(rep_w)) + " " +
                      std::to_string(reinterpret_cast<std::uintptr_t>(shm_map_)) + " " + std::to_string(GetCurrentProcessId());
    STARTUPINFOA si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, std::filesystem::path(helper).parent_path().string().c_str(), &si, &pi);
    CloseHandle(cmd_r);  // the helper has its own copies now
    CloseHandle(rep_w);
    if (!ok) { err = "could not start the 64-bit helper (error " + std::to_string(GetLastError()) + ")"; CloseHandle(cmd_w); CloseHandle(rep_r); shutdown(); return false; }
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
    to_ = cmd_w;
    from_ = rep_r;
    started_ = true;
    last_serial_ = -1;
    sent_ = 0; dt_acc_ = 0;
    Wr w;
    w.str(core_dll).str(rom).str(system_dir).str(save_dir).str(options_dir).i32(static_cast<std::int32_t>(fw_dirs.size()));
    for (const auto& d : fw_dirs) w.str(d);
    std::string rep;
    if (!call(kStart, w.b, rep, 120000)) { err = dead_reason("the 64-bit helper did not answer while loading the game"); shutdown(); return false; }
    Rd r(rep);
    const bool good = r.u8() != 0;
    const std::string e = r.str();
    note_ = r.str();
    name_ = r.str();
    log_ = r.str();
    get_options(r, opts_, labels_);
    if (!good) { err = e; shutdown(); return false; }
    return true;
  }
  /// Tells the helper to end (it saves first) and waits briefly.
  void shutdown() {
    if (to_) {
      if (alive()) { std::string rep; call(kStop, std::string(), rep, 8000); }
      CloseHandle(to_); to_ = nullptr;
    }
    if (from_) { CloseHandle(from_); from_ = nullptr; }
    if (proc_) {
      if (WaitForSingleObject(proc_, 3000) == WAIT_TIMEOUT) TerminateProcess(proc_, 0);
      CloseHandle(proc_); proc_ = nullptr;
    }
    if (shm_) { UnmapViewOfFile(shm_); shm_ = nullptr; }
    if (shm_map_) { CloseHandle(shm_map_); shm_map_ = nullptr; }
    started_ = false;
  }
  void tick(int dt_ms, bool keys, bool muted) {
    if (!alive() || !to_) return;
    dt_acc_ += dt_ms;
    if (sent_ - static_cast<unsigned long>(shm_->ticks_done) > 1) return;  // the helper is still busy with the last one; its time is kept
    Wr w;
    w.i32(dt_acc_).u8(keys ? 1 : 0).u8(muted ? 1 : 0);
    dt_acc_ = 0;
    if (send_msg(to_, kTick, w.b)) ++sent_;
  }
  void halt() { if (alive() && to_) send_msg(to_, kHalt, std::string()); }
  void reset() { if (alive() && to_) send_msg(to_, kReset, std::string()); }
  void set_volume(int percent) { if (alive() && to_) send_msg(to_, kVolume, Wr().i32(percent).b); }
  void set_binds(const Binds& b) {
    if (!alive() || !to_) return;
    Wr w;
    for (int i = 0; i < kBindCount; ++i) w.str(bind_to_string(b, i));
    send_msg(to_, kBinds, w.b);
  }
  bool set_option(const std::string& key, const std::string& value, bool persist) {
    std::string rep;
    if (!call(kSetOption, Wr().str(key).str(value).u8(persist ? 1 : 0).b, rep, 8000)) return false;
    Rd r(rep);
    const bool ok = r.u8() != 0;
    get_options(r, opts_, labels_);
    return ok;
  }
  void reset_options() {
    std::string rep;
    if (!call(kResetOptions, std::string(), rep, 8000)) return;
    Rd r(rep);
    get_options(r, opts_, labels_);
  }
  std::string text_call(unsigned type, const std::string& payload, int timeout_ms, const char* fail) {
    std::string rep;
    if (!call(type, payload, rep, timeout_ms)) return dead_reason(fail);
    Rd r(rep);
    return r.str();
  }
  bool set_cheats(const std::vector<std::pair<std::string, bool>>& v) {
    Wr w;
    w.i32(static_cast<std::int32_t>(v.size()));
    for (const auto& c : v) w.str(c.first).u8(c.second ? 1 : 0);
    std::string rep;
    if (!call(kCheats, w.b, rep, 20000)) return false;
    Rd r(rep);
    return r.u8() != 0;
  }
  /// Copies the newest picture out of shared memory (consistent: retried if the helper was in the middle of writing it).
  bool frame(std::vector<std::uint32_t>& px, int& w, int& h, double& aspect) {
    if (!shm_ || !alive()) return false;
    const LONG seen = shm_->serial;
    if (seen == last_serial_ && !px.empty()) { w = last_w_; h = last_h_; aspect = last_aspect_; return true; }  // nothing new: keep what we have
    for (int tries = 0; tries < 40; ++tries) {
      const LONG s1 = shm_->serial;
      if (s1 & 1) { Sleep(1); continue; }
      const int fw = shm_->w, fh = shm_->h;
      if (fw <= 0 || fh <= 0 || fw > kMaxW || fh > kMaxH) return false;
      tmp_.resize(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh));
      std::memcpy(tmp_.data(), shm_->pixels, tmp_.size() * 4);
      const double a = shm_->aspect;
      MemoryBarrier();
      if (shm_->serial == s1) { px.swap(tmp_); w = last_w_ = fw; h = last_h_ = fh; aspect = last_aspect_ = a; last_serial_ = s1; return true; }
    }
    return false;
  }

 private:
  /// Sends a request and waits (politely: the helper may be busy with a frame) for its reply.
  bool call(unsigned type, const std::string& payload, std::string& reply, int timeout_ms) {
    if (!to_ || !from_ || !alive()) return false;
    if (!send_msg(to_, type, payload)) return false;
    const DWORD t0 = GetTickCount();
    for (;;) {
      DWORD avail = 0;
      if (!PeekNamedPipe(from_, nullptr, 0, nullptr, &avail, nullptr)) return false;
      if (avail >= 5) {
        unsigned t = 0;
        std::string p;
        if (!recv_msg(from_, t, p)) return false;
        if (t == kReply) { reply = std::move(p); return true; }
        continue;
      }
      if (!alive()) return false;
      if (static_cast<int>(GetTickCount() - t0) > timeout_ms) { TerminateProcess(proc_, 1); return false; }
      Sleep(2);
    }
  }
  std::string dead_reason(const char* what) {
    return std::string(what) + (alive() ? "" : " (the helper stopped - a core crash is the usual cause; see retro.log)");
  }

  HANDLE proc_ = nullptr, to_ = nullptr, from_ = nullptr, shm_map_ = nullptr;
  Shm* shm_ = nullptr;
  bool started_ = false;
  unsigned long sent_ = 0;
  int dt_acc_ = 0;
  LONG last_serial_ = -1;
  int last_w_ = 0, last_h_ = 0;
  double last_aspect_ = 0;
  std::vector<std::uint32_t> tmp_;
  std::string name_, log_, note_;
  std::vector<Option> opts_;
  std::vector<std::string> labels_;
};

}  // namespace mapview::retro::ipc
