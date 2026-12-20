#ifndef __DIRECTXPCX_H
#define __DIRECTXPCX_H

#include "RenderBackend.h"

class IDirectXPcx
{
public:
    // The loader knows nothing about the window, graphics API or surface handle.
    bool LoadPcxImage(const char* filename, int width, int height,
                      t5c::render::ImageTarget& target, bool fitBackground = false);
};

#endif
