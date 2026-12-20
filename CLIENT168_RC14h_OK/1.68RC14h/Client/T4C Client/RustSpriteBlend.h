#ifndef T5C_RUST_SPRITE_BLEND_H
#define T5C_RUST_SPRITE_BLEND_H

#include <windows.h>
#include "SurfaceCompat.h"
#include <cstddef>
#include "RenderLaunch.h"

extern "C" int __cdecl t5c_sprite_blend_rgb565(
    const unsigned char* source, size_t sourceLen, size_t sourcePitch,
    unsigned char* dest, size_t destLen, size_t destPitch,
    size_t width, size_t height, unsigned short alpha, unsigned int colorKey);

namespace t5c {
namespace render {

class SpriteSurfaceLock {
public:
    explicit SpriteSurfaceLock(LPDIRECTDRAWSURFACE surface)
        : surface_(surface), locked_(false), desc_{} {}
    ~SpriteSurfaceLock() { if (locked_) Unlock(); }
    SpriteSurfaceLock(const SpriteSurfaceLock&) = delete;
    SpriteSurfaceLock& operator=(const SpriteSurfaceLock&) = delete;

    HRESULT Lock() {
        desc_.dwSize = sizeof(desc_);
        HRESULT result = surface_->Lock(NULL, &desc_, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL);
        locked_ = SUCCEEDED(result);
        return result;
    }
    HRESULT Unlock() {
        if (!locked_) return DD_OK;
        locked_ = false;
        return surface_->Unlock(desc_.lpSurface);
    }
    const DDSURFACEDESC& Desc() const { return desc_; }

private:
    LPDIRECTDRAWSURFACE surface_;
    bool locked_;
    DDSURFACEDESC desc_;
};

inline bool IsLegacy16BitSpriteSurface(LPDIRECTDRAWSURFACE surface) {
    DDPIXELFORMAT format = {};
    format.dwSize = sizeof(format);
    return surface && SUCCEEDED(surface->GetPixelFormat(&format)) &&
        (format.dwFlags & DDPF_RGB) && format.dwRGBBitCount == 16;
}

// Calculate the exact span of a visible rectangle, without including trailing
// padding of its last row. Reject negative coordinates and overflow before
// passing pointers across the C ABI.
inline bool SpriteRegion(const DDSURFACEDESC& desc, LONG x, LONG y,
    size_t width, size_t height, unsigned char*& start, size_t& span) {
    if (!desc.lpSurface || desc.lPitch <= 0 || x < 0 || y < 0 ||
        !width || !height || static_cast<unsigned long>(x) > desc.dwWidth ||
        static_cast<unsigned long>(y) > desc.dwHeight ||
        width > desc.dwWidth - static_cast<unsigned long>(x) ||
        height > desc.dwHeight - static_cast<unsigned long>(y) ||
        static_cast<unsigned long long>(desc.dwWidth) * 2 >
            static_cast<unsigned long long>(desc.lPitch))
        return false;
    const unsigned long long pitch = static_cast<unsigned long long>(desc.lPitch);
    const unsigned long long offset = static_cast<unsigned long long>(y) * pitch +
        static_cast<unsigned long long>(x) * 2;
    const unsigned long long length = static_cast<unsigned long long>(height - 1) * pitch +
        static_cast<unsigned long long>(width) * 2;
    const unsigned long long maxSpan = static_cast<size_t>(-1) / 2;
    if (offset > maxSpan || length > maxSpan - offset) return false;
    start = static_cast<unsigned char*>(desc.lpSurface) + static_cast<size_t>(offset);
    span = static_cast<size_t>(length);
    return true;
}

// Both historical sprite classes call this adapter. C++ still owns COM
// surfaces, clipping rectangles, and surface lifetime; Rust owns pixel math.
inline HRESULT BlendLockedSpriteRgb565(LPDIRECTDRAWSURFACE source,
    LPDIRECTDRAWSURFACE dest, LONG destX, LONG destY, const RECT& rect,
    WORD alpha, DWORD colorKey, WORD bpp) {
    if (bpp != 16) return DD_OK; // Same unsupported-format no-op as the old switch.
    if (!source || !dest || source == dest) return E_INVALIDARG;
    if (rect.left < 0 || rect.top < 0 || rect.right < rect.left ||
        rect.bottom < rect.top || destX < 0 || destY < 0)
        return DDERR_INVALIDRECT;
    const size_t width = static_cast<size_t>(rect.right - rect.left);
    const size_t height = static_cast<size_t>(rect.bottom - rect.top);
    if (!width || !height) return DD_OK;
    // The historical routines always used RGB565 math for BPP=16. Keep that
    // policy for legacy 16-bit surfaces rather than changing their colors.
    if (!IsLegacy16BitSpriteSurface(source) || !IsLegacy16BitSpriteSurface(dest))
        return DDERR_INVALIDPIXELFORMAT;

    SpriteSurfaceLock sourceLock(source);
    HRESULT hr = sourceLock.Lock();
    if (FAILED(hr)) return hr;
    SpriteSurfaceLock destLock(dest);
    hr = destLock.Lock();
    if (FAILED(hr)) return hr; // RAII still unlocks the source.

    unsigned char* srcPixels = NULL;
    unsigned char* dstPixels = NULL;
    size_t srcSpan = 0, dstSpan = 0;
    HRESULT result = DDERR_INVALIDRECT;
    if (SpriteRegion(sourceLock.Desc(), rect.left, rect.top, width, height, srcPixels, srcSpan) &&
        SpriteRegion(destLock.Desc(), destX, destY, width, height, dstPixels, dstSpan)) {
        result = t5c_sprite_blend_rgb565(srcPixels, srcSpan, sourceLock.Desc().lPitch,
            dstPixels, dstSpan, destLock.Desc().lPitch, width, height, alpha, colorKey)
            ? DD_OK : E_FAIL;
    }
    const HRESULT destUnlock = destLock.Unlock();
    const HRESULT sourceUnlock = sourceLock.Unlock();
    if (FAILED(result)) return result;
    if (FAILED(destUnlock)) return destUnlock;
    if (FAILED(sourceUnlock)) return sourceUnlock;
    static volatile LONG traced = 0;
    if (InterlockedCompareExchange(&traced, 1, 0) == 0) {
        TraceRenderLaunch("sprite", "Rust RGB565 alpha blend active");
    }
    return DD_OK;
}

} // namespace render
} // namespace t5c
#endif
