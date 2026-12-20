#ifndef T5C_NATIVE_RGB565_SURFACE_H
#define T5C_NATIVE_RGB565_SURFACE_H

#include <windows.h>
#include <ddraw.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include "LegacyRgb565Surface.h"
#include "RenderLaunch.h"

// The bridge keeps the existing IDirectDrawSurface calling convention, but
// has no DirectDraw object inside it. The CPU allocation and drawing are Rust;
// a DIB is allocated only for surfaces that actually need a Win32 HDC.
struct T5cSurfaceView {
    unsigned char* data;
    size_t len, width, height, pitch;
};
struct T5cOwnedSurface {
    T5cSurfaceView view;
    size_t capacity;
};
struct T5cSurfaceRect { int32_t left, top, right, bottom; };
struct T5cSurfaceBlit { uint32_t flags, keyLow, keyHigh; };
static_assert(sizeof(T5cSurfaceView)==5*sizeof(size_t),"surface view ABI");
static_assert(sizeof(T5cSurfaceRect)==16 && sizeof(T5cSurfaceBlit)==12,"surface rect ABI");

extern "C" int __cdecl t5c_surface_alloc_rgb565(size_t width,size_t height,T5cOwnedSurface* out);
extern "C" void __cdecl t5c_surface_free_rgb565(T5cOwnedSurface* owned);
extern "C" int __cdecl t5c_surface_fill_rgb565(const T5cSurfaceView* dest,const T5cSurfaceRect* rect,uint32_t color);
extern "C" int __cdecl t5c_surface_blit_rgb565(const T5cSurfaceView* src,const T5cSurfaceView* dest,
    const T5cSurfaceRect* sr,const T5cSurfaceRect* dr,const T5cSurfaceBlit* params);

namespace t5c {
namespace render {

inline T5cSurfaceRect SurfaceRectOf(const RECT& r) {
    return {static_cast<int32_t>(r.left),static_cast<int32_t>(r.top),
        static_cast<int32_t>(r.right),static_cast<int32_t>(r.bottom)};
}
inline T5cSurfaceRect FullSurfaceRect(const T5cSurfaceView& v) {
    return {0,0,static_cast<int32_t>(v.width),static_cast<int32_t>(v.height)};
}

// Historically locks can be nested on different surfaces on one thread.
// Serialize CPU surface access across threads with one recursive lock, avoiding
// cross-thread A->B/B->A lock inversions. Lock/Unlock and GetDC/ReleaseDC retain
// the lock for the caller's borrow; synchronous Blt uses a scoped borrow.
inline std::recursive_mutex& NativeSurfaceMutex() {
    static std::recursive_mutex mutex;
    return mutex;
}

class NativeRgb565Surface final : public IDirectDrawSurface {
public:
    static HRESULT Create(const DDSURFACEDESC& requested, LPDIRECTDRAWSURFACE* out, IUnknown* outer) {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        if (!(requested.dwFlags & DDSD_WIDTH) || !(requested.dwFlags & DDSD_HEIGHT) ||
            !requested.dwWidth || !requested.dwHeight ||
            (requested.ddsCaps.dwCaps & (DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX)))
            return DDERR_INVALIDPARAMS;
        NativeRgb565Surface* s = new (std::nothrow) NativeRgb565Surface();
        if (!s) return E_OUTOFMEMORY;
        if (!t5c_surface_alloc_rgb565(requested.dwWidth,requested.dwHeight,&s->owned_)) {
            s->Release();
            return E_OUTOFMEMORY;
        }
        s->view_ = s->owned_.view;
        s->desc_ = requested;
        SetGameRgb565(s->desc_);
        s->desc_.dwSize = sizeof(DDSURFACEDESC);
        s->desc_.dwFlags |= DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_LPSURFACE;
        s->desc_.lPitch = static_cast<LONG>(s->view_.pitch);
        s->desc_.lpSurface = s->view_.data;
        if (requested.dwFlags & DDSD_CKSRCBLT) {
            s->hasKey_ = true;
            s->key_ = requested.ddckCKSrcBlt;
        }
        *out = s;
        return DD_OK;
    }

    STDMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (IsEqualGUID(riid, IID_IUnknown) || IsEqualGUID(riid, IID_IDirectDrawSurface)) {
            *out = static_cast<IDirectDrawSurface*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG n=static_cast<ULONG>(InterlockedDecrement(&refs_));
        if (!n) delete this;
        return n;
    }

    STDMETHODIMP GetSurfaceDesc(LPDDSURFACEDESC out) override {
        if (!out || out->dwSize != sizeof(DDSURFACEDESC)) return DDERR_INVALIDPARAMS;
        std::lock_guard<std::recursive_mutex> guard(NativeSurfaceMutex());
        *out=desc_;
        // The physical address is valid only for a Lock; never expose stale
        // pointers if the surface is later promoted to a DIB for GDI text.
        out->dwFlags &= ~DDSD_LPSURFACE;
        out->lpSurface=nullptr;
        return DD_OK;
    }
    STDMETHODIMP GetPixelFormat(LPDDPIXELFORMAT out) override {
        if (!out || out->dwSize != sizeof(DDPIXELFORMAT)) return DDERR_INVALIDPARAMS;
        *out=desc_.ddpfPixelFormat;
        return DD_OK;
    }
    STDMETHODIMP GetCaps(LPDDSCAPS caps) override {
        if (!caps) return DDERR_INVALIDPARAMS;
        *caps=desc_.ddsCaps;
        return DD_OK;
    }
    STDMETHODIMP SetColorKey(DWORD flags, LPDDCOLORKEY key) override {
        if (flags != DDCKEY_SRCBLT) return DDERR_UNSUPPORTED;
        std::lock_guard<std::recursive_mutex> guard(NativeSurfaceMutex());
        hasKey_=key!=nullptr;
        if (key) {
            key_=*key;
            desc_.ddckCKSrcBlt=*key;
            desc_.dwFlags |= DDSD_CKSRCBLT;
        } else {
            desc_.dwFlags &= ~DDSD_CKSRCBLT;
        }
        return DD_OK;
    }
    STDMETHODIMP GetColorKey(DWORD flags, LPDDCOLORKEY key) override {
        if (flags != DDCKEY_SRCBLT) return DDERR_UNSUPPORTED;
        if (!key) return DDERR_INVALIDPARAMS;
        std::lock_guard<std::recursive_mutex> guard(NativeSurfaceMutex());
        if (!hasKey_) return DDERR_NOCOLORKEY;
        *key=key_;
        return DD_OK;
    }

    STDMETHODIMP Lock(LPRECT rect, LPDDSURFACEDESC out, DWORD flags, HANDLE event) override {
        if (!out || out->dwSize!=sizeof(DDSURFACEDESC) || event) return DDERR_INVALIDPARAMS;
        std::unique_lock<std::recursive_mutex> guard(NativeSurfaceMutex(),std::defer_lock);
        if (flags & DDLOCK_WAIT) guard.lock();
        else if (!guard.try_lock()) return DDERR_SURFACEBUSY;
        if (locked_ || dcBorrowed_) return DDERR_SURFACEBUSY;
        RECT r={0,0,static_cast<LONG>(view_.width),static_cast<LONG>(view_.height)};
        if (rect) r=*rect;
        if (r.left<0 || r.top<0 || r.right<=r.left || r.bottom<=r.top ||
            r.right>static_cast<LONG>(view_.width) || r.bottom>static_cast<LONG>(view_.height))
            return DDERR_INVALIDRECT;
        *out=desc_;
        // DirectDraw returns the full pitch even for a sub-rectangle lock.
        out->dwWidth=static_cast<DWORD>(r.right-r.left);
        out->dwHeight=static_cast<DWORD>(r.bottom-r.top);
        out->lpSurface=view_.data+static_cast<size_t>(r.top)*view_.pitch+static_cast<size_t>(r.left)*2;
        out->dwFlags |= DDSD_LPSURFACE;
        locked_=true;
        lockPointer_=out->lpSurface;
        guard.release();
        return DD_OK;
    }
    STDMETHODIMP Unlock(LPVOID data) override {
        std::unique_lock<std::recursive_mutex> guard(NativeSurfaceMutex(),std::try_to_lock);
        if (!guard.owns_lock() || !locked_) return DDERR_NOTLOCKED;
        if (data && data!=lockPointer_) return DDERR_INVALIDPARAMS;
        locked_=false;
        lockPointer_=nullptr;
        // Release the borrow held by Lock; guard releases its own acquisition.
        NativeSurfaceMutex().unlock();
        return DD_OK;
    }
    STDMETHODIMP GetDC(HDC* out) override {
        if (!out) return DDERR_INVALIDPARAMS;
        *out=nullptr;
        std::unique_lock<std::recursive_mutex> guard(NativeSurfaceMutex());
        if (locked_ || dcBorrowed_) return DDERR_SURFACEBUSY;
        HRESULT hr=PromoteToDib();
        if (FAILED(hr)) return hr;
        dcSaved_=SaveDC(dc_);
        if (!dcSaved_) return E_FAIL;
        dcBorrowed_=true;
        *out=dc_;
        guard.release();
        return DD_OK;
    }
    STDMETHODIMP ReleaseDC(HDC dc) override {
        std::unique_lock<std::recursive_mutex> guard(NativeSurfaceMutex(),std::try_to_lock);
        if (!guard.owns_lock() || !dcBorrowed_ || dc!=dc_) return DDERR_INVALIDPARAMS;
        GdiFlush();
        const BOOL restored=RestoreDC(dc_,dcSaved_);
        dcSaved_=0;
        dcBorrowed_=false;
        NativeSurfaceMutex().unlock();
        return restored ? DD_OK : E_FAIL;
    }

    STDMETHODIMP Blt(LPRECT destRect, LPDIRECTDRAWSURFACE src, LPRECT sourceRect,
                     DWORD flags, LPDDBLTFX fx) override {
        // Only these flags are used by the current client. Reject others rather
        // than silently emulating unsupported DirectDraw operations.
        const DWORD supported=DDBLT_WAIT | DDBLT_COLORFILL | DDBLT_DDFX | DDBLT_KEYSRC |
            DDBLT_KEYSRCOVERRIDE;
        if (flags & ~supported) { TraceUnsupported("Blt flags",flags); return DDERR_UNSUPPORTED; }
        std::unique_lock<std::recursive_mutex> guard(NativeSurfaceMutex(),std::defer_lock);
        if (flags & DDBLT_WAIT) guard.lock();
        else if (!guard.try_lock()) return DDERR_SURFACEBUSY;
        if (locked_ || dcBorrowed_) return DDERR_SURFACEBUSY;
        T5cSurfaceRect dr=destRect ? SurfaceRectOf(*destRect) : FullSurfaceRect(view_);
        if (flags & DDBLT_COLORFILL) {
            if (!fx || fx->dwSize!=sizeof(DDBLTFX) || src) return DDERR_INVALIDPARAMS;
            return t5c_surface_fill_rgb565(&view_,&dr,fx->dwFillColor) ? DD_OK : DDERR_INVALIDRECT;
        }
        if (!src) return DDERR_INVALIDPARAMS;
        T5cSurfaceBlit p={};
        if (flags & DDBLT_DDFX) {
            if (!fx || fx->dwSize!=sizeof(DDBLTFX)) return DDERR_INVALIDPARAMS;
            const DWORD effects=DDBLTFX_MIRRORLEFTRIGHT | DDBLTFX_MIRRORUPDOWN;
            if (fx->dwDDFX & ~effects) { TraceUnsupported("Blt effects",fx->dwDDFX); return DDERR_UNSUPPORTED; }
            if (fx->dwDDFX & DDBLTFX_MIRRORLEFTRIGHT) p.flags|=1;
            if (fx->dwDDFX & DDBLTFX_MIRRORUPDOWN) p.flags|=2;
        }
        if (flags & (DDBLT_KEYSRC | DDBLT_KEYSRCOVERRIDE)) {
            DDCOLORKEY key={};
            if (flags & DDBLT_KEYSRCOVERRIDE) {
                if (!fx || fx->dwSize!=sizeof(DDBLTFX)) return DDERR_INVALIDPARAMS;
                key=fx->ddckSrcColorkey;
            } else {
                HRESULT hr=src->GetColorKey(DDCKEY_SRCBLT,&key);
                if (FAILED(hr)) return hr;
            }
            p.flags|=4;
            p.keyLow=key.dwColorSpaceLowValue;
            p.keyHigh=key.dwColorSpaceHighValue;
        }
        if (src==static_cast<IDirectDrawSurface*>(this)) {
            T5cSurfaceRect sr=sourceRect ? SurfaceRectOf(*sourceRect) : FullSurfaceRect(view_);
            const int ok=t5c_surface_blit_rgb565(&view_,&view_,&sr,&dr,&p);
            if (ok) TraceBlit();
            return ok ? DD_OK : DDERR_INVALIDRECT;
        }
        // Borrow via the legacy interface, even if a diagnostic caller hands
        // us a genuine DirectDraw source. Never pass our surface into a native
        // DirectDraw Blt. Every in-game allocation uses the same factory.
        DDPIXELFORMAT format={};
        format.dwSize=sizeof(format);
        if (FAILED(src->GetPixelFormat(&format)) || !IsGameRgb565(format))
            return DDERR_INVALIDPIXELFORMAT;
        DDSURFACEDESC d={};
        d.dwSize=sizeof(d);
        HRESULT hr=src->Lock(nullptr,&d,DDLOCK_WAIT | DDLOCK_READONLY,nullptr);
        if (FAILED(hr)) return hr;
        int ok=0;
        if (d.lpSurface && d.lPitch>0 && d.dwWidth && d.dwHeight &&
            static_cast<unsigned long long>(d.dwWidth)*2<=static_cast<unsigned long long>(d.lPitch)) {
            const unsigned long long bytes=static_cast<unsigned long long>(d.dwHeight-1)*d.lPitch+
                static_cast<unsigned long long>(d.dwWidth)*2;
            if (bytes<=static_cast<size_t>(-1)/2) {
                const T5cSurfaceView v={static_cast<unsigned char*>(d.lpSurface),
                    static_cast<size_t>(bytes),d.dwWidth,d.dwHeight,static_cast<size_t>(d.lPitch)};
                T5cSurfaceRect sr=sourceRect ? SurfaceRectOf(*sourceRect) : FullSurfaceRect(v);
                ok=t5c_surface_blit_rgb565(&v,&view_,&sr,&dr,&p);
            }
        }
        const HRESULT unlocked=src->Unlock(d.lpSurface);
        if (FAILED(unlocked)) return unlocked;
        if (ok) TraceBlit();
        return ok ? DD_OK : DDERR_INVALIDRECT;
    }

    STDMETHODIMP BltFast(DWORD x, DWORD y, LPDIRECTDRAWSURFACE src, LPRECT sourceRect, DWORD flags) override {
        if (!src || (flags & ~(DDBLTFAST_WAIT | DDBLTFAST_SRCCOLORKEY))) return DDERR_UNSUPPORTED;
        DDSURFACEDESC sd={};
        sd.dwSize=sizeof(sd);
        HRESULT hr=src->GetSurfaceDesc(&sd);
        if (FAILED(hr)) return hr;
        RECT sr=sourceRect ? *sourceRect : RECT{0,0,static_cast<LONG>(sd.dwWidth),static_cast<LONG>(sd.dwHeight)};
        // The historical DWORD API is sometimes called with signed coords.
        const LONG left=static_cast<LONG>(x), top=static_cast<LONG>(y);
        const long long right=static_cast<long long>(left)+static_cast<long long>(sr.right)-sr.left;
        const long long bottom=static_cast<long long>(top)+static_cast<long long>(sr.bottom)-sr.top;
        if (right>MAXLONG || right<(-MAXLONG-1LL) || bottom>MAXLONG || bottom<(-MAXLONG-1LL))
            return DDERR_INVALIDRECT;
        RECT dr={left,top,static_cast<LONG>(right),static_cast<LONG>(bottom)};
        return Blt(&dr,src,&sr,(flags & DDBLTFAST_WAIT ? DDBLT_WAIT : 0) |
            (flags & DDBLTFAST_SRCCOLORKEY ? DDBLT_KEYSRC : 0),nullptr);
    }

    STDMETHODIMP IsLost() override { return DD_OK; }
    STDMETHODIMP Restore() override { return DD_OK; }
    STDMETHODIMP GetBltStatus(DWORD) override { return DD_OK; }
    STDMETHODIMP GetFlipStatus(DWORD) override { return DD_OK; }

    // Offscreen software surfaces do not have a flip chain, overlay, palette
    // or hardware clipper. These are deliberately unsupported.
    STDMETHODIMP AddAttachedSurface(LPDIRECTDRAWSURFACE) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP AddOverlayDirtyRect(LPRECT) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP BltBatch(LPDDBLTBATCH,DWORD,DWORD) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP DeleteAttachedSurface(DWORD,LPDIRECTDRAWSURFACE) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP EnumAttachedSurfaces(LPVOID,LPDDENUMSURFACESCALLBACK) override { return DD_OK; }
    STDMETHODIMP EnumOverlayZOrders(DWORD,LPVOID,LPDDENUMSURFACESCALLBACK) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP Flip(LPDIRECTDRAWSURFACE,DWORD) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP GetAttachedSurface(LPDDSCAPS,LPDIRECTDRAWSURFACE* out) override { if(out)*out=nullptr; return DDERR_NOTFOUND; }
    STDMETHODIMP GetClipper(LPDIRECTDRAWCLIPPER* out) override { if(out)*out=nullptr; return DDERR_NOCLIPPERATTACHED; }
    STDMETHODIMP GetOverlayPosition(LPLONG,LPLONG) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP GetPalette(LPDIRECTDRAWPALETTE* out) override { if(out)*out=nullptr; return DDERR_NOPALETTEATTACHED; }
    STDMETHODIMP Initialize(LPDIRECTDRAW,LPDDSURFACEDESC) override { return DDERR_ALREADYINITIALIZED; }
    STDMETHODIMP SetClipper(LPDIRECTDRAWCLIPPER) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP SetOverlayPosition(LONG,LONG) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP SetPalette(LPDIRECTDRAWPALETTE) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP UpdateOverlay(LPRECT,LPDIRECTDRAWSURFACE,LPRECT,DWORD,LPDDOVERLAYFX) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP UpdateOverlayDisplay(DWORD) override { return DDERR_UNSUPPORTED; }
    STDMETHODIMP UpdateOverlayZOrder(DWORD,LPDIRECTDRAWSURFACE) override { return DDERR_UNSUPPORTED; }

private:
    static void TraceBlit() {
        static volatile LONG traced=0;
        if (InterlockedCompareExchange(&traced,1,0)==0)
            TraceRenderLaunch("surface","native RGB565 Rust blit active");
    }
    static void TraceUnsupported(const char* operation,DWORD flags) {
        static volatile LONG traced=0;
        if (InterlockedIncrement(&traced)<=8) {
            char msg[128]={};
            sprintf_s(msg,sizeof(msg),"native RGB565 unsupported %s: 0x%08lX",operation,
                static_cast<unsigned long>(flags));
            TraceRenderLaunch("surface",msg);
        }
    }

    NativeRgb565Surface()=default;
    ~NativeRgb565Surface() {
        if (dc_) {
            if (oldBitmap_) SelectObject(dc_,oldBitmap_);
            DeleteDC(dc_);
        }
        if (bitmap_) DeleteObject(bitmap_);
        t5c_surface_free_rgb565(&owned_);
    }
    HRESULT PromoteToDib() {
        if (dc_) return DD_OK;
        struct { BITMAPINFOHEADER header; DWORD masks[3]; } info={};
        info.header.biSize=sizeof(info.header);
        info.header.biWidth=static_cast<LONG>(view_.width);
        info.header.biHeight=-static_cast<LONG>(view_.height);
        info.header.biPlanes=1;
        info.header.biBitCount=16;
        info.header.biCompression=BI_BITFIELDS;
        info.header.biSizeImage=static_cast<DWORD>(view_.len);
        info.masks[0]=0xf800; info.masks[1]=0x07e0; info.masks[2]=0x001f;
        HDC dc=CreateCompatibleDC(nullptr);
        if (!dc) return E_OUTOFMEMORY;
        void* bits=nullptr;
        HBITMAP bitmap=CreateDIBSection(dc,reinterpret_cast<const BITMAPINFO*>(&info),
            DIB_RGB_COLORS,&bits,nullptr,0);
        if (!bitmap || !bits) {
            if(bitmap) DeleteObject(bitmap);
            DeleteDC(dc);
            return E_OUTOFMEMORY;
        }
        HGDIOBJ old=SelectObject(dc,bitmap);
        if (!old || old==HGDI_ERROR) {
            DeleteObject(bitmap);
            DeleteDC(dc);
            return E_FAIL;
        }
        // Top-down 16-bit DIB rows have the same four-byte alignment as Rust.
        memcpy(bits,view_.data,view_.len);
        t5c_surface_free_rgb565(&owned_);
        view_.data=static_cast<unsigned char*>(bits);
        desc_.lpSurface=bits;
        bitmap_=bitmap;
        oldBitmap_=old;
        dc_=dc;
        static volatile LONG traced=0;
        if (InterlockedCompareExchange(&traced,1,0)==0)
            TraceRenderLaunch("surface","native RGB565 GDI text surface active");
        return DD_OK;
    }

    volatile LONG refs_=1;
    T5cOwnedSurface owned_={};
    T5cSurfaceView view_={};
    DDSURFACEDESC desc_={};
    DDCOLORKEY key_={};
    bool hasKey_=false;
    bool locked_=false,dcBorrowed_=false;
    LPVOID lockPointer_=nullptr;
    HDC dc_=nullptr;
    HBITMAP bitmap_=nullptr;
    HGDIOBJ oldBitmap_=nullptr;
    int dcSaved_=0;
};

} // namespace render
} // namespace t5c
#endif
