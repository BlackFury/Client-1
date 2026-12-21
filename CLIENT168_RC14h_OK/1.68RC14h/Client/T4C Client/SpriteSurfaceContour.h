#ifndef T5C_SPRITE_SURFACE_CONTOUR_H
#define T5C_SPRITE_SURFACE_CONTOUR_H

#include "SurfaceCompat.h"
#include <cstddef>

namespace t5c { namespace render {

// A successful Lock is always paired with Unlock on the identical surface,
// even when another acquisition fails or a raster operation returns early.
class ScopedSpriteSurfaceLock final {
public:
    explicit ScopedSpriteSurfaceLock(Surface* surface, DWORD flags = DDLOCK_WAIT)
        : surface_(surface) {
        desc_.dwSize = sizeof(desc_);
        result_ = surface_ ? surface_->Lock(nullptr, &desc_, flags, nullptr) : E_POINTER;
    }
    ~ScopedSpriteSurfaceLock() {
        if (SUCCEEDED(result_)) surface_->Unlock(desc_.lpSurface);
    }
    ScopedSpriteSurfaceLock(const ScopedSpriteSurfaceLock&) = delete;
    ScopedSpriteSurfaceLock& operator=(const ScopedSpriteSurfaceLock&) = delete;
    HRESULT Result() const { return result_; }
    const DDSURFACEDESC& Desc() const { return desc_; }
private:
    Surface* surface_;
    DDSURFACEDESC desc_ = {};
    HRESULT result_ = E_FAIL;
};

enum class SpriteContourMode { OutlineOnly, CopyAndOutline, EraseKey };

inline bool ValidSpriteRegion(const DDSURFACEDESC& d, const RECT& r) {
    return d.lpSurface && d.lPitch > 0 && !(d.lPitch & 1) &&
        static_cast<unsigned long long>(d.dwWidth) * 2 <= static_cast<unsigned long long>(d.lPitch) &&
        r.left >= 0 && r.top >= 0 && r.right > r.left && r.bottom > r.top &&
        static_cast<unsigned long>(r.right) <= d.dwWidth &&
        static_cast<unsigned long>(r.bottom) <= d.dwHeight;
}

// Legacy RGB565 contour operation shared by mirror and ordinary sprite paths.
// Preserve the historical horizontal edge algorithm, but never write the
// optional trailing outline pixel beyond the physical destination row.
inline HRESULT DrawLockedSpriteContourRgb565(Surface* source, Surface* destination,
    const RECT& src, const RECT& dst, DWORD key, WORD color, SpriteContourMode mode) {
    if (!source || !destination || source == destination) return DDERR_INVALIDPARAMS;
    if (destination->IsLost() != DD_OK) return DDERR_SURFACELOST;
    ScopedSpriteSurfaceLock sourceLock(source, DDLOCK_WAIT | DDLOCK_READONLY);
    if (FAILED(sourceLock.Result())) return sourceLock.Result();
    ScopedSpriteSurfaceLock destLock(destination);
    if (FAILED(destLock.Result())) return destLock.Result();
    const auto& sd = sourceLock.Desc();
    const auto& dd = destLock.Desc();
    if (!ValidSpriteRegion(sd, src) || !ValidSpriteRegion(dd, dst) ||
        src.right - src.left != dst.right - dst.left ||
        src.bottom - src.top != dst.bottom - dst.top) return DDERR_INVALIDRECT;

    const LONG width = src.right - src.left, height = src.bottom - src.top;
    for (LONG y = 0; y < height; ++y) {
        const WORD* p = reinterpret_cast<const WORD*>(
            static_cast<const BYTE*>(sd.lpSurface) + static_cast<size_t>(src.top + y) * sd.lPitch) + src.left;
        WORD* q = reinterpret_cast<WORD*>(
            static_cast<BYTE*>(dd.lpSurface) + static_cast<size_t>(dst.top + y) * dd.lPitch) + dst.left;
        bool inside = false;
        for (LONG x = 0; x < width; ++x) {
            if (mode == SpriteContourMode::EraseKey) {
                if (p[x] == key) q[x] = 0;
                continue;
            }
            if (mode == SpriteContourMode::CopyAndOutline && p[x] != key) q[x] = p[x];
            if (x < width - 2) {
                if (p[x+1] != key && p[x+2] != key && !inside) {
                    q[x] = color;
                    inside = true;
                } else if (p[x] == key && inside) {
                    q[x] = color;
                    inside = false;
                }
            } else if (inside) {
                if (static_cast<unsigned long long>(dst.left) + x + 1 < dd.dwWidth) q[x+1] = color;
                inside = false;
            }
        }
    }
    return DD_OK;
}
} }
#endif
