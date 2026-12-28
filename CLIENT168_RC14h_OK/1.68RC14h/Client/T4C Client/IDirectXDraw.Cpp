#include "pch.h"
#include <windows.h>
#include <stdlib.h>
#include <stdio.h>
#include "IDirectXDraw.h"
#include "WgpuBridge.h"
#include "WorldProbeAbi.h"
#include "LegacyRgb565Surface.h"
#include "NativeRgb565Surface.h"
#include <vector>
#include "PowerDebug.h"
#include "LocalString.h"
#include "App.h"
#include "Global.h"
#include "MacroHandler.h"

extern Global g_Global;


#ifdef _DEBUG
int DebugDC = 0;
#endif

static LPDIRECTDRAWSURFACE lpDXComplexSurface = NULL;
LPDIRECTXDRAW lpDXDirectDraw = NULL;
bool primaryDrawBuffer = true;

// Frame contract backed by the native Rust RGB565 surface and wgpu.
namespace {
class NativeFrameBackend final : public t5c::render::FrameBackend {
public:
    void Bind(IDirectXDraw& draw) {
        owner_ = &draw;
        t5c::render::Frames().Attach(*this);
    }
    void Unbind(IDirectXDraw& draw) {
        if (owner_ != &draw) return;
        t5c::render::Frames().Detach(*this);
        owner_ = nullptr;
    }
    bool ClearBlack() override {
        if (!owner_ || !lpDXComplexSurface) return false;
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0;
        return lpDXComplexSurface->Blt(NULL, NULL, NULL, DDBLT_COLORFILL | DDBLT_WAIT, &fx) == DD_OK;
    }
    void Present() override {
        if (owner_) owner_->Flip();
    }

private:
    IDirectXDraw* owner_ = nullptr;
};
NativeFrameBackend nativeFrames;
WgpuBridge wgpuPresentation;

void ConfigureGameWindow(HWND hwnd) {
    if (t5c::render::ReadLaunchOptions().nativeView) {
        POINT center = {GetSystemMetrics(SM_CXSCREEN)/2, GetSystemMetrics(SM_CYSCREEN)/2};
        const HMONITOR monitor = MonitorFromPoint(center, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info = {};
        info.cbSize = sizeof(info);
        RECT chrome = {0,0,0,0};
        const DWORD style = static_cast<DWORD>(GetWindowLongPtr(hwnd,GWL_STYLE));
        const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtr(hwnd,GWL_EXSTYLE));
        if (monitor && GetMonitorInfoW(monitor,&info) &&
            AdjustWindowRectEx(&chrome,style,FALSE,exStyle)) {
            const int cw = chrome.right-chrome.left, ch = chrome.bottom-chrome.top;
            const int workW = info.rcWork.right-info.rcWork.left;
            const int workH = info.rcWork.bottom-info.rcWork.top;
            const int logicalW = g_Global.GetDisplayW(), logicalH = g_Global.GetDisplayH();
            const auto view = t5c::render::FitOutputViewport(logicalW,logicalH,
                workW-cw < logicalW ? workW-cw : logicalW,
                workH-ch < logicalH ? workH-ch : logicalH);
            if (view.width && view.height) {
                const int w=view.width+cw,h=view.height+ch;
                if (SetWindowPos(hwnd,NULL,info.rcWork.left+(workW-w)/2,
                    info.rcWork.top+(workH-h)/2,w,h,SWP_NOZORDER|SWP_FRAMECHANGED)) {
                    ShowWindow(hwnd,SW_SHOW);
                    return;
                }
            }
        }
    }
   //SetWindowPos(hwnd,NULL,0,0,g_Global.GetDisplayW(),g_Global.GetDisplayH(),SWP_DRAWFRAME); // steph désactivation
   SetWindowPos(hwnd, NULL, (GetSystemMetrics(SM_CXSCREEN) - g_Global.GetScreenW()) / 2, (GetSystemMetrics(SM_CYSCREEN) - g_Global.GetScreenH()) / 4, g_Global.GetDisplayW(), g_Global.GetDisplayH(), SWP_DRAWFRAME); // steph ajout

   ShowWindow(hwnd,SW_SHOW);
   RECT ClientRect;
   GetClientRect(hwnd,&ClientRect);
   SetWindowPos(hwnd,NULL,0,0,2*g_Global.GetDisplayW()-ClientRect.right,2*g_Global.GetDisplayH()-ClientRect.bottom,SWP_NOMOVE);

}

// The software fallback converts the same RGB565 game frame for the desktop.
// If the modern presenter fails, this software path preserves the valid frame
// using a top-down DIB, including surfaces whose source pitch differs.
bool PresentRgb565WithGdi(HWND hwnd, LPDIRECTDRAWSURFACE surface) {
    if (!hwnd || !surface) return false;
    if (IsIconic(hwnd)) return true;
    DDPIXELFORMAT format = {};
    format.dwSize = sizeof(format);
    if (FAILED(surface->GetPixelFormat(&format)) || !t5c::render::IsGameRgb565(format))
        return false;
    RECT rect = {};
    if (!GetClientRect(hwnd, &rect) || rect.right <= 0 || rect.bottom <= 0) return false;
    DDSURFACEDESC desc = {};
    desc.dwSize = sizeof(desc);
    if (FAILED(surface->Lock(NULL, &desc, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)))
        return false;
    bool ok = false;
    t5c::render::Rgb565DibLayout layout = {};
    if (desc.lpSurface && desc.lPitch > 0 &&
        t5c::render::DescribeRgb565Dib(desc.dwWidth, desc.dwHeight,
            static_cast<size_t>(desc.lPitch), layout)) {
        // Always copy when the last source row may lack DIB padding.
        std::vector<unsigned char> packed;
        try {
            packed.resize(layout.byteCount, 0);
            const unsigned char* pixels = static_cast<const unsigned char*>(desc.lpSurface);
            for (size_t y = 0; y < desc.dwHeight; ++y)
                memcpy(packed.data() + y * layout.pitch,
                    pixels + y * static_cast<size_t>(desc.lPitch), layout.rowBytes);
            struct {
                BITMAPINFOHEADER header;
                DWORD masks[3];
            } info = {};
            info.header.biSize = sizeof(info.header);
            info.header.biWidth = static_cast<LONG>(desc.dwWidth);
            info.header.biHeight = -static_cast<LONG>(desc.dwHeight);
            info.header.biPlanes = 1;
            info.header.biBitCount = 16;
            info.header.biCompression = BI_BITFIELDS;
            info.header.biSizeImage = static_cast<DWORD>(layout.byteCount);
            info.masks[0] = format.dwRBitMask;
            info.masks[1] = format.dwGBitMask;
            info.masks[2] = format.dwBBitMask;
            HDC dc = ::GetDC(hwnd);
            if (dc) {
                const auto v = t5c::render::PresentOutputViewport(desc.dwWidth, desc.dwHeight, rect.right, rect.bottom);
                if (v.width != rect.right || v.height != rect.bottom)
                    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                int rows = StretchDIBits(dc, v.x, v.y, v.width, v.height, 0, 0,
                    desc.dwWidth, desc.dwHeight, packed.data(),
                    reinterpret_cast<const BITMAPINFO*>(&info), DIB_RGB_COLORS, SRCCOPY);
                ::ReleaseDC(hwnd, dc);
                ok = rows != 0 && rows != GDI_ERROR;
            }
        } catch (...) {
            ok = false;
        }
    }
    const HRESULT unlocked = surface->Unlock(desc.lpSurface);
    return ok && SUCCEEDED(unlocked);
}
}

bool t5c::render::ProbeWorldRgb565(const unsigned char* before,const unsigned char* sprite,const unsigned char* after,
    size_t len,unsigned width,unsigned height,bool keyed,unsigned low,unsigned high,WorldProbeResult& result) {
    return wgpuPresentation.ProbeWorld(before,sprite,after,len,width,height,keyed,low,high,&result);
}

bool t5c::render::ProbeWorldBatchRgb565(const unsigned char* before,const unsigned char* after,std::size_t frameLen,
    const unsigned char* pixels,std::size_t pixelLen,const WorldProbeDraw* draws,unsigned count,
    unsigned width,unsigned height,WorldProbeResult& result) {
    return wgpuPresentation.ProbeWorldBatch(before,after,frameLen,pixels,pixelLen,draws,count,width,height,result);
}

bool t5c::render::ProbeWorldMixedRgb565(const unsigned char* before,const unsigned char* after,std::size_t frameLen,
    const unsigned char* pixels,std::size_t pixelLen,const WorldMixedProbeDraw* draws,unsigned count,
    unsigned width,unsigned height,WorldProbeResult& result) {
    return wgpuPresentation.ProbeWorldMixed(before,after,frameLen,pixels,pixelLen,draws,count,width,height,result);
}

int t5c::render::ComposeWorldNckPatchRgb565(const unsigned char* before,std::size_t frameLen,
    const unsigned char* mask,std::size_t maskLen,unsigned char* output,std::size_t outputLen,unsigned width,unsigned height) {
    return wgpuPresentation.ComposeWorldNckPatch(before,frameLen,mask,maskLen,output,outputLen,width,height);
}

IDirectXDraw::IDirectXDraw(void) {
    gdiFallbackLogged_ = false;
    lpFrontBuffer = NULL;
    lpBackBuffer = NULL;
    DXCompleteInit = FALSE;
}

IDirectXDraw::~IDirectXDraw(void) { Release(); }

HRESULT IDirectXDraw::CreateGameSurface(LPDDSURFACEDESC desc,
    LPDIRECTDRAWSURFACE* surface, void* outer) {
    if (!desc || !surface) return E_INVALIDARG;

    // These are exclusively independently allocated offscreen work surfaces.
    // Never force a format on the primary surface or exclusive flip chain.
    if (desc->ddsCaps.dwCaps & (DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX))
        return E_INVALIDARG;
    DDSURFACEDESC requested = *desc;
    t5c::render::SetGameRgb565(requested);
    *surface = NULL;
    HRESULT hr = t5c::render::NativeRgb565Surface::Create(requested, surface, outer);
    if (SUCCEEDED(hr)) {
        DDPIXELFORMAT actual = {};
        actual.dwSize = sizeof(actual);
        if (!*surface || FAILED((*surface)->GetPixelFormat(&actual)) ||
            !t5c::render::IsGameRgb565(actual)) {
            if (*surface) (*surface)->Release();
            *surface = NULL;
            hr = DDERR_INVALIDPIXELFORMAT;
        }
    }
    if (FAILED(hr)) {
        char msg[160] = {};
        sprintf_s(msg, sizeof(msg), "RGB565 offscreen allocation failed (%lux%lu, HRESULT=0x%08lX)",
            static_cast<unsigned long>(requested.dwWidth),
            static_cast<unsigned long>(requested.dwHeight), static_cast<unsigned long>(hr));
        t5c::render::TraceRenderLaunch("surface", msg);
    }
    return hr;
}

HRESULT IDirectXDraw::CreateDirectX(HWND hwnd, int ScreenX, int ScreenY, int ScreenBPP, int forceVideoMode) 
{
   HRESULT hresult;

   RestoreDisplayMode();
   Release();
   DXCompleteInit = FALSE;
   gdiFallbackLogged_ = false;

   {
      // The wgpu path needs only a Win32 HWND and CPU pixels. In particular,
      // it must not create a DirectDraw device, primary surface or clipper.
      ConfigureGameWindow(hwnd);
      if (!t5c::platform::WindowHost().Attach(hwnd)) {
          t5c::render::TraceRenderLaunch("sdl3", "required SDL3 game input failed; refusing to enter game");
          return E_ABORT;
      }
      t5c::platform::WindowHost().SetLogicalFrameSize(g_Global.GetDisplayW(), g_Global.GetDisplayH());
      OldScreenX = GetSystemMetrics(SM_CXSCREEN);
      OldScreenY = GetSystemMetrics(SM_CYSCREEN);
      HDC desktop = ::GetDC(NULL);
      OldScreenBPP = desktop ? GetDeviceCaps(desktop, BITSPIXEL) * GetDeviceCaps(desktop, PLANES) : 32;
      if (desktop) ::ReleaseDC(NULL, desktop);

      DDSURFACEDESC frame = {};
      frame.dwSize = sizeof(frame);
      frame.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_CKSRCBLT;
      frame.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
      frame.dwWidth = g_Global.GetDisplayW();
      frame.dwHeight = g_Global.GetDisplayH();
      hresult = CreateGameSurface(&frame, &lpBackBuffer, NULL);
      if (FAILED(hresult)) return hresult;
      // Both historical accessors target the same CPU game buffer.
      // Keep two references for balanced shutdown.
      lpFrontBuffer = lpBackBuffer;
      lpFrontBuffer->AddRef();
      lpDXPrimarySurface = lpFrontBuffer;
      lpDXComplexSurface = lpBackBuffer;
      ZeroMemory(&ddsd, sizeof(ddsd));
      ddsd.dwSize = sizeof(ddsd);
      hresult = lpBackBuffer->GetSurfaceDesc(&ddsd);
      if (FAILED(hresult) || !t5c::render::IsGameRgb565(ddsd.ddpfPixelFormat)) {
         Release();
         return FAILED(hresult) ? hresult : DDERR_INVALIDPIXELFORMAT;
      }
      wRMask = 0xf800; wGMask = 0x07e0; wBMask = 0x001f;
      bRUp = 11; bGUp = 5; bBUp = 0;
      bRDown = 3; bGDown = 2; bBDown = 3;
      DXCompleteInit = TRUE;
      nativeFrames.Bind(*this);
      t5c::render::TraceRenderLaunch("surface", "native Rust RGB565 surfaces active; no DirectDraw backend");
      wgpuPresentation.Start(hwnd, true, g_Global.GetDisplayW(), g_Global.GetDisplayH());
      return DD_OK;
   }
}

// No exclusive display mode is acquired by the native renderer.
void IDirectXDraw::RestoreDisplayMode(void) {}
void DXDSetView(void) {}
void DXDSetView2(void) {}

bool IDirectXDraw::InstallNativeFrame(LPDIRECTDRAWSURFACE surface) {
    DDSURFACEDESC desc={};
    desc.dwSize=sizeof(desc);
    if (!surface || FAILED(surface->GetSurfaceDesc(&desc)) ||
        !t5c::render::IsGameRgb565(desc.ddpfPixelFormat)) return false;
    wgpuPresentation.AsyncWorldBarrier(); // invalidate old geometry and finish the in-flight present
    surface->AddRef();
    auto oldBack=lpBackBuffer, oldFront=lpFrontBuffer;
    lpBackBuffer=lpFrontBuffer=surface;
    lpDXPrimarySurface=lpDXComplexSurface=surface;
    ddsd=desc;
    // The logical source texture is resized by the next frame upload; no
    // HWND, SDL input or GPU device is recreated.
    t5c::platform::WindowHost().SetLogicalFrameSize(desc.dwWidth,desc.dwHeight);
    if (oldBack) oldBack->Release();
    if (oldFront) oldFront->Release();
    return true;
}

void IDirectXDraw::Release(void) {
    nativeFrames.Unbind(*this);
    wgpuPresentation.Stop();
    DXCompleteInit = FALSE;
    gdiFallbackLogged_ = false;
    lpDXComplexSurface = NULL;
    lpDXPrimarySurface = NULL;
    if (lpBackBuffer) { lpBackBuffer->Release(); lpBackBuffer = NULL; }
    if (lpFrontBuffer) { lpFrontBuffer->Release(); lpFrontBuffer = NULL; }
}

void DXDErrorHandle(HRESULT hr, char* method) {
    if (hr == DD_OK) return;
    char message[192] = {};
    sprintf_s(message, sizeof(message), "Surface error 0x%08lX in %s",
        static_cast<unsigned long>(hr), method);
    t5c::render::TraceRenderLaunch("surface", message);
    LOG << message << "\r\n";
    throw "DxError";
}

HRESULT DXDClear(void) {
    return t5c::render::Frames().ClearBlack() ? DD_OK : E_FAIL;
}

LPDIRECTDRAWSURFACE IDirectXDraw::PicklockBackBuffer(
    LPRECT rect, LPDDSURFACEDESC desc, DWORD flags, HANDLE event) {
    if (!lpBackBuffer || FAILED(lpBackBuffer->Lock(rect, desc, flags, event))) return NULL;
    return lpBackBuffer;
}
LPDIRECTDRAWSURFACE IDirectXDraw::GetBackBufferDirect() { return lpBackBuffer; }
LPDIRECTDRAWSURFACE IDirectXDraw::GetFrontBufferDirect() { return lpBackBuffer; }

void IDirectXDraw::GetDC(HDC* out, int) {
    if (!out) return;
    *out = NULL;
    if (lpBackBuffer) lpBackBuffer->GetDC(out);
}
void IDirectXDraw::ReleaseDC(HDC dc, int) {
    if (lpBackBuffer && dc) lpBackBuffer->ReleaseDC(dc);
}
void IDirectXDraw::GetFDC(HDC* out) { GetDC(out, 0); }
void IDirectXDraw::ReleaseFDC(HDC dc) { ReleaseDC(dc, 0); }

void IDirectXDraw::Flip() {
    if (!lpBackBuffer) return;
    if (wgpuPresentation.TryPresent(siGethWnd(), lpBackBuffer)) return;
    const bool ok = PresentRgb565WithGdi(siGethWnd(), lpBackBuffer);
    if (ok) t5c::diagnostics::FramePresented();
    if (!gdiFallbackLogged_) {
        t5c::render::TraceRenderLaunch("surface", ok ?
            "native RGB565 GDI fallback active" : "native RGB565 GDI presentation failed");
        gdiFallbackLogged_ = true;
    }
}

void IDirectXDraw::FlipWithOverlay(t5c::render::StaticSpriteBatch& sprites) {
    if (!lpBackBuffer) return;
    if (sprites.Size()) {
        if (wgpuPresentation.TryPresent(siGethWnd(), lpBackBuffer, &sprites)) return;
        // Atomic fallback: replay the full retained tail before normal presentation.
        sprites.FlushCpu(lpBackBuffer);
    }
    Flip();
}

// Retain the completed GPU scene only after successful full composition.
bool IDirectXDraw::FlipWorldWithOverlay(t5c::render::StaticSpriteBatch& sprites,bool cursor,int x,int y,bool allowAsync) {
    if (!lpBackBuffer) return false;
    if(allowAsync && wgpuPresentation.TrySubmitWorld(siGethWnd(),lpBackBuffer,sprites,cursor,x,y)) return true;
    if (sprites.Size()) {
        if (wgpuPresentation.TryPresent(siGethWnd(),lpBackBuffer,&sprites,cursor,x,y))
            return wgpuPresentation.CanRefresh();
        sprites.FlushCpu(lpBackBuffer);
    }
    Flip();
    return false;
}
bool IDirectXDraw::AsyncWorldEnabled() {return wgpuPresentation.AsyncWorldEnabled();}
void IDirectXDraw::SuspendAsyncWorld() {wgpuPresentation.SuspendAsyncWorld();}
void IDirectXDraw::UpdateAsyncWorldCursor(int x,int y) {wgpuPresentation.UpdateAsyncCursor(x,y);}
bool IDirectXDraw::RefreshWorld(int x,int y) {
    return wgpuPresentation.TryRefresh(siGethWnd(),x,y);
}

void IDirectXDraw::Blt(LPDIRECTDRAWSURFACE src) {
    if (lpBackBuffer) lpBackBuffer->Blt(NULL, src, NULL, DDBLT_WAIT, NULL);
}
void IDirectXDraw::Blt2(LPDIRECTDRAWSURFACE src, RECT* sr, RECT* dr) {
    if (lpBackBuffer) lpBackBuffer->Blt(dr, src, sr, DDBLT_WAIT, NULL);
}
void IDirectXDraw::RestoreView() { RestoreDisplayMode(); }
void IDirectXDraw::RestoreSurfaceF() {}
void IDirectXDraw::RestoreSurface() {}
