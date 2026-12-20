#include "LegacyRgb565Surface.h"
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
    other->Release();
    surface->Release();
    dd->Release();
    std::puts("DirectDraw RGB565 offscreen allocation, lock/unlock and blit passed.");
    return 0;
}
