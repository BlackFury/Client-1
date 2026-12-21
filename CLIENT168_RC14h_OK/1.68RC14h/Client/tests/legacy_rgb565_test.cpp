#include "LegacyRgb565Surface.h"
#include "RustSpriteBlend.h"
#include "RustSpriteGlow.h"
#include "RustSpriteNck.h"
#include "RustNckDraw.h"
#include "NativeRgb565Surface.h"
#include "SpriteSurfaceContour.h"
#include <thread>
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
    const SpriteGlowChannels channels = {{0xf800, 0x07e0, 0x001f}, {3, 2, 3}, {11, 5, 0}};
    unsigned char glowAbi[] = {224, 7, 0x5a, 0x5a};
    assert(t5c_sprite_glow_rgb16(pixels, 4, 4, 2, 1, 0, 0, 1, 1,
        glowAbi, 2, 4, 0, 0, 0, &channels) == 1);
    assert(glowAbi[0] == 224 && glowAbi[1] == 255 && glowAbi[2] == 0x5a && glowAbi[3] == 0x5a);
    std::puts("Win32 Rust sprite glow C ABI passed.");

    // The database's new C ABI: indexed rows with padding, shadows and transparency.
    const unsigned char nck[] = {
        1, 0, 0, 2, 0, 11, 12, 1, 3, 0, 1, 0, 1, 2,
        0, 0, 1, 1, 1, 1, 5, 0, 0, 1, 0, 22, 0};
    unsigned char nckOutput[18];
    for (auto& pixel : nckOutput) pixel = 0xaa;
    assert(t5c_nck_unpack_indexed(nck, sizeof(nck), nckOutput, sizeof(nckOutput), 6, 2, 99) == 1);
    const unsigned char nckExpected[] = {
        99, 11, 12, 0, 99, 0, 99, 99, 0, 99, 0, 99, 0, 22, 99, 99, 0xaa, 0xaa};
    for (size_t i = 0; i < sizeof(nckExpected); ++i) assert(nckOutput[i] == nckExpected[i]);
    assert(t5c_nck_unpack_indexed(nck, sizeof(nck) - 1, nckOutput, sizeof(nckOutput), 6, 2, 99) == 0);
    for (size_t i = 0; i < sizeof(nckExpected); ++i) assert(nckOutput[i] == nckExpected[i]);
    std::puts("Win32 Rust NCK indexed decoder C ABI passed.");

    // Real C ABI for both drawing directions; pitch padding and neighbors survive.
    const unsigned char directNck[] = {1, 0, 0, 3, 0, 1, 2, 3, 0};
    unsigned char nckPalette[256 * 3] = {};
    nckPalette[3] = 255; nckPalette[7] = 255; nckPalette[11] = 255;
    NckDrawParams nckParams = {1, 0, 0, 6, 0, 2, 1, 0, 0, {3, 2, 3}, {11, 5, 0}};
    unsigned char nckDraw[32];
    for (auto& pixel : nckDraw) pixel = 0x5a;
    assert(t5c_nck_draw_rgb16(directNck, sizeof(directNck), nckPalette, sizeof(nckPalette),
        nckDraw, sizeof(nckDraw), 7, 2, 16, &nckParams) == 2);
    assert(nckDraw[4] == 0 && nckDraw[5] == 0xf8 && nckDraw[6] == 0xe0 && nckDraw[7] == 0x07 &&
        nckDraw[8] == 0x1f && nckDraw[9] == 0 && nckDraw[2] == 0x5a && nckDraw[14] == 0x5a);
    nckParams.anchorX = 7;
    nckParams.anchorY = 1;
    nckParams.flags = NckMirror;
    assert(t5c_nck_draw_rgb16(directNck, sizeof(directNck), nckPalette, sizeof(nckPalette),
        nckDraw, sizeof(nckDraw), 7, 2, 16, &nckParams) == 2);
    assert(nckDraw[26] == 0 && nckDraw[27] == 0xf8 && nckDraw[24] == 0xe0 && nckDraw[25] == 0x07 &&
        nckDraw[22] == 0x1f && nckDraw[23] == 0 && nckDraw[28] == 0x5a && nckDraw[30] == 0x5a);
    std::puts("Win32 Rust NCK normal/mirror drawing C ABI passed.");

    // The new software allocation path does not create any DirectDraw object.
    // Test the same compatibility interface used by the real client.
    DDSURFACEDESC nativeDesc=desc;
    nativeDesc.dwWidth=5; nativeDesc.dwHeight=4;
    LPDIRECTDRAWSURFACE nativeSource=nullptr, nativeDest=nullptr;
    assert(SUCCEEDED(NativeRgb565Surface::Create(nativeDesc,&nativeSource,nullptr)));
    assert(SUCCEEDED(NativeRgb565Surface::Create(nativeDesc,&nativeDest,nullptr)));
    DDPIXELFORMAT nativeFormat={}; nativeFormat.dwSize=sizeof(nativeFormat);
    assert(SUCCEEDED(nativeSource->GetPixelFormat(&nativeFormat)) && IsGameRgb565(nativeFormat));
    DDSURFACEDESC ns={}; ns.dwSize=sizeof(ns);
    assert(SUCCEEDED(nativeSource->Lock(nullptr,&ns,DDLOCK_WAIT,nullptr)));
    assert(ns.lPitch==12 && ns.dwWidth==5 && ns.dwHeight==4);
    WORD* nrow=static_cast<WORD*>(ns.lpSurface);
    assert(nrow[0]==0 && nrow[4]==0);
    nrow[0]=0xf800; nrow[1]=0x1234; nrow[2]=0x07e0;
    nrow[3]=0x001f; nrow[4]=0x55aa;
    assert(SUCCEEDED(nativeSource->Unlock(ns.lpSurface)));
    DDCOLORKEY nativeKey={0x1234,0x1234};
    assert(SUCCEEDED(nativeSource->SetColorKey(DDCKEY_SRCBLT,&nativeKey)));
    DDBLTFX fill={}; fill.dwSize=sizeof(fill); fill.dwFillColor=0x5a5a;
    assert(SUCCEEDED(nativeDest->Blt(nullptr,nullptr,nullptr,DDBLT_WAIT|DDBLT_COLORFILL,&fill)));
    RECT sr={0,0,5,1};
    assert(SUCCEEDED(nativeDest->BltFast(0,0,nativeSource,&sr,DDBLTFAST_WAIT|DDBLTFAST_SRCCOLORKEY)));
    RECT dr={0,1,5,2};
    DDBLTFX mirrorFx={}; mirrorFx.dwSize=sizeof(mirrorFx); mirrorFx.dwDDFX=DDBLTFX_MIRRORLEFTRIGHT;
    assert(SUCCEEDED(nativeDest->Blt(&dr,nativeSource,&sr,DDBLT_WAIT|DDBLT_DDFX,&mirrorFx)));
    ns={}; ns.dwSize=sizeof(ns);
    assert(SUCCEEDED(nativeDest->Lock(nullptr,&ns,DDLOCK_WAIT,nullptr)));
    nrow=static_cast<WORD*>(ns.lpSurface);
    assert(nrow[0]==0xf800 && nrow[1]==0x5a5a && nrow[2]==0x07e0 && nrow[4]==0x55aa);
    nrow=reinterpret_cast<WORD*>(static_cast<BYTE*>(ns.lpSurface)+ns.lPitch);
    assert(nrow[0]==0x55aa && nrow[1]==0x001f && nrow[2]==0x07e0 && nrow[3]==0x1234 && nrow[4]==0xf800);
    HDC denied=nullptr;
    assert(FAILED(nativeDest->GetDC(&denied)) && !denied);
    assert(SUCCEEDED(nativeDest->Unlock(ns.lpSurface)));
    RECT part={1,0,3,1}, shifted={2,0,4,1};
    assert(SUCCEEDED(nativeDest->Blt(&shifted,nativeDest,&part,DDBLT_WAIT,nullptr)));
    // Lazy GDI promotion preserves existing CPU pixels and shares the same DIB.
    HDC dc=nullptr;
    assert(SUCCEEDED(nativeDest->GetDC(&dc)) && dc);
    assert(SetPixelV(dc,4,3,RGB(255,0,0)));
    assert(SUCCEEDED(nativeDest->ReleaseDC(dc)));
    ns={}; ns.dwSize=sizeof(ns);
    assert(SUCCEEDED(nativeDest->Lock(nullptr,&ns,DDLOCK_WAIT,nullptr)));
    nrow=static_cast<WORD*>(ns.lpSurface);
    assert(nrow[0]==0xf800 && nrow[2]==0x5a5a && nrow[3]==0x07e0);
    nrow=reinterpret_cast<WORD*>(static_cast<BYTE*>(ns.lpSurface)+3*ns.lPitch);
    assert(nrow[4]==0xf800);
    assert(SUCCEEDED(nativeDest->Unlock(ns.lpSurface)));
    // Existing direct sprite renderer works on the new Rust/GDI memory as-is.
    NckDrawParams nativeNckParams={0,2,0,5,0,4,1,0,0,{3,2,3},{11,5,0}};
    assert(SUCCEEDED(DrawLockedNckRgb16(nativeDest,directNck,sizeof(directNck),nckPalette,nativeNckParams)));
    RECT lockRect={1,2,4,3};
    ns={}; ns.dwSize=sizeof(ns);
    assert(SUCCEEDED(nativeDest->Lock(&lockRect,&ns,DDLOCK_WAIT,nullptr)));
    assert(ns.dwWidth==3 && ns.dwHeight==1 && ns.lPitch==12);
    nrow=static_cast<WORD*>(ns.lpSurface);
    assert(nrow[0]==0xf800 && nrow[1]==0x07e0 && nrow[2]==0x001f);
    assert(SUCCEEDED(nativeDest->Unlock(ns.lpSurface)));
    assert(nativeSource->Release()==0);
    assert(nativeDest->Release()==0);
    std::puts("Native Rust RGB565 surfaces: allocation, key, mirror, overlap, GDI and NCK without DirectDraw passed.");

    // Exercise the same alpha, glow and NCK adapters used by the game on
    // real native RGB565 surfaces, with no display driver required.
    LPDIRECTDRAWSURFACE surface = NULL;
    assert(SUCCEEDED(NativeRgb565Surface::Create(desc, &surface, NULL)) && surface);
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
    assert(SUCCEEDED(NativeRgb565Surface::Create(desc, &other, NULL)) && other);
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
    std::puts("Native Rust surfaces -> C++ lock/clip adapter -> Rust alpha blend passed.");

    // Initialize every visible source pixel; the edge lookup is allowed to
    // inspect neighbors outside the clipped rectangle, but never row padding.
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(surface->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    for (DWORD y = 0; y < locked.dwHeight; ++y) {
        row = reinterpret_cast<WORD*>(static_cast<unsigned char*>(locked.lpSurface) + y * locked.lPitch);
        for (DWORD x = 0; x < locked.dwWidth; ++x) row[x] = 0xf800;
        if (y == 1) row[1] = 0;
    }
    assert(SUCCEEDED(surface->Unlock(locked.lpSurface)));
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(other->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    row = reinterpret_cast<WORD*>(static_cast<unsigned char*>(locked.lpSurface) + 3 * locked.lPitch);
    row[6] = 0x55aa;
    row[7] = 0x07e0;
    row[8] = 0x001f;
    row[9] = 0x001f;
    row[10] = 0x1234;
    row[11] = 0x55aa;
    assert(SUCCEEDED(other->Unlock(locked.lpSurface)));
    RECT glowRect = {3, 3, 4, 4};
    assert(SUCCEEDED(GlowLockedSpriteRgb16(surface, other, 7, 3, glowRect, 0, 16, 0, 0, channels)));
    assert(SUCCEEDED(GlowLockedSpriteRgb16(surface, other, 8, 3, glowRect, 0, 16, 2, 0, channels)));
    assert(SUCCEEDED(GlowLockedSpriteRgb16(surface, other, 9, 3, glowRect, 0, 16, 2, 1, channels)));
    RECT transparent = {1, 1, 2, 2};
    assert(SUCCEEDED(GlowLockedSpriteRgb16(surface, other, 10, 3, transparent, 0, 16, 2, 0, channels)));
    RECT outside = {19, 0, 20, 1};
    assert(FAILED(GlowLockedSpriteRgb16(surface, other, 10, 3, outside, 0, 16, 2, 0, channels)));
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(other->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    row = reinterpret_cast<WORD*>(static_cast<unsigned char*>(locked.lpSurface) + 3 * locked.lPitch);
    assert(row[6] == 0x55aa && row[7] == 0xffe0 && row[8] == 0x501f &&
        row[9] == 0xf800 && row[10] == 0x1234 && row[11] == 0x55aa);
    assert(SUCCEEDED(other->Unlock(locked.lpSurface)));
    std::puts("Native Rust surfaces -> C++ lock/clip adapter -> Rust glow passed.");
    // Exercise the same lock adapter used by CV2Sprite on real surfaces.
    nckParams.anchorX = 1;
    nckParams.anchorY = 4;
    nckParams.clipBottom = 7;
    nckParams.flags = 0;
    assert(SUCCEEDED(DrawLockedNckRgb16(other, directNck, sizeof(directNck), nckPalette, nckParams)));
    nckParams.anchorX = 12;
    nckParams.flags = NckMirror;
    assert(SUCCEEDED(DrawLockedNckRgb16(other, directNck, sizeof(directNck), nckPalette, nckParams)));
    locked = {};
    locked.dwSize = sizeof(locked);
    assert(SUCCEEDED(other->Lock(NULL, &locked, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)));
    row = reinterpret_cast<WORD*>(static_cast<unsigned char*>(locked.lpSurface) + 4 * locked.lPitch);
    assert(row[2] == 0xf800 && row[3] == 0x07e0 && row[4] == 0x001f);
    assert(row[10] == 0xf800 && row[9] == 0x07e0 && row[8] == 0x001f);
    assert(SUCCEEDED(other->Unlock(locked.lpSurface)));
    std::puts("Native Rust surfaces -> C++ lock adapter -> Rust NCK normal/mirror passed.");
    // Regression: the mirrored outline used to lock its temporary surface
    // but unlock the original sprite, permanently retaining the global mutex.
    {
        ScopedSpriteSurfaceLock input(surface);
        assert(SUCCEEDED(input.Result()));
        WORD* pixels = static_cast<WORD*>(input.Desc().lpSurface);
        for (DWORD x = 0; x < desc.dwWidth; ++x) pixels[x] = 0;
        pixels[1] = 0x07e0;
        pixels[2] = 0x001f;
        pixels[3] = 0x1234;
    }
    const RECT contour = {0, 0, 19, 1};
    DDBLTFX mirror = {};
    mirror.dwSize = sizeof(mirror);
    mirror.dwDDFX = DDBLTFX_MIRRORLEFTRIGHT;
    DDBLTFX contourFill = {};
    contourFill.dwSize = sizeof(contourFill);
    contourFill.dwFillColor = 0x55aa;
    for (int i = 0; i < 64; ++i) {
        Surface* temporary = nullptr;
        assert(SUCCEEDED(NativeRgb565Surface::Create(desc, &temporary, nullptr)));
        assert(SUCCEEDED(temporary->Blt(nullptr, surface, nullptr, DDBLT_WAIT | DDBLT_DDFX, &mirror)));
        assert(SUCCEEDED(other->Blt(nullptr, nullptr, nullptr, DDBLT_WAIT | DDBLT_COLORFILL, &contourFill)));
        assert(SUCCEEDED(DrawLockedSpriteContourRgb565(temporary, other, contour, contour,
            0, 0xffff, SpriteContourMode::CopyAndOutline)));
        assert(t5c::diagnostics::Read(t5c::diagnostics::State().surfaceBorrows) == 0);
        {
            ScopedSpriteSurfaceLock output(other);
            assert(SUCCEEDED(output.Result()));
            const WORD* pixels = static_cast<const WORD*>(output.Desc().lpSurface);
            assert(pixels[13] == 0x55aa && pixels[14] == 0xffff && pixels[15] == 0x1234 &&
                pixels[16] == 0x001f && pixels[17] == 0x07e0 && pixels[18] == 0xffff);
        }
        // A failed second lock (already borrowed destination) must release
        // the first lock without releasing the caller's existing borrow.
        {
            ScopedSpriteSurfaceLock held(other);
            assert(SUCCEEDED(held.Result()));
            assert(DrawLockedSpriteContourRgb565(temporary, other, contour, contour,
                0, 0xffff, SpriteContourMode::OutlineOnly) == DDERR_SURFACEBUSY);
            assert(t5c::diagnostics::Read(t5c::diagnostics::State().surfaceBorrows) == 1);
        }
        RECT invalid = {-1, 0, 18, 1};
        assert(DrawLockedSpriteContourRgb565(temporary, other, contour, invalid,
            0, 0xffff, SpriteContourMode::CopyAndOutline) == DDERR_INVALIDRECT);
        assert(t5c::diagnostics::Read(t5c::diagnostics::State().surfaceBorrows) == 0);
        assert(temporary->Release() == 0);
        // Verify the global mutex is free from a different thread, even after
        // destroying the mirrored temporary. Nonwaiting Lock avoids test hangs.
        bool acquired = false;
        std::thread worker([&] {
            ScopedSpriteSurfaceLock next(other, 0);
            acquired = SUCCEEDED(next.Result());
        });
        worker.join();
        assert(acquired);
    }
    assert(SUCCEEDED(DrawLockedSpriteContourRgb565(surface, other, contour, contour,
        0, 0xffff, SpriteContourMode::OutlineOnly)));
    assert(SUCCEEDED(DrawLockedSpriteContourRgb565(surface, other, contour, contour,
        0, 0, SpriteContourMode::EraseKey)));
    assert(t5c::diagnostics::Read(t5c::diagnostics::State().surfaceBorrows) == 0);
    std::puts("Mirrored sprite contour: 64 cycles, failed second lock, invalid rectangle and cross-thread acquisition passed.");

    other->Release();
    surface->Release();
    std::puts("Native RGB565 offscreen allocation, lock/unlock and blit passed.");
    return 0;
}
