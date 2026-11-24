#pragma once
// Hardware rendering for libretro cores, used by the 64-bit helper: an invisible OpenGL context, a frame buffer object the core draws into, and a
// read-back of each finished frame into plain pixels (so the module can show it like any software frame). OpenGL / OpenGL core cores only;
// Direct3D and Vulkan cores are handled by retro_d3d.hpp / retro_vk.hpp. Windows only; nothing here ever shows a window.
#include <windows.h>

#include "furn/sys_load.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace mapview::retro {

// opengl32.dll is loaded on demand (the module itself never links it; only a core that asks for OpenGL ever gets here)
struct Wgl {
  HGLRC(WINAPI* create)(HDC) = nullptr;
  BOOL(WINAPI* del)(HGLRC) = nullptr;
  BOOL(WINAPI* make)(HDC, HGLRC) = nullptr;
  PROC(WINAPI* proc)(LPCSTR) = nullptr;
  bool ok = false;
  static Wgl& get() {
    static Wgl w = [] {
      Wgl x;
      if (HMODULE m = furn::sys::load_system_library("opengl32.dll")) {
        x.create = reinterpret_cast<decltype(x.create)>(reinterpret_cast<void*>(GetProcAddress(m, "wglCreateContext")));
        x.del = reinterpret_cast<decltype(x.del)>(reinterpret_cast<void*>(GetProcAddress(m, "wglDeleteContext")));
        x.make = reinterpret_cast<decltype(x.make)>(reinterpret_cast<void*>(GetProcAddress(m, "wglMakeCurrent")));
        x.proc = reinterpret_cast<decltype(x.proc)>(reinterpret_cast<void*>(GetProcAddress(m, "wglGetProcAddress")));
        x.ok = x.create && x.del && x.make && x.proc;
      }
      return x;
    }();
    return w;
  }
};

// the few OpenGL names we need (so no GL headers are required)
namespace gl {
constexpr unsigned TEXTURE_2D = 0x0DE1, RGBA = 0x1908, UNSIGNED_BYTE = 0x1401, BGRA = 0x80E1, FRAMEBUFFER = 0x8D40, RENDERBUFFER = 0x8D41,
                   COLOR_ATTACHMENT0 = 0x8CE0, DEPTH_STENCIL_ATTACHMENT = 0x821A, DEPTH24_STENCIL8 = 0x88F0, FRAMEBUFFER_COMPLETE = 0x8CD5,
                   TEXTURE_MIN_FILTER = 0x2801, TEXTURE_MAG_FILTER = 0x2800, NEAREST = 0x2600, PACK_ALIGNMENT = 0x0D05, DEPTH_ATTACHMENT = 0x8D00,
                   READ_FRAMEBUFFER = 0x8CA8, DRAW_FRAMEBUFFER = 0x8CA9, READ_FRAMEBUFFER_BINDING = 0x8CAA, DRAW_FRAMEBUFFER_BINDING = 0x8CA6,
                   PIXEL_PACK_BUFFER = 0x88EB, PIXEL_PACK_BUFFER_BINDING = 0x88ED, READ_BUFFER = 0x0C02, PACK_SWAP_BYTES = 0x0D00, PACK_LSB_FIRST = 0x0D01,
                   PACK_ROW_LENGTH = 0x0D02, PACK_SKIP_ROWS = 0x0D03, PACK_SKIP_PIXELS = 0x0D04;
}  // namespace gl

class HwGl {
 public:
  ~HwGl() { destroy(); }
  [[nodiscard]] bool ok() const { return rc_ != nullptr && fbo_ != 0; }
  [[nodiscard]] const std::string& error() const { return err_; }
  [[nodiscard]] unsigned fbo() const { return fbo_; }

  /// Creates the hidden window and the context. `core_profile`: ask for a core profile of version major.minor (otherwise whatever the driver gives).
  bool create_context(bool core_profile, unsigned major, unsigned minor) {
    destroy();
    err_.clear();
    WNDCLASSA wc{};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "FuretroHiddenGL";
    RegisterClassA(&wc);
    wnd_ = CreateWindowExA(WS_EX_TOOLWINDOW, wc.lpszClassName, "", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);  // never shown
    if (!wnd_) { err_ = "could not create the hidden OpenGL window"; return false; }
    dc_ = GetDC(wnd_);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof pfd;
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    const int fmt = ChoosePixelFormat(dc_, &pfd);
    if (!fmt || !SetPixelFormat(dc_, fmt, &pfd)) { err_ = "no usable OpenGL pixel format"; destroy(); return false; }
    if (!Wgl::get().ok) { err_ = "opengl32.dll is not available"; destroy(); return false; }
    HGLRC legacy = Wgl::get().create(dc_);
    if (!legacy || !Wgl::get().make(dc_, legacy)) { err_ = "could not create an OpenGL context"; if (legacy) Wgl::get().del(legacy); destroy(); return false; }
    rc_ = legacy;
    using CreateAttribs = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
    auto create_attribs = reinterpret_cast<CreateAttribs>(reinterpret_cast<void*>(Wgl::get().proc("wglCreateContextAttribsARB")));
    if (create_attribs && (core_profile || major >= 3)) {
      const int attribs[] = {0x2091, static_cast<int>(major ? major : 3), 0x2092, static_cast<int>(major ? minor : 3), 0x9126, core_profile ? 1 : 2, 0};  // version, profile mask
      if (HGLRC modern = create_attribs(dc_, nullptr, attribs)) {
        Wgl::get().make(nullptr, nullptr);
        Wgl::get().del(legacy);
        rc_ = modern;
        if (!Wgl::get().make(dc_, rc_)) { err_ = "could not use the OpenGL context"; destroy(); return false; }
      }
    }
    load();
    return true;
  }

  /// (Re)creates the frame buffer the core draws into, `w` x `h` pixels, with a depth+stencil buffer if asked.
  bool make_target(int w, int h, bool depth, bool stencil) {
    if (!rc_ || !gen_fbo_) { err_ = "no OpenGL context"; return false; }
    free_target();
    w_ = w; h_ = h;
    gen_tex_(1, &tex_);
    bind_tex_(gl::TEXTURE_2D, tex_);
    tex_image_(gl::TEXTURE_2D, 0, static_cast<int>(gl::RGBA), w, h, 0, gl::RGBA, gl::UNSIGNED_BYTE, nullptr);
    tex_param_(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<int>(gl::NEAREST));
    tex_param_(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<int>(gl::NEAREST));
    gen_fbo_(1, &fbo_);
    bind_fbo_(gl::FRAMEBUFFER, fbo_);
    fbo_tex_(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, tex_, 0);
    if (depth || stencil) {
      gen_rb_(1, &rb_);
      bind_rb_(gl::RENDERBUFFER, rb_);
      rb_storage_(gl::RENDERBUFFER, gl::DEPTH24_STENCIL8, w, h);
      fbo_rb_(gl::FRAMEBUFFER, gl::DEPTH_STENCIL_ATTACHMENT, gl::RENDERBUFFER, rb_);
    }
    const unsigned st = check_fbo_(gl::FRAMEBUFFER);
    if (st != gl::FRAMEBUFFER_COMPLETE) { err_ = "the OpenGL frame buffer is incomplete (0x" + std::to_string(st) + ")"; free_target(); return false; }
    return true;
  }

  /// Reads the finished frame (`w` x `h`) into `out` as 0x00RRGGBB pixels, top row first. `bottom_left`: the core's origin is the bottom-left corner.
  /// The core may leave any GL state behind (a pixel-pack buffer bound after reading back its own textures, another read buffer, odd pack
  /// settings - typical right after it saved or loaded a state). A read-back under such state writes into the wrong place and the picture
  /// turns black or flickers, so the state a read needs is set explicitly and the core's own values are put back afterwards.
  bool read_frame(int w, int h, bool bottom_left, std::vector<std::uint32_t>& out) {
    if (!ok() || w <= 0 || h <= 0 || w > w_ || h > h_ || !read_) return false;
    int s_read_fb = 0, s_draw_fb = 0, s_pack = 0, s_rbuf = 0, s_row = 0, s_skr = 0, s_skp = 0, s_swap = 0, s_lsb = 0, s_align = 4;
    if (get_int_) {
      get_int_(gl::READ_FRAMEBUFFER_BINDING, &s_read_fb);
      get_int_(gl::DRAW_FRAMEBUFFER_BINDING, &s_draw_fb);
      get_int_(gl::PIXEL_PACK_BUFFER_BINDING, &s_pack);
      get_int_(gl::READ_BUFFER, &s_rbuf);
      get_int_(gl::PACK_ROW_LENGTH, &s_row);
      get_int_(gl::PACK_SKIP_ROWS, &s_skr);
      get_int_(gl::PACK_SKIP_PIXELS, &s_skp);
      get_int_(gl::PACK_SWAP_BYTES, &s_swap);
      get_int_(gl::PACK_LSB_FIRST, &s_lsb);
      get_int_(gl::PACK_ALIGNMENT, &s_align);
    }
    if (get_error_) for (int i = 0; i < 8 && get_error_(); ++i) {}  // errors the core left behind are not ours
    bind_fbo_(gl::READ_FRAMEBUFFER, fbo_);
    if (bind_buf_) bind_buf_(gl::PIXEL_PACK_BUFFER, 0);
    if (read_buf_) read_buf_(gl::COLOR_ATTACHMENT0);
    pixel_store_(gl::PACK_ALIGNMENT, 4);
    pixel_store_(gl::PACK_ROW_LENGTH, 0);
    pixel_store_(gl::PACK_SKIP_ROWS, 0);
    pixel_store_(gl::PACK_SKIP_PIXELS, 0);
    pixel_store_(gl::PACK_SWAP_BYTES, 0);
    pixel_store_(gl::PACK_LSB_FIRST, 0);
    tmp_.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), 0);
    read_(0, 0, w, h, gl::BGRA, gl::UNSIGNED_BYTE, tmp_.data());
    const unsigned err = get_error_ ? get_error_() : 0;
    if (get_int_) {  // give the core its own state back
      bind_fbo_(gl::READ_FRAMEBUFFER, static_cast<unsigned>(s_read_fb));
      bind_fbo_(gl::DRAW_FRAMEBUFFER, static_cast<unsigned>(s_draw_fb));
      if (bind_buf_) bind_buf_(gl::PIXEL_PACK_BUFFER, static_cast<unsigned>(s_pack));
      if (read_buf_) read_buf_(static_cast<unsigned>(s_rbuf));
      pixel_store_(gl::PACK_ALIGNMENT, s_align);
      pixel_store_(gl::PACK_ROW_LENGTH, s_row);
      pixel_store_(gl::PACK_SKIP_ROWS, s_skr);
      pixel_store_(gl::PACK_SKIP_PIXELS, s_skp);
      pixel_store_(gl::PACK_SWAP_BYTES, s_swap);
      pixel_store_(gl::PACK_LSB_FIRST, s_lsb);
    }
    last_state_ = "read-back state before: pack buffer " + std::to_string(s_pack) + ", read buffer 0x" + hex(static_cast<unsigned>(s_rbuf)) + ", read fbo " + std::to_string(s_read_fb) +
                  ", draw fbo " + std::to_string(s_draw_fb) + ", row length " + std::to_string(s_row) + ", GL error after read 0x" + hex(err);
    if (err) { ++bad_reads_; return false; }  // keep the previous picture rather than showing garbage
    out.resize(tmp_.size());
    for (int y = 0; y < h; ++y) {
      const int sy = bottom_left ? h - 1 - y : y;  // rows come bottom-up; with a bottom-left origin that is already "upside down", so flip it
      const std::uint32_t* s = tmp_.data() + static_cast<std::size_t>(sy) * static_cast<std::size_t>(w);
      std::uint32_t* d = out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
      for (int x = 0; x < w; ++x) d[x] = s[x] & 0x00FFFFFFu;
    }
    return true;
  }

  [[nodiscard]] const std::string& last_state() const { return last_state_; }
  [[nodiscard]] int bad_reads() const { return bad_reads_; }
  [[nodiscard]] int width() const { return w_; }
  [[nodiscard]] int height() const { return h_; }
  /// The OpenGL function the core asks for by name (core functions come from opengl32.dll, newer ones from the driver).
  static void* proc(const char* name) {
    void* p = reinterpret_cast<void*>(Wgl::get().ok ? Wgl::get().proc(name) : nullptr);
    if (!p || p == reinterpret_cast<void*>(1) || p == reinterpret_cast<void*>(2) || p == reinterpret_cast<void*>(3) || p == reinterpret_cast<void*>(-1)) {
      static HMODULE lib = furn::sys::load_system_library("opengl32.dll");
      p = lib ? reinterpret_cast<void*>(GetProcAddress(lib, name)) : nullptr;
    }
    return p;
  }

  /// Before each emulated frame: this context current and the core's frame buffer bound, as a core that does not rebind it expects.
  void begin_frame() { if (rc_) { Wgl::get().make(dc_, rc_); if (fbo_ && bind_fbo_) bind_fbo_(gl::FRAMEBUFFER, fbo_); } }
  void make_current() { if (rc_) Wgl::get().make(dc_, rc_); }
  void destroy() {
    if (rc_) { Wgl::get().make(dc_, rc_); free_target(); Wgl::get().make(nullptr, nullptr); Wgl::get().del(rc_); rc_ = nullptr; }
    if (wnd_) { if (dc_) ReleaseDC(wnd_, dc_); DestroyWindow(wnd_); }
    wnd_ = nullptr; dc_ = nullptr;
    gen_fbo_ = nullptr;
  }

 private:
  using GenFn = void(__stdcall*)(int, unsigned*);
  using BindFn = void(__stdcall*)(unsigned, unsigned);
  void load() {
    gen_fbo_ = reinterpret_cast<GenFn>(proc("glGenFramebuffers"));
    bind_fbo_ = reinterpret_cast<BindFn>(proc("glBindFramebuffer"));
    del_fbo_ = reinterpret_cast<GenFn>(proc("glDeleteFramebuffers"));
    fbo_tex_ = reinterpret_cast<void(__stdcall*)(unsigned, unsigned, unsigned, unsigned, int)>(proc("glFramebufferTexture2D"));
    gen_rb_ = reinterpret_cast<GenFn>(proc("glGenRenderbuffers"));
    bind_rb_ = reinterpret_cast<BindFn>(proc("glBindRenderbuffer"));
    del_rb_ = reinterpret_cast<GenFn>(proc("glDeleteRenderbuffers"));
    rb_storage_ = reinterpret_cast<void(__stdcall*)(unsigned, unsigned, int, int)>(proc("glRenderbufferStorage"));
    fbo_rb_ = reinterpret_cast<void(__stdcall*)(unsigned, unsigned, unsigned, unsigned)>(proc("glFramebufferRenderbuffer"));
    check_fbo_ = reinterpret_cast<unsigned(__stdcall*)(unsigned)>(proc("glCheckFramebufferStatus"));
    gen_tex_ = reinterpret_cast<GenFn>(proc("glGenTextures"));
    del_tex_ = reinterpret_cast<GenFn>(proc("glDeleteTextures"));
    bind_tex_ = reinterpret_cast<BindFn>(proc("glBindTexture"));
    tex_image_ = reinterpret_cast<void(__stdcall*)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*)>(proc("glTexImage2D"));
    tex_param_ = reinterpret_cast<void(__stdcall*)(unsigned, unsigned, int)>(proc("glTexParameteri"));
    read_ = reinterpret_cast<void(__stdcall*)(int, int, int, int, unsigned, unsigned, void*)>(proc("glReadPixels"));
    pixel_store_ = reinterpret_cast<void(__stdcall*)(unsigned, int)>(proc("glPixelStorei"));
    get_int_ = reinterpret_cast<void(__stdcall*)(unsigned, int*)>(proc("glGetIntegerv"));
    get_error_ = reinterpret_cast<unsigned(__stdcall*)()>(proc("glGetError"));
    bind_buf_ = reinterpret_cast<void(__stdcall*)(unsigned, unsigned)>(proc("glBindBuffer"));
    read_buf_ = reinterpret_cast<void(__stdcall*)(unsigned)>(proc("glReadBuffer"));
    if (!gen_fbo_ || !bind_fbo_ || !fbo_tex_ || !check_fbo_ || !gen_tex_ || !read_ || !pixel_store_ || !tex_image_ || !bind_tex_ || !tex_param_) gen_fbo_ = nullptr;  // no frame buffer objects: unusable
  }
  void free_target() {
    if (fbo_ && del_fbo_) { bind_fbo_(gl::FRAMEBUFFER, 0); del_fbo_(1, &fbo_); }
    if (rb_ && del_rb_) del_rb_(1, &rb_);
    if (tex_ && del_tex_) del_tex_(1, &tex_);
    fbo_ = rb_ = tex_ = 0;
  }

  HWND wnd_ = nullptr;
  HDC dc_ = nullptr;
  HGLRC rc_ = nullptr;
  unsigned fbo_ = 0, rb_ = 0, tex_ = 0;
  int w_ = 0, h_ = 0;
  std::string err_;
  std::vector<std::uint32_t> tmp_;
  GenFn gen_fbo_ = nullptr, del_fbo_ = nullptr, gen_rb_ = nullptr, del_rb_ = nullptr, gen_tex_ = nullptr, del_tex_ = nullptr;
  BindFn bind_fbo_ = nullptr, bind_rb_ = nullptr, bind_tex_ = nullptr;
  void(__stdcall* fbo_tex_)(unsigned, unsigned, unsigned, unsigned, int) = nullptr;
  void(__stdcall* rb_storage_)(unsigned, unsigned, int, int) = nullptr;
  void(__stdcall* fbo_rb_)(unsigned, unsigned, unsigned, unsigned) = nullptr;
  unsigned(__stdcall* check_fbo_)(unsigned) = nullptr;
  void(__stdcall* tex_image_)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*) = nullptr;
  void(__stdcall* tex_param_)(unsigned, unsigned, int) = nullptr;
  void(__stdcall* read_)(int, int, int, int, unsigned, unsigned, void*) = nullptr;
  void(__stdcall* pixel_store_)(unsigned, int) = nullptr;
  void(__stdcall* get_int_)(unsigned, int*) = nullptr;
  unsigned(__stdcall* get_error_)() = nullptr;
  void(__stdcall* bind_buf_)(unsigned, unsigned) = nullptr;
  void(__stdcall* read_buf_)(unsigned) = nullptr;
  std::string last_state_;
  int bad_reads_ = 0;
  static std::string hex(unsigned v) { char b[16]; std::snprintf(b, sizeof b, "%X", v); return b; }
};

}  // namespace mapview::retro
