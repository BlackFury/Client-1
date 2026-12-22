#include "pch.h"
#include <windows.h>
#include <string.h>

#include "IDirectXDraw.H"
#include "IDirectXImage.H"
#include "DirectDrawImageTarget.h"
#include "RenderLaunch.h"
#include "PowerDebug.h"
#include "App.h"
#include "Global.h"

extern Global g_Global;


IDirectXImage::IDirectXImage(void) {
/* Image Constructor.
 */
	lpImageSurface = 0;
}

HRESULT IDirectXImage::Create(int dwWidth,int dwHeight) {
/* Image Creation
 */
	DDSURFACEDESC image;
	HRESULT hresult;
	
   ZeroMemory(&image, sizeof(image));
	// Create Image Surface.
   image.dwSize            = sizeof(image);
   image.dwFlags           = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH;
   image.ddsCaps.dwCaps    = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
	image.dwWidth           = dwWidth;//g_Global.GetDisplayW();
   image.dwHeight          = dwHeight;//g_Global.GetDisplayH();
	


   if ((hresult = lpDXDirectDraw->CreateGameSurface(&image, 
		&lpImageSurface, NULL)) != DD_OK)																
   // Can't create the Image Surface.
      return hresult;

   return DD_OK;
}

IDirectXImage::~IDirectXImage(void) {
/* Destructor
 */
	Release();
}

void IDirectXImage::Release(void) {
/* Release all memory used.
 */
	if (lpImageSurface && !g_boQuitApp) {
	// Image Surface already deleted ?
		lpImageSurface->Release();
		lpImageSurface = 0;
	}


}

HRESULT IDirectXImage::LoadImage(LPCSTR filename, int width, int height)
{
    if (!filename) return FALSE;
    const char* extension = strrchr(filename, '.');
    if (!extension || _stricmp(extension, ".PCX") != 0 || width <= 0 || height <= 0 ||
        width > 4096 || height > 4096)
        return FALSE;

    if (!lpImageSurface && FAILED(Create(width, height)))
        return FALSE;

    DirectDrawImageTarget target(lpImageSurface);
    // Older call sites still request the original resolution-specific filename.
    // Only the two loading screen families may receive a full-screen PNG.
    const char* screen = NULL;
    const char* digits = NULL;
    if (_strnicmp(filename, "ISP", 3) == 0) { screen = "startup"; digits = filename + 3; }
    else if (_strnicmp(filename, "LOAD", 4) == 0) { screen = "world"; digits = filename + 4; }
    if (screen && digits < extension)
    {
        const char* pos = digits;
        while (pos < extension && *pos >= '0' && *pos <= '9') ++pos;
        std::string selected;
        if (pos == extension && LoadPackScreen(screen, width, height, target, selected))
        {
            t5c::render::TraceRenderLaunch("asset-pack", ("PNG screen selected: " + selected).c_str());
            return TRUE;
        }
    }
    // Preserve the TRUE/FALSE convention expected by the legacy callers.
    return LoadPcxImage(filename, width, height, target) ? TRUE : FALSE;
}

HRESULT IDirectXImage::LoadScreenImage(int width, int height, t5c::render::LoadingScreenKind kind)
{
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return FALSE;
    if (!lpImageSurface && FAILED(Create(width, height))) {
        t5c::render::TraceRenderLaunch("background", "cannot allocate PCX loading screen");
        return FALSE;
    }

    DirectDrawImageTarget target(lpImageSurface);
    const char* phase = kind == t5c::render::LoadingScreenKind::Startup ? "startup" : "world";
    std::string selected;
    if (LoadPackScreen(phase, width, height, target, selected))
    {
        t5c::render::TraceRenderLaunch("asset-pack", ("PNG screen selected: " + selected).c_str());
        return TRUE;
    }
    const std::string filename = t5c::render::LoadPcxScreenVariant(kind, height, [&](const char* candidate) {
        return LoadPcxImage(candidate, width, height, target, true);
    });
    char message[160] = {};
    if (!filename.empty())
        sprintf_s(message, sizeof(message), "%s loading image %s fitted to %dx%d in Rust", phase, filename.c_str(), width, height);
    else
        sprintf_s(message, sizeof(message), "no usable %s loading PCX for %dx%d", phase, width, height);
    t5c::render::TraceRenderLaunch("background", message);
    return !filename.empty() ? TRUE : FALSE;
}

LPDIRECTDRAWSURFACE IDirectXImage::ImageSurface(void) {
/* Return the Image Surface Pointer.
 */
	return lpImageSurface;
}

IDirectXImage::operator LPDIRECTDRAWSURFACE (void) {
/* Return the Image Surface Pointer.
 */
	return lpImageSurface;
}
