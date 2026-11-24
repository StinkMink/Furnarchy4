// Direct3D 11 and Direct3D 12 hardware rendering for libretro cores - 64-bit helper only.
// The core draws with the device/queue given here; when it says "the frame is ready" the frame texture is copied into CPU memory (a staging
// texture / read-back buffer), converted to 0x00RRGGBB and handed to the module like any other frame.
// Both interfaces are offered in version 1 and (when the core negotiates it) version 2; with a single thread that has no contention,
// so version 2's lock/sync calls are trivial.
#pragma once
#if defined(_WIN64)
#ifndef WIDL_EXPLICIT_AGGREGATE_RETURNS
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#endif
#include <windows.h>

#include "furn/sys_load.hpp"
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#define FURETRO_HAVE_D3D 1
#endif

namespace mapview {

/// What every hardware backend other than the built-in OpenGL one provides to Core.
struct HwBackend {
  virtual ~HwBackend() = default;
  [[nodiscard]] virtual const char* name() const = 0;
  /// The struct for RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE (valid until destruction).
  virtual void* iface() = 0;
  /// The core said (SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE) which interface version it can use.
  virtual void negotiate(unsigned /*max_version*/) {}
  /// The core's whole negotiation struct (it stays alive until retro_deinit) - the Vulkan one carries callbacks.
  virtual void negotiate_ptr(const void* /*p*/) {}
  /// What GET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_SUPPORT answers for this backend's interface type.
  [[nodiscard]] virtual unsigned negotiation_version() const { return 1; }
  /// After the game loaded and before context_reset.
  virtual bool setup(int /*w*/, int /*h*/, std::string& /*err*/) { return true; }
  /// Before each retro_run.
  virtual void begin_frame() {}
  /// The core called video_refresh(RETRO_HW_FRAME_BUFFER_VALID, w, h): the picture, 0x00RRGGBB, top row first.
  virtual bool read_frame(int w, int h, std::vector<std::uint32_t>& out) = 0;
  /// The reason the last read_frame failed, for the log.
  [[nodiscard]] const std::string& last_error() const { return err_; }
  [[nodiscard]] int bad_reads() const { return bad_; }
 protected:
  std::string err_;
  int bad_ = 0;
};

#ifdef FURETRO_HAVE_D3D
namespace d3dx {

using PD3DCompile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const void*, void*, LPCSTR, LPCSTR, UINT, UINT, void**, void**);
inline PD3DCompile load_compiler() {
  for (const char* n : {"d3dcompiler_47.dll", "d3dcompiler_46.dll", "d3dcompiler_43.dll"}) {
    if (HMODULE m = furn::sys::load_system_library(n)) return reinterpret_cast<PD3DCompile>(reinterpret_cast<void*>(GetProcAddress(m, "D3DCompile")));
  }
  return nullptr;
}
template <class T> struct Com {
  T* p = nullptr;
  Com() = default;
  Com(const Com& o) : p(o.p) { if (p) p->AddRef(); }
  Com& operator=(const Com& o) { if (this != &o) { reset(); p = o.p; if (p) p->AddRef(); } return *this; }
  ~Com() { reset(); }
  void reset() { if (p) { p->Release(); p = nullptr; } }
  T** put() { reset(); return &p; }
  T* operator->() const { return p; }
  explicit operator bool() const { return p != nullptr; }
  void adopt(T* x) { reset(); p = x; }  // takes over one reference
};

inline float half_to_float(std::uint16_t h) {
  const int e = (h >> 10) & 31, m = h & 1023;
  float v = e == 0 ? std::ldexp(static_cast<float>(m), -24) : e == 31 ? 65504.f : std::ldexp(static_cast<float>(m | 1024), e - 25);
  return (h & 0x8000) ? -v : v;
}
inline std::uint32_t to8(float f) { return static_cast<std::uint32_t>(std::lround(std::clamp(f, 0.f, 1.f) * 255.f)); }

/// Converts one row of a DXGI texture into 0x00RRGGBB. Returns false for a format it does not know.
inline bool convert_row(unsigned fmt, const std::uint8_t* s, int w, std::uint32_t* d) {
  switch (fmt) {
    case 87: case 88: case 90: case 91: case 92:                 // B8G8R8A8 / B8G8R8X8 (UNORM, TYPELESS, SRGB)
      for (int x = 0; x < w; ++x) d[x] = (static_cast<std::uint32_t>(s[x * 4 + 2]) << 16) | (static_cast<std::uint32_t>(s[x * 4 + 1]) << 8) | s[x * 4];
      return true;
    case 27: case 28: case 29: case 30:                          // R8G8B8A8 (TYPELESS, UNORM, SRGB, UINT)
      for (int x = 0; x < w; ++x) d[x] = (static_cast<std::uint32_t>(s[x * 4]) << 16) | (static_cast<std::uint32_t>(s[x * 4 + 1]) << 8) | s[x * 4 + 2];
      return true;
    case 24: case 25:                                            // R10G10B10A2
      for (int x = 0; x < w; ++x) {
        std::uint32_t v;
        std::memcpy(&v, s + x * 4, 4);
        d[x] = (((v & 1023) >> 2) << 16) | ((((v >> 10) & 1023) >> 2) << 8) | (((v >> 20) & 1023) >> 2);
      }
      return true;
    case 10: case 9:                                             // R16G16B16A16 float (TYPELESS / FLOAT)
      for (int x = 0; x < w; ++x) {
        std::uint16_t v[4];
        std::memcpy(v, s + x * 8, 8);
        d[x] = (to8(half_to_float(v[0])) << 16) | (to8(half_to_float(v[1])) << 8) | to8(half_to_float(v[2]));
      }
      return true;
    case 11:                                                     // R16G16B16A16_UNORM
      for (int x = 0; x < w; ++x) {
        std::uint16_t v[4];
        std::memcpy(v, s + x * 8, 8);
        d[x] = (static_cast<std::uint32_t>(v[0] >> 8) << 16) | (static_cast<std::uint32_t>(v[1] >> 8) << 8) | (v[2] >> 8);
      }
      return true;
    default: return false;
  }
}

// ------------------------------------------------------------------------------------------------ Direct3D 11
class D3D11 final : public HwBackend {
 public:
  struct Iface {  // retro_hw_render_interface_d3d11
    int type; unsigned version; void* handle; ID3D11Device* device; ID3D11DeviceContext* context; int feature_level; PD3DCompile compile;
    bool (*lock_context)(void*); void (*unlock_context)(void*); void (*set_texture)(void*, ID3D11Texture2D*);
    unsigned (*get_sync_index)(void*); unsigned (*get_sync_index_mask)(void*); void (*wait_sync_index)(void*);
  };
  bool create(std::string& err) {
    HMODULE m = furn::sys::load_system_library("d3d11.dll");
    using Fn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    auto fn = m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, "D3D11CreateDevice"))) : nullptr;
    if (!fn) { err = "d3d11.dll is not available"; return false; }
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = E_FAIL;
    for (D3D_DRIVER_TYPE dt : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
      hr = fn(nullptr, dt, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 4, D3D11_SDK_VERSION, dev_.put(), &got, ctx_.put());
      if (hr == E_INVALIDARG) hr = fn(nullptr, dt, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels + 1, 3, D3D11_SDK_VERSION, dev_.put(), &got, ctx_.put());  // no 11_1 runtime
      if (SUCCEEDED(hr)) break;
    }
    if (FAILED(hr)) { err = "D3D11CreateDevice failed (0x" + hex(hr) + ")"; return false; }
    compile_ = load_compiler();
    iface_ = {3, 1, this, dev_.p, ctx_.p, static_cast<int>(got), compile_, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
    feature_ = static_cast<int>(got);
    return true;
  }
  [[nodiscard]] const char* name() const override { return "Direct3D 11"; }
  void* iface() override { return &iface_; }
  void negotiate(unsigned maxv) override {
    if (maxv < 2) return;
    iface_.version = 2;
    iface_.lock_context = [](void*) { return false; };  // one thread: the context is always as the core left it
    iface_.unlock_context = [](void*) {};
    iface_.set_texture = [](void* h, ID3D11Texture2D* t) { static_cast<D3D11*>(h)->set_tex(t); };
    iface_.get_sync_index = [](void*) -> unsigned { return 0; };
    iface_.get_sync_index_mask = [](void*) -> unsigned { return 1; };
    iface_.wait_sync_index = [](void*) {};
  }
  bool read_frame(int w, int h, std::vector<std::uint32_t>& out) override {
    Com<ID3D11Texture2D> src = tex_;
    if (!src) {  // version 1: the frame is the view left at pixel-shader slot 0
      Com<ID3D11ShaderResourceView> v;
      ctx_->PSGetShaderResources(0, 1, v.put());
      if (!v) return fail("no frame texture: the core set none and left no shader resource view at slot 0");
      Com<ID3D11Resource> r;
      v->GetResource(r.put());
      if (!r || FAILED(r->QueryInterface(IID_ID3D11Texture2D, reinterpret_cast<void**>(src.put())))) return fail("the frame resource is not a 2D texture");
    }
    D3D11_TEXTURE2D_DESC d{};
    src->GetDesc(&d);
    if (d.SampleDesc.Count > 1) {  // multisampled: resolve first
      D3D11_TEXTURE2D_DESC rd = d;
      rd.SampleDesc = {1, 0}; rd.BindFlags = 0; rd.MiscFlags = 0; rd.Usage = D3D11_USAGE_DEFAULT; rd.CPUAccessFlags = 0;
      Com<ID3D11Texture2D> res;
      if (FAILED(dev_->CreateTexture2D(&rd, nullptr, res.put()))) return fail("could not create a resolve texture");
      ctx_->ResolveSubresource(res.p, 0, src.p, 0, fmt_for_resolve(d.Format));
      src = res;
      src->GetDesc(&d);
    }
    w = std::min<int>(w, static_cast<int>(d.Width)); h = std::min<int>(h, static_cast<int>(d.Height));
    if (w <= 0 || h <= 0) return fail("empty frame");
    if (!stage_ || sw_ != d.Width || sh_ != d.Height || sf_ != d.Format) {
      D3D11_TEXTURE2D_DESC sd{};
      sd.Width = d.Width; sd.Height = d.Height; sd.MipLevels = 1; sd.ArraySize = 1; sd.Format = d.Format; sd.SampleDesc = {1, 0};
      sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      if (FAILED(dev_->CreateTexture2D(&sd, nullptr, stage_.put()))) return fail("could not create the staging texture (format " + std::to_string(d.Format) + ")");
      sw_ = d.Width; sh_ = d.Height; sf_ = d.Format;
    }
    const D3D11_BOX box{0, 0, 0, static_cast<UINT>(w), static_cast<UINT>(h), 1};
    ctx_->CopySubresourceRegion(stage_.p, 0, 0, 0, 0, src.p, 0, &box);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx_->Map(stage_.p, 0, D3D11_MAP_READ, 0, &m))) return fail("Map of the staging texture failed");
    out.resize(static_cast<std::size_t>(w) * h);
    bool ok = true;
    for (int y = 0; y < h && ok; ++y) ok = convert_row(d.Format, static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch, w, &out[static_cast<std::size_t>(y) * w]);
    ctx_->Unmap(stage_.p, 0);
    if (!ok) return fail("unsupported texture format " + std::to_string(d.Format));
    return true;
  }
  ~D3D11() override { tex_.reset(); }

 private:
  static std::string hex(HRESULT hr) { char b[16]; std::snprintf(b, sizeof b, "%08lX", static_cast<unsigned long>(hr)); return b; }
  static DXGI_FORMAT fmt_for_resolve(DXGI_FORMAT f) { return f == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : f == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM : f; }
  bool fail(const std::string& why) { err_ = why; ++bad_; return false; }
  void set_tex(ID3D11Texture2D* t) { if (t) t->AddRef(); tex_.adopt(t); }
  Com<ID3D11Device> dev_;
  Com<ID3D11DeviceContext> ctx_;
  Com<ID3D11Texture2D> tex_, stage_;
  UINT sw_ = 0, sh_ = 0; DXGI_FORMAT sf_ = DXGI_FORMAT_UNKNOWN;
  PD3DCompile compile_ = nullptr;
  int feature_ = 0;
  Iface iface_{};
};

// ------------------------------------------------------------------------------------------------ Direct3D 12
class D3D12 final : public HwBackend {
 public:
  struct Iface {  // retro_hw_render_interface_d3d12
    int type; unsigned version; void* handle; ID3D12Device* device; ID3D12CommandQueue* queue; PD3DCompile compile; unsigned required_state;
    void (*set_texture)(void*, ID3D12Resource*, unsigned); unsigned (*get_sync_index)(void*); unsigned (*get_sync_index_mask)(void*); void (*wait_sync_index)(void*);
    void (*set_texture_fenced)(void*, ID3D12Resource*, unsigned, ID3D12Fence*, UINT64);
  };
  bool create(std::string& err) {
    HMODULE m = furn::sys::load_system_library("d3d12.dll");
    using Fn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
    auto fn = m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, "D3D12CreateDevice"))) : nullptr;
    if (!fn) { err = "d3d12.dll is not available (Direct3D 12 needs Windows 10)"; return false; }
    HRESULT hr = E_FAIL;
    for (D3D_FEATURE_LEVEL fl : {D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0}) {
      hr = fn(nullptr, fl, IID_ID3D12Device, reinterpret_cast<void**>(dev_.put()));
      if (SUCCEEDED(hr)) break;
    }
    if (FAILED(hr)) { err = "D3D12CreateDevice failed (0x" + hex(hr) + ")"; return false; }
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(dev_->CreateCommandQueue(&qd, IID_ID3D12CommandQueue, reinterpret_cast<void**>(queue_.put())))) { err = "could not create the command queue"; return false; }
    if (FAILED(dev_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_ID3D12CommandAllocator, reinterpret_cast<void**>(alloc_.put())))) { err = "could not create a command allocator"; return false; }
    if (FAILED(dev_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc_.p, nullptr, IID_ID3D12GraphicsCommandList, reinterpret_cast<void**>(list_.put())))) { err = "could not create a command list"; return false; }
    list_->Close();
    if (FAILED(dev_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, reinterpret_cast<void**>(fence_.put())))) { err = "could not create a fence"; return false; }
    event_ = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    compile_ = load_compiler();
    iface_ = {4, 1, this, dev_.p, queue_.p, compile_, static_cast<unsigned>(D3D12_RESOURCE_STATE_COPY_SOURCE), nullptr, nullptr, nullptr, nullptr, nullptr};
    iface_.set_texture = [](void* h, ID3D12Resource* t, unsigned f) { static_cast<D3D12*>(h)->set_tex(t, f, nullptr, 0); };
    return true;
  }
  ~D3D12() override { if (event_) CloseHandle(event_); }
  [[nodiscard]] const char* name() const override { return "Direct3D 12"; }
  void* iface() override { return &iface_; }
  void negotiate(unsigned maxv) override {
    if (maxv < 2) return;
    iface_.version = 2;
    iface_.get_sync_index = [](void*) -> unsigned { return 0; };
    iface_.get_sync_index_mask = [](void*) -> unsigned { return 1; };
    iface_.wait_sync_index = [](void* h) { static_cast<D3D12*>(h)->idle(); };  // every frame is copied out before the next one starts, so nothing is ever in use
    iface_.set_texture_fenced = [](void* h, ID3D12Resource* t, unsigned f, ID3D12Fence* fe, UINT64 v) { static_cast<D3D12*>(h)->set_tex(t, f, fe, v); };
  }
  bool read_frame(int w, int h, std::vector<std::uint32_t>& out) override {
    if (!tex_) return fail("the core set no frame texture");
    if (cfence_) queue_->Wait(cfence_.p, cvalue_);  // the core says when its drawing is finished
    D3D12_RESOURCE_DESC d{};
    tex_->GetDesc(&d);
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return fail("the frame resource is not a 2D texture");
    if (d.SampleDesc.Count > 1) return fail("the frame is multisampled");
    const DXGI_FORMAT fmt = fmt_ != DXGI_FORMAT_UNKNOWN ? fmt_ : d.Format;
    w = std::min<int>(w, static_cast<int>(d.Width)); h = std::min<int>(h, static_cast<int>(d.Height));
    if (w <= 0 || h <= 0) return fail("empty frame");
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT rows = 0; UINT64 rowsize = 0, total = 0;
    dev_->GetCopyableFootprints(&d, 0, 1, 0, &fp, &rows, &rowsize, &total);
    if (!readback_ || total > rb_size_) {
      D3D12_HEAP_PROPERTIES hp{};
      hp.Type = D3D12_HEAP_TYPE_READBACK;
      D3D12_RESOURCE_DESC bd{};
      bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
      bd.Format = DXGI_FORMAT_UNKNOWN; bd.SampleDesc = {1, 0}; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      if (FAILED(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_ID3D12Resource, reinterpret_cast<void**>(readback_.put())))) return fail("could not create the read-back buffer");
      rb_size_ = total;
    }
    alloc_->Reset();
    list_->Reset(alloc_.p, nullptr);
    D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
    dst.pResource = readback_.p; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = fp;
    src.pResource = tex_.p; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;  // the core left it in COPY_SOURCE (required_state)
    const D3D12_BOX box{0, 0, 0, static_cast<UINT>(w), static_cast<UINT>(h), 1};
    list_->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    list_->Close();
    ID3D12CommandList* lists[] = {list_.p};
    queue_->ExecuteCommandLists(1, lists);
    idle();
    void* p = nullptr;
    D3D12_RANGE rr{0, static_cast<SIZE_T>(total)};
    if (FAILED(readback_->Map(0, &rr, &p)) || !p) return fail("Map of the read-back buffer failed");
    out.resize(static_cast<std::size_t>(w) * h);
    bool ok = true;
    for (int y = 0; y < h && ok; ++y) ok = convert_row(fmt, static_cast<const std::uint8_t*>(p) + fp.Offset + static_cast<std::size_t>(y) * fp.Footprint.RowPitch, w, &out[static_cast<std::size_t>(y) * w]);
    D3D12_RANGE wr{0, 0};
    readback_->Unmap(0, &wr);
    if (!ok) return fail("unsupported texture format " + std::to_string(fmt));
    return true;
  }

 private:
  static std::string hex(HRESULT hr) { char b[16]; std::snprintf(b, sizeof b, "%08lX", static_cast<unsigned long>(hr)); return b; }
  bool fail(const std::string& why) { err_ = why; ++bad_; return false; }
  void set_tex(ID3D12Resource* t, unsigned f, ID3D12Fence* fe, UINT64 v) {
    if (t) t->AddRef();
    tex_.adopt(t);
    fmt_ = static_cast<DXGI_FORMAT>(f);
    if (fe) fe->AddRef();
    cfence_.adopt(fe);
    cvalue_ = v;
  }
  void idle() {  // wait until the queue has finished everything submitted so far
    const UINT64 v = ++fvalue_;
    queue_->Signal(fence_.p, v);
    if (fence_->GetCompletedValue() < v) { fence_->SetEventOnCompletion(v, event_); WaitForSingleObject(event_, 5000); }
  }
  Com<ID3D12Device> dev_;
  Com<ID3D12CommandQueue> queue_;
  Com<ID3D12CommandAllocator> alloc_;
  Com<ID3D12GraphicsCommandList> list_;
  Com<ID3D12Fence> fence_, cfence_;
  Com<ID3D12Resource> tex_, readback_;
  HANDLE event_ = nullptr;
  UINT64 fvalue_ = 0, cvalue_ = 0, rb_size_ = 0;
  DXGI_FORMAT fmt_ = DXGI_FORMAT_UNKNOWN;
  PD3DCompile compile_ = nullptr;
  Iface iface_{};
};

inline std::unique_ptr<HwBackend> make_d3d11(std::string& err) { auto b = std::make_unique<D3D11>(); if (!b->create(err)) return nullptr; return b; }
inline std::unique_ptr<HwBackend> make_d3d12(std::string& err) { auto b = std::make_unique<D3D12>(); if (!b->create(err)) return nullptr; return b; }

}  // namespace d3dx
#endif  // FURETRO_HAVE_D3D

}  // namespace mapview
