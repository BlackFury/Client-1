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
    const char* extension = strrchr(filename, '.');
    if (!extension || _stricmp(extension, ".PCX") != 0 || width <= 0 || height <= 0 ||
        width > 4096 || height > 4096)
        return FALSE;

    if (!lpImageSurface && FAILED(Create(width, height)))
        return FALSE;

    DirectDrawImageTarget target(lpImageSurface);
    // Preserve the TRUE/FALSE convention expected by the legacy callers.
    return LoadPcxImage(filename, width, height, target) ? TRUE : FALSE;
}

HRESULT IDirectXImage::LoadScreenImage(int width, int height)
{
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) return FALSE;
    if (!lpImageSurface && FAILED(Create(width, height))) {
        t5c::render::TraceRenderLaunch("background", "cannot allocate PCX loading screen");
        return FALSE;
    }

    DirectDrawImageTarget target(lpImageSurface);
    const int loadedHeight = t5c::render::LoadBackgroundVariant(height, [&](int candidate) {
        char filename[32] = {};
        sprintf_s(filename, sizeof(filename), "%d.PCX", candidate);
        return LoadPcxImage(filename, width, height, target, true);
    });
    char message[128] = {};
    if (loadedHeight)
        sprintf_s(message, sizeof(message), "loading image %d.PCX fitted to %dx%d in Rust", loadedHeight, width, height);
    else
        sprintf_s(message, sizeof(message), "no usable loading PCX for %dx%d", width, height);
    t5c::render::TraceRenderLaunch("background", message);
    return loadedHeight ? TRUE : FALSE;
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
