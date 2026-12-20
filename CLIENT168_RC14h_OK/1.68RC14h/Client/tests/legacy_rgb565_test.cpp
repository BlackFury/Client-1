#include "LegacyRgb565Surface.h"
#include "RustSpriteBlend.h"
#include <cassert>
#include <cstdio>

using namespace t5c::render;

int main() {
    DDSURFACEDESC desc = {};
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_CKSRCBLT;
    desc.ddsCaps.dwCaps = DDSCAPS_VIDEOMEMORY;
    desc.dwWidth = 19;
    desc.dwHeight = 7;
    SetGameRgb565(desc);
    assert(desc.dwSize == sizeof(desc) && desc.dwWidth == 19 && desc.dwHeight == 7);
    assert((desc.dwFlags & (DDSD_CAPS | DDSD_PIXELFORMAT | DDSD_CKSRCBLT)) ==
        (DDSD_CAPS | DDSD_PIXELFORMAT | DDSD_CKSRCBLT));
    assert((desc.ddsCaps.dwCaps & (DDSCAPS_SYSTEMMEMORY | DDSCAPS_OFFSCREENPLAIN)) ==
        (DDSCAPS_SYSTEMMEMORY | DDSCAPS_OFFSCREENPLAIN));
    assert(!(desc.ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY));
    assert(desc.ddpfPixelFormat.dwSize == sizeof(DDPIXELFORMAT));
    assert(IsGameRgb565(desc.ddpfPixelFormat));
    DDPIXELFORMAT wrong = desc.ddpfPixelFormat;
    wrong.dwRGBBitCount = 32;
    assert(!IsGameRgb565(wrong));
    wrong = desc.ddpfPixelFormat;
    wrong.dwFlags |= DDPF_ALPHAPIXELS;
    assert(!IsGameRgb565(wrong));
    std::puts("Win32 RGB565 descriptor contract passed.");

    // Exercise the real i686 C ABI even when the runner has no display.
    const unsigned char pixels[] = {0, 248, 224, 7};
    unsigned char result[] = {0, 0, 0x34, 0x12, 0x5a, 0x5a};
    assert(t5c_sprite_blend_rgb565(pixels, 4, 4, result, 4, 4, 2, 1, 128, 0x07e0) == 1);
    assert(result[0] == 0 && result[1] == 120);
    assert(result[2] == 0x34 && result[3] == 0x12 && result[4] == 0x5a && result[5] == 0x5a);
    unsigned char regionBytes[24] = {};
    DDSURFACEDESC regionDesc = {};
    regionDesc.lpSurface = regionBytes;
    regionDesc.dwWidth = 3;
    regionDesc.dwHeight = 3;
    regionDesc.lPitch = 8;
    unsigned char* start = NULL;
    size_t span = 0;
    assert(SpriteRegion(regionDesc, 1, 1, 2, 2, start, span));
    assert(start == regionBytes + 10 && span == 12);
    assert(!SpriteRegion(regionDesc, 2, 1, 2, 2, start, span));
    assert(!SpriteRegion(regionDesc, -1, 1, 2, 2, start, span));
    std::puts("Win32 Rust sprite C ABI and clipped region contract passed.");

    // Real allocation and lock test, if the CI runner offers a display driver.
    // The descriptor assertions above always run, even on a headless runner.
    LPDIRECTDRAW dd = NULL;
    if (FAILED(DirectDrawCreate(NULL, &dd, NULL))) {
        std::puts("DirectDraw runtime smoke skipped: no driver.");
        return 0;
    }
    HRESULT hr = dd->SetCooperativeLevel(NULL, DDSCL_NORMAL);
    DDSURFACEDESC desktop = {};
    desktop.dwSize = sizeof(desktop);
    if (FAILED(hr) || FAILED(dd->GetDisplayMode(&desktop))) {
        std::puts("DirectDraw runtime smoke skipped: no accessible display mode.");
        dd->Release();
        return 0;
    }
    std::printf("DirectDraw desktop format: %lu bpp.\n",
        static_cast<unsigned long>(desktop.ddpfPixelFormat.dwRGBBitCount));
    LPDIRECTDRAWSURFACE surface = NULL;
    hr = dd->CreateSurface(&desc, &surface, NULL);
    if (FAILED(hr)) {
        // A genuine runtime allocation failure is important diagnostic evidence.
        std::printf("RGB565 allocation failed: HRESULT=0x%08lX\n", static_cast<unsigned long>(hr));
        dd->Release();
        return 1;
    }
    DDPIXELFORMAT actual = {};
    actual.dwSize = sizeof(actual);
    assert(SUCCEEDED(surface->GetPixelFormat(&actual)) && IsGameRgb565(actual));
    DDSURFACEDESC locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(surface->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    assert(locked.lpSurface && locked.lPitch >= 38);
    WORD* first = static_cast<WORD*>(locked.lpSurface);
    first[0] = 0xf800;
    first[1] = 0x07e0;
    first[2] = 0x001f;
    assert(SUCCEEDED(surface->Unlock(locked.lpSurface)));
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(surface->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    first = static_cast<WORD*>(locked.lpSurface);
    assert(first[0] == 0xf800 && first[1] == 0x07e0 && first[2] == 0x001f);
    assert(SUCCEEDED(surface->Unlock(locked.lpSurface)));
    // The sprites and backbuffer must also be able to blit between matching
    // system-memory surfaces on a desktop with a potentially different format.
    LPDIRECTDRAWSURFACE other = NULL;
    assert(SUCCEEDED(dd->CreateSurface(&desc, &other, NULL)) && other);
    assert(SUCCEEDED(other->Blt(NULL, surface, NULL, DDBLT_WAIT, NULL)));
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(other->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    first = static_cast<WORD*>(locked.lpSurface);
    assert(first[0] == 0xf800 && first[1] == 0x07e0 && first[2] == 0x001f);
    assert(SUCCEEDED(other->Unlock(locked.lpSurface)));
    // Call the exact adapter used by Sprite and CV2Sprite on real surfaces.
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(other->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    WORD* row = reinterpret_cast<WORD*>(static_cast<unsigned char*>(locked.lpSurface) + 2 * locked.lPitch);
    row[2] = 0x55aa;
    row[3] = 0;
    row[4] = 0x1234;
    row[5] = 0;
    row[6] = 0;
    row[7] = 0x55aa;
    assert(SUCCEEDED(other->Unlock(locked.lpSurface)));
    RECT clipped = {0, 0, 3, 1};
    assert(SUCCEEDED(BlendLockedSpriteRgb565(surface, other, 3, 2, clipped, 128, 0x07e0, 16)));
    RECT single = {0, 0, 1, 1};
    assert(SUCCEEDED(BlendLockedSpriteRgb565(surface, other, 6, 2, single, 128, 0xffff, 16)));
    assert(FAILED(BlendLockedSpriteRgb565(surface, other, 19, 2, single, 128, 0xffff, 16)));
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(other->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    row = reinterpret_cast<WORD*>(static_cast<unsigned char*>(locked.lpSurface) + 2 * locked.lPitch);
    assert(row[2] == 0x55aa && row[3] == 0x7800 && row[4] == 0x1234 &&
        row[5] == 0x000f && row[6] == 0x7800 && row[7] == 0x55aa);
    assert(SUCCEEDED(other->Unlock(locked.lpSurface)));
    std::puts("DirectDraw surfaces -> C++ lock/clip adapter -> Rust alpha blend passed.");
    other->Release();
    surface->Release();
    dd->Release();
    std::puts("DirectDraw RGB565 offscreen allocation, lock/unlock and blit passed.");
    return 0;
}
