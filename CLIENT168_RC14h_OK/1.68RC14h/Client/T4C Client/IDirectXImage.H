#ifndef __DIRECTXIMAGE_H
#define __DIRECTXIMAGE_H

#include "SurfaceCompat.h"

#include "IDirectXPcx.H"

class IDirectXImage 
#ifdef __DIRECTXPCX_H
				  : public IDirectXPcx
#endif	
{
	private:
   public:
		
		LPDIRECTDRAWSURFACE lpImageSurface; // A pointer holding the picture
																										
	public:
		IDirectXImage(void);          // Consturctor
		~IDirectXImage(void);         // Destructor

		HRESULT Create(int dwWidth,int dwHeight);         // Initialize
		void Release(void);				// Closing		
		HRESULT LoadImage(LPCSTR,int dwWidth,int dwHeight);    // Load the Image

		HRESULT LoadScreenImage(int width, int height, t5c::render::LoadingScreenKind kind); // choose and fit a loading-screen asset

		operator LPDIRECTDRAWSURFACE (void);
		LPDIRECTDRAWSURFACE ImageSurface(void);

};

typedef IDirectXImage FAR *LPDIRECTXIMAGE;

#endif