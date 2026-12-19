#ifndef __DIRECTXPCX_H
#define __DIRECTXPCX_H

#include <ddraw.h>

class IDirectXPcx
{
private:
    virtual LPDIRECTDRAWSURFACE ImageSurface() = 0;

public:
    // The existing loading screens expect TRUE on success and FALSE on failure.
    HRESULT LoadPcxImage(LPCSTR filename, int width, int height);
};

#endif
