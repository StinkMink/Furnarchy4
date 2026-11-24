// furetro-helper64.exe - runs 64-bit libretro cores for the Furetro module (a 32-bit Furcadia process cannot load them). No window, no console:
// it is started hidden by the module, does what it is told over a pipe and ends when the pipe closes. See retro_remote.hpp for the conversation.
#include "../retro.hpp"

#include <cstdlib>

using namespace mapview::retro;

namespace {

void publish(Core& core, ipc::Shm* shm, unsigned long& last) {
  shm->running = core.running() ? 1 : 0;
  shm->shutdown = core.shutdown_requested() ? 1 : 0;
  shm->turbo = core.turbo() ? 1 : 0;
  shm->fps = core.measured_fps();
  shm->hw = core.hw_active() ? 1 : 0;
  if (core.frame_serial() == last) return;
  last = core.frame_serial();
  const int w = core.frame_w(), h = core.frame_h();
  if (w <= 0 || h <= 0 || w > ipc::kMaxW || h > ipc::kMaxH || core.frame().size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) return;
  InterlockedIncrement(&shm->serial);  // odd: being written
  MemoryBarrier();
  shm->w = w; shm->h = h; shm->aspect = core.aspect();
  std::memcpy(shm->pixels, core.frame().data(), static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
  MemoryBarrier();
  InterlockedIncrement(&shm->serial);  // even: done
}

std::vector<std::string> labels16(const Core& core) {
  std::vector<std::string> v;
  for (unsigned i = 0; i < 16; ++i) v.push_back(core.button_label(i));
  return v;
}

int probe_mode(const char* dll, const char* out) {
  in_helper() = true;
  const CoreInfo ci = Core::probe(dll);
  std::ofstream f(out, std::ios::trunc);
  f << "ok=" << (ci.ok ? 1 : 0) << "\nerror=" << ci.error << "\nname=" << ci.name << "\nversion=" << ci.version << "\nexts=" << ci.exts << "\nneed_fullpath=" << (ci.need_fullpath ? 1 : 0)
    << "\nblock_extract=" << (ci.block_extract ? 1 : 0) << "\n";
  return ci.ok ? 0 : 2;
}

int serve(HANDLE in, HANDLE out, HANDLE map) {
  in_helper() = true;
  auto* shm = static_cast<ipc::Shm*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0));
  if (!shm) return 3;
  Core core;
  core.set_allow_hw(true);
  Binds binds = default_binding();
  unsigned long last = 0;
  auto reply = [&](const std::string& p) { return ipc::send_msg(out, ipc::kReply, p); };
  unsigned type = 0;
  std::string pl;
  while (ipc::recv_msg(in, type, pl)) {
    ipc::Rd r(pl);
    switch (type) {
      case ipc::kStart: {
        const std::string dll = r.str(), rom = r.str(), sys = r.str(), saves = r.str(), opts = r.str();
        std::vector<std::string> fw;
        for (int n = r.i32(), i = 0; !r.bad && i < n && i < 64; ++i) fw.push_back(r.str());
        std::string err;
        const bool ok = core.start(dll, rom, sys, saves, opts, fw, err);
        last = 0;
        publish(core, shm, last);
        ipc::Wr w;
        w.u8(ok ? 1 : 0).str(err).str(core.take_note()).str(core.core_name()).str(core.last_log());
        ipc::put_options(w, core.options(), labels16(core));
        core.set_binds(binds);
        if (!reply(w.b)) goto done;
        break;
      }
      case ipc::kStop:
        core.stop();
        shm->running = 0;
        reply(std::string());
        goto done;
      case ipc::kTick: {
        const int dt = r.i32();
        const bool keys = r.u8() != 0, muted = r.u8() != 0;
        core.tick(dt, keys, muted);
        publish(core, shm, last);
        InterlockedIncrement(&shm->ticks_done);
        break;
      }
      case ipc::kHalt: core.halt(); publish(core, shm, last); break;
      case ipc::kReset: core.reset(); break;
      case ipc::kVolume: core.set_volume(r.i32()); break;
      case ipc::kBinds:
        for (int i = 0; i < kBindCount; ++i) bind_from_string(binds, i, r.str());
        core.set_binds(binds);
        break;
      case ipc::kSetOption: {
        const std::string k = r.str(), v = r.str();
        const bool persist = r.u8() != 0;
        const bool ok = core.set_option(k, v, persist);
        ipc::Wr w;
        w.u8(ok ? 1 : 0);
        ipc::put_options(w, core.options(), labels16(core));
        if (!reply(w.b)) goto done;
        break;
      }
      case ipc::kResetOptions: {
        core.reset_options();
        ipc::Wr w;
        w.u8(1);
        ipc::put_options(w, core.options(), labels16(core));
        if (!reply(w.b)) goto done;
        break;
      }
      case ipc::kSaveNow: if (!reply(ipc::Wr().str(core.save_now()).b)) goto done; break;
      case ipc::kListing: if (!reply(ipc::Wr().str(core.save_listing()).b)) goto done; break;
      case ipc::kSaveState: if (!reply(ipc::Wr().str(core.save_state()).b)) goto done; break;
      case ipc::kLoadState: { const std::string m = core.load_state(); publish(core, shm, last); if (!reply(ipc::Wr().str(m).b)) goto done; break; }
      case ipc::kCheats: {
        std::vector<std::pair<std::string, bool>> v;
        for (int n = r.i32(), i = 0; !r.bad && i < n && i < 100000; ++i) { std::string c = r.str(); const bool on = r.u8() != 0; v.emplace_back(std::move(c), on); }
        if (!reply(ipc::Wr().u8(core.set_cheats(v) ? 1 : 0).b)) goto done;
        break;
      }
      default: break;
    }
  }
done:
  core.stop();  // also reached when the module vanished: the pipe closed, so save and leave
  return 0;
}

}  // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  if (__argc >= 4 && std::string(__argv[1]) == "--probe") return probe_mode(__argv[2], __argv[3]);
  if (__argc >= 5 && std::string(__argv[1]) == "--serve") {
    auto h = [](const char* s) { return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(std::strtoull(s, nullptr, 10))); };
    return serve(h(__argv[2]), h(__argv[3]), h(__argv[4]));
  }
  return 1;
}
