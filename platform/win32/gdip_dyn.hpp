#pragma once
// Minimal dynamically-loaded GDI+ flat API (no import library or C++ wrapper header needed; the
// Furcadia client loads gdiplus.dll itself, so it is always present).
#include <windows.h>

#include "furn/sys_load.hpp"

#include <string>

namespace furn::win {

using GpStatus = int;
struct GdiplusStartupInput {
  UINT32 GdiplusVersion;
  void* DebugEventCallback;
  BOOL SuppressBackgroundThread;
  BOOL SuppressExternalCodecs;
};
struct GpRectF {
  float x, y, w, h;
};
inline constexpr int kPixelFormat32bppPARGB = 0x000E200B;
inline constexpr int kUnitPixel = 2;

struct Gdip {
  HMODULE dll = nullptr;
  ULONG_PTR token = 0;
  bool ok = false;
#define FURN_GDIP_FUNCS(F)                                                                                              \
  F(GpStatus, GdiplusStartup, (ULONG_PTR*, const GdiplusStartupInput*, void*))                                          \
  F(GpStatus, GdipCreateBitmapFromScan0, (int, int, int, int, BYTE*, void**))                                           \
  F(GpStatus, GdipGetImageGraphicsContext, (void*, void**))                                                             \
  F(GpStatus, GdipDeleteGraphics, (void*))                                                                              \
  F(GpStatus, GdipDisposeImage, (void*))                                                                                \
  F(GpStatus, GdipGraphicsClear, (void*, UINT32))                                                                       \
  F(GpStatus, GdipSetSmoothingMode, (void*, int))                                                                       \
  F(GpStatus, GdipSetInterpolationMode, (void*, int))                                                                   \
  F(GpStatus, GdipSetTextRenderingHint, (void*, int))                                                                   \
  F(GpStatus, GdipCreateSolidFill, (UINT32, void**))                                                                    \
  F(GpStatus, GdipDeleteBrush, (void*))                                                                                 \
  F(GpStatus, GdipCreatePath, (int, void**))                                                                            \
  F(GpStatus, GdipDeletePath, (void*))                                                                                  \
  F(GpStatus, GdipAddPathArcI, (void*, int, int, int, int, float, float))                                               \
  F(GpStatus, GdipClosePathFigure, (void*))                                                                             \
  F(GpStatus, GdipFillPath, (void*, void*, void*))                                                                      \
  F(GpStatus, GdipCreateBitmapFromFile, (const WCHAR*, void**))                                                         \
  F(GpStatus, GdipGetImageWidth, (void*, UINT*))                                                                        \
  F(GpStatus, GdipGetImageHeight, (void*, UINT*))                                                                       \
  F(GpStatus, GdipDrawImageRectI, (void*, void*, int, int, int, int))                                                   \
  F(GpStatus, GdipDrawImageRectRectI, (void*, void*, int, int, int, int, int, int, int, int, int, void*, void*, void*)) \
  F(GpStatus, GdipCreateFontFamilyFromName, (const WCHAR*, void*, void**))                                              \
  F(GpStatus, GdipDeleteFontFamily, (void*))                                                                            \
  F(GpStatus, GdipCreateFont, (void*, float, int, int, void**))                                                         \
  F(GpStatus, GdipDeleteFont, (void*))                                                                                  \
  F(GpStatus, GdipCreateStringFormat, (int, WORD, void**))                                                              \
  F(GpStatus, GdipDeleteStringFormat, (void*))                                                                          \
  F(GpStatus, GdipSetStringFormatAlign, (void*, int))                                                                   \
  F(GpStatus, GdipSetStringFormatLineAlign, (void*, int))                                                               \
  F(GpStatus, GdipDrawString, (void*, const WCHAR*, int, void*, const GpRectF*, void*, void*))                          \
  F(GpStatus, GdipCreateBitmapFromStream, (void*, void**))                                                              \
  F(GpStatus, GdipDrawImageRectRect, (void*, void*, float, float, float, float, float, float, float, float, int, void*, void*, void*)) \
  F(GpStatus, GdipFillRectangleI, (void*, void*, int, int, int, int))                                                   \
  F(GpStatus, GdipFillEllipseI, (void*, void*, int, int, int, int))                                                     \
  F(GpStatus, GdipSetPixelOffsetMode, (void*, int))

#define FURN_GDIP_DECL(ret, name, args) ret(WINAPI* name) args = nullptr;
  FURN_GDIP_FUNCS(FURN_GDIP_DECL)
#undef FURN_GDIP_DECL

  bool load() {
    if (ok) return true;
    dll = furn::sys::load_system_library("gdiplus.dll", true);
    if (!dll) return false;
    bool all = true;
#define FURN_GDIP_LOAD(ret, name, args)                                       \
  name = reinterpret_cast<decltype(name)>(GetProcAddress(dll, #name));        \
  all = all && name != nullptr;
    FURN_GDIP_FUNCS(FURN_GDIP_LOAD)
#undef FURN_GDIP_LOAD
    if (!all) return false;
    GdiplusStartupInput in{1, nullptr, FALSE, FALSE};
    if (GdiplusStartup(&token, &in, nullptr) != 0) return false;
    ok = true;
    return true;
  }
};

inline Gdip& gdip() {
  static Gdip* g = new Gdip;  // leaked on purpose: never shut GDI+ down during process exit
  return *g;
}

inline UINT32 argb(int a, unsigned rgb) { return (static_cast<UINT32>(a) << 24) | (rgb & 0xFFFFFFu); }

void gdip_fill_round(void* gfx, int x, int y, int w, int h, int r, UINT32 color);
void gdip_draw_text(void* gfx, const std::wstring& text, const GpRectF& box, float px, int style, UINT32 color, int halign);

}  // namespace furn::win
