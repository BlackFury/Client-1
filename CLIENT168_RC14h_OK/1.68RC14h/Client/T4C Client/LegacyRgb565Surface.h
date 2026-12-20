#ifndef T5C_LEGACY_RGB565_SURFACE_H
#define T5C_LEGACY_RGB565_SURFACE_H

#include <windows.h>
#include "SurfaceCompat.h"
#include "RenderBackend.h"

namespace t5c {
namespace render {

inline void SetGameRgb565(DDSURFACEDESC& desc) {
    const PixelFormat format = Rgb565Format();
    desc.dwFlags |= DDSD_PIXELFORMAT | DDSD_CAPS;
    desc.ddsCaps.dwCaps &= ~DDSCAPS_VIDEOMEMORY;
    desc.ddsCaps.dwCaps |= DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    desc.ddpfPixelFormat = {};
    desc.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    desc.ddpfPixelFormat.dwFlags = DDPF_RGB;
    desc.ddpfPixelFormat.dwRGBBitCount = format.bitsPerPixel;
    desc.ddpfPixelFormat.dwRBitMask = format.redMask;
    desc.ddpfPixelFormat.dwGBitMask = format.greenMask;
    desc.ddpfPixelFormat.dwBBitMask = format.blueMask;
}

inline bool IsGameRgb565(const DDPIXELFORMAT& f) {
    return (f.dwFlags & DDPF_RGB) && !(f.dwFlags & (DDPF_ALPHAPIXELS | DDPF_FOURCC)) &&
        IsRgb565({f.dwRGBBitCount, f.dwRBitMask, f.dwGBitMask, f.dwBBitMask, 0});
}

} // namespace render
} // namespace t5c
#endif
