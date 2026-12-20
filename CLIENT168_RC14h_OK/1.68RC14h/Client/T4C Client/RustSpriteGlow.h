#ifndef T5C_RUST_SPRITE_GLOW_H
#define T5C_RUST_SPRITE_GLOW_H

#include "RustSpriteBlend.h"

struct SpriteGlowChannels {
    unsigned int masks[3];
    unsigned int down[3];
    unsigned int up[3];
};
static_assert(sizeof(SpriteGlowChannels) == 36, "Rust glow C ABI format mismatch");

extern "C" int __cdecl t5c_sprite_glow_rgb16(
    const unsigned char* source, size_t sourceLen, size_t sourcePitch,
    size_t sourceWidth, size_t sourceHeight,
    size_t clipX, size_t clipY, size_t width, size_t height,
    unsigned char* dest, size_t destLen, size_t destPitch,
    unsigned int colorKey, unsigned int radius, unsigned int copy,
    const SpriteGlowChannels* channels);

namespace t5c {
namespace render {

// The native surface supplies the full source (neighborhoods can extend outside the
// clipped sprite), and the destination's already copied background rectangle.
inline HRESULT GlowLockedSpriteRgb16(LPDIRECTDRAWSURFACE source,
    LPDIRECTDRAWSURFACE dest, LONG destX, LONG destY, const RECT& rect,
    DWORD colorKey, WORD bpp, int radius, DWORD copy,
    const SpriteGlowChannels& channels) {
    if (bpp != 16) return DD_OK;
    if (!source || !dest || source == dest || radius > 16) return E_INVALIDARG;
    if (rect.left < 0 || rect.top < 0 || rect.right < rect.left ||
        rect.bottom < rect.top || destX < 0 || destY < 0)
        return DDERR_INVALIDRECT;
    const size_t width = static_cast<size_t>(rect.right - rect.left);
    const size_t height = static_cast<size_t>(rect.bottom - rect.top);
    if (!width || !height) return DD_OK;
    if (!IsLegacy16BitSpriteSurface(source) || !IsLegacy16BitSpriteSurface(dest))
        return DDERR_INVALIDPIXELFORMAT;

    SpriteSurfaceLock sourceLock(source);
    HRESULT hr = sourceLock.Lock();
    if (FAILED(hr)) return hr;
    SpriteSurfaceLock destLock(dest);
    hr = destLock.Lock();
    if (FAILED(hr)) return hr;
    const DDSURFACEDESC& s = sourceLock.Desc();
    const DDSURFACEDESC& d = destLock.Desc();
    unsigned char* srcPixels = NULL;
    unsigned char* dstPixels = NULL;
    size_t srcSpan = 0, dstSpan = 0;
    HRESULT result = DDERR_INVALIDRECT;
    if (static_cast<unsigned long>(rect.right) <= s.dwWidth &&
        static_cast<unsigned long>(rect.bottom) <= s.dwHeight &&
        SpriteRegion(s, 0, 0, s.dwWidth, s.dwHeight, srcPixels, srcSpan) &&
        SpriteRegion(d, destX, destY, width, height, dstPixels, dstSpan)) {
        result = t5c_sprite_glow_rgb16(srcPixels, srcSpan, s.lPitch,
            s.dwWidth, s.dwHeight, rect.left, rect.top, width, height,
            dstPixels, dstSpan, d.lPitch, colorKey,
            static_cast<unsigned int>(radius > 0 ? radius : 0), copy, &channels)
            ? DD_OK : E_FAIL;
    }
    const HRESULT destUnlock = destLock.Unlock();
    const HRESULT sourceUnlock = sourceLock.Unlock();
    if (FAILED(result)) return result;
    if (FAILED(destUnlock)) return destUnlock;
    if (FAILED(sourceUnlock)) return sourceUnlock;
    static volatile LONG traced = 0;
    if (InterlockedCompareExchange(&traced, 1, 0) == 0) {
        TraceRenderLaunch("sprite", "Rust RGB16 sprite glow active");
    }
    return DD_OK;
}

} // namespace render
} // namespace t5c
#endif
