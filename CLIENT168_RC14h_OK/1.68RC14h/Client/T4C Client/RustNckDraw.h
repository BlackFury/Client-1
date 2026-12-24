#ifndef T5C_RUST_NCK_DRAW_H
#define T5C_RUST_NCK_DRAW_H

#include "RustSpriteNck.h"
#include "RustSpriteBlend.h"

namespace t5c {
namespace render {

struct NckFusedCapture {
    unsigned char* output=nullptr;
    size_t capacity=0;
    NckGpuSprite meta={};
    int status=-1;
    unsigned initializedWidth=0,initializedHeight=0;
    bool alphaShadows=false,wantAlphaShadows=true,wantUnderlay=false,underlay=false;
};

// The native surface owns the memory. All packed-run parsing,
// palette mapping, normal/mirror drawing, shadow and outline pixels are Rust.
inline HRESULT DrawLockedNckRgb16(LPDIRECTDRAWSURFACE surface,
    const BYTE* data, size_t dataLen, const BYTE* palette, const NckDrawParams& params, NckSurfaceLayout* layout=nullptr, NckFusedCapture* capture=nullptr,ShadowLayerView layer={},bool dynamic=false) {
    if (!surface || !data || !dataLen || !palette) return E_INVALIDARG;
    SpriteSurfaceLock lock(surface);
    HRESULT hr = E_FAIL;
    for (int tries = 0; tries != 7; ++tries) {
        hr = lock.Lock();
        if (hr != DDERR_SURFACELOST) break;
        Sleep(5);
        surface->Restore();
    }
    if (FAILED(hr)) return hr;

    const DDSURFACEDESC& desc = lock.Desc();
    unsigned char* dest = NULL;
    size_t span = 0;
    int drawn = 0;
    const bool rgb16 = (desc.dwFlags & DDSD_PIXELFORMAT)
        ? ((desc.ddpfPixelFormat.dwFlags & DDPF_RGB) && desc.ddpfPixelFormat.dwRGBBitCount == 16)
        : IsLegacy16BitSpriteSurface(surface);
    if (rgb16 && SpriteRegion(desc, 0, 0, desc.dwWidth, desc.dwHeight, dest, span)) {
        if (layout) *layout={desc.dwWidth,desc.dwHeight,static_cast<uint32_t>(desc.lPitch),static_cast<uint32_t>(reinterpret_cast<uintptr_t>(dest)&3)};
        const bool shared=layer.cells && layer.width && layer.height &&
            layer.width<=desc.dwWidth && layer.height<=desc.dwHeight;
        if (capture && capture->output) {
            auto captureParams=params;
            const bool initialized=desc.dwWidth<=capture->initializedWidth && desc.dwHeight<=capture->initializedHeight &&
                desc.dwWidth && desc.dwHeight;
            capture->alphaShadows=capture->wantAlphaShadows && !(params.flags&NckMirror) && initialized;
            capture->underlay=capture->wantUnderlay && initialized;
            if (capture->alphaShadows) captureParams.flags|=NckCaptureAlphaShadow;
            if (capture->underlay) captureParams.flags|=NckCaptureUnderlay;
            // Keep the old 4-byte mask contract when no initialized underlay.
            const auto capacity=capture->underlay?capture->capacity:(capture->capacity<512u*512u*4u?capture->capacity:512u*512u*4u);
            capture->status=shared?t5c_nck_draw_capture_layer_rgb16(data,dataLen,palette,256*3,dest,span,
                desc.dwWidth,desc.dwHeight,desc.lPitch,&captureParams,capture->output,capacity,&capture->meta,
                layer.cells,layer.count,layer.width,layer.height,dynamic?1u:0u):t5c_nck_draw_capture_rgb16(data,dataLen,palette,256*3,dest,span,
                desc.dwWidth,desc.dwHeight,desc.lPitch,&captureParams,
                capture->output,capacity,&capture->meta);
        }
        // -1 guarantees the combined path made no writes. Never replay a
        // successful/no-op or malformed (potentially partially written) draw.
        if (capture && capture->status>=0) drawn=capture->status;
        else drawn=shared?t5c_nck_draw_layer_rgb16(data,dataLen,palette,256*3,dest,span,
            desc.dwWidth,desc.dwHeight,desc.lPitch,&params,
            layer.cells,layer.count,layer.width,layer.height,dynamic?1u:0u):t5c_nck_draw_rgb16(data,dataLen,palette,256*3,dest,span,
            desc.dwWidth,desc.dwHeight,desc.lPitch,&params);
    }
    const HRESULT unlocked = lock.Unlock();
    if (FAILED(unlocked)) return unlocked;
    if (!drawn) {
        static volatile LONG tracedError = 0;
        if (InterlockedCompareExchange(&tracedError, 1, 0) == 0)
            TraceRenderLaunch("sprite", "Rust NCK direct draw rejected invalid stream or surface");
        return E_FAIL;
    }
    if (drawn == 2) {
        static volatile LONG tracedNormal = 0, tracedMirror = 0;
        volatile LONG* traced = (params.flags & NckMirror) ? &tracedMirror : &tracedNormal;
        if (InterlockedCompareExchange(traced, 1, 0) == 0)
            TraceRenderLaunch("sprite", (params.flags & NckMirror)
                ? "Rust NCK mirror draw active" : "Rust NCK normal draw active");
    }
    return DD_OK;
}

} // namespace render
} // namespace t5c
#endif
