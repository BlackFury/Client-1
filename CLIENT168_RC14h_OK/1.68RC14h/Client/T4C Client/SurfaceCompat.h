#ifndef T5C_SURFACE_COMPAT_H
#define T5C_SURFACE_COMPAT_H

#include <windows.h>

// In-process RGB565 surface contract. Historical spellings are retained to
// keep the C++ game code stable. These are NOT Windows DirectDraw ABI types,
// and must never be passed across a DLL or COM boundary.
struct DDCOLORKEY { DWORD dwColorSpaceLowValue, dwColorSpaceHighValue; };
struct DDSCAPS { DWORD dwCaps; };
struct DDPIXELFORMAT {
    DWORD dwSize, dwFlags, dwRGBBitCount, dwRBitMask, dwGBitMask, dwBBitMask;
};
struct DDSURFACEDESC {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    LONG lPitch;
    LPVOID lpSurface;
    DDCOLORKEY ddckCKSrcBlt;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS ddsCaps;
};
struct DDBLTFX {
    DWORD dwSize, dwDDFX, dwFillColor;
    DDCOLORKEY ddckSrcColorkey;
};
using LPDDCOLORKEY = DDCOLORKEY*;
using LPDDSCAPS = DDSCAPS*;
using LPDDPIXELFORMAT = DDPIXELFORMAT*;
using LPDDSURFACEDESC = DDSURFACEDESC*;
using LPDDBLTFX = DDBLTFX*;

constexpr DWORD DDSD_CAPS = 0x1, DDSD_HEIGHT = 0x2, DDSD_WIDTH = 0x4,
    DDSD_PITCH = 0x8, DDSD_LPSURFACE = 0x800, DDSD_PIXELFORMAT = 0x1000,
    DDSD_CKSRCBLT = 0x10000;
constexpr DWORD DDSCAPS_COMPLEX = 0x8, DDSCAPS_FLIP = 0x10,
    DDSCAPS_OFFSCREENPLAIN = 0x40, DDSCAPS_PRIMARYSURFACE = 0x200,
    DDSCAPS_SYSTEMMEMORY = 0x800, DDSCAPS_VIDEOMEMORY = 0x4000;
constexpr DWORD DDPF_ALPHAPIXELS = 0x1, DDPF_FOURCC = 0x4, DDPF_RGB = 0x40;
constexpr DWORD DDLOCK_WAIT = 0x1, DDLOCK_SURFACEMEMORYPTR = 0, DDLOCK_READONLY = 0x10;
constexpr DWORD DDCKEY_SRCBLT = 0x8;
constexpr DWORD DDBLT_COLORFILL = 0x400, DDBLT_DDFX = 0x800,
    DDBLT_KEYSRC = 0x8000, DDBLT_KEYSRCOVERRIDE = 0x10000, DDBLT_WAIT = 0x01000000;
constexpr DWORD DDBLTFAST_SRCCOLORKEY = 0x1, DDBLTFAST_WAIT = 0x10;
constexpr DWORD DDBLTFX_MIRRORLEFTRIGHT = 0x2, DDBLTFX_MIRRORUPDOWN = 0x4;
constexpr HRESULT DD_OK = S_OK;
constexpr HRESULT DDERR_INVALIDPARAMS = E_INVALIDARG, DDERR_UNSUPPORTED = E_NOTIMPL;
constexpr HRESULT DDERR_INVALIDPIXELFORMAT = MAKE_HRESULT(1, FACILITY_ITF, 0x501);
constexpr HRESULT DDERR_INVALIDRECT = MAKE_HRESULT(1, FACILITY_ITF, 0x502);
constexpr HRESULT DDERR_SURFACEBUSY = MAKE_HRESULT(1, FACILITY_ITF, 0x503);
constexpr HRESULT DDERR_SURFACELOST = MAKE_HRESULT(1, FACILITY_ITF, 0x504);
constexpr HRESULT DDERR_NOCOLORKEY = MAKE_HRESULT(1, FACILITY_ITF, 0x505);
constexpr HRESULT DDERR_NOTLOCKED = MAKE_HRESULT(1, FACILITY_ITF, 0x506);

namespace t5c { namespace render {
class Surface {
public:
    virtual ULONG AddRef() = 0;
    virtual ULONG Release() = 0;
    virtual HRESULT GetSurfaceDesc(LPDDSURFACEDESC) = 0;
    virtual HRESULT GetPixelFormat(LPDDPIXELFORMAT) = 0;
    virtual HRESULT GetCaps(LPDDSCAPS) = 0;
    virtual HRESULT SetColorKey(DWORD, LPDDCOLORKEY) = 0;
    virtual HRESULT GetColorKey(DWORD, LPDDCOLORKEY) = 0;
    virtual HRESULT Lock(LPRECT, LPDDSURFACEDESC, DWORD, HANDLE) = 0;
    virtual HRESULT Unlock(LPVOID) = 0;
    virtual HRESULT GetDC(HDC*) = 0;
    virtual HRESULT ReleaseDC(HDC) = 0;
    virtual HRESULT Blt(LPRECT, Surface*, LPRECT, DWORD, LPDDBLTFX) = 0;
    virtual HRESULT BltFast(DWORD, DWORD, Surface*, LPRECT, DWORD) = 0;
    virtual HRESULT IsLost() = 0;
    virtual HRESULT Restore() = 0;
protected:
    virtual ~Surface() = default;
};
} }
using LPDIRECTDRAWSURFACE = t5c::render::Surface*;

#endif
