#ifndef __DIRECTXPCX_H
#define __DIRECTXPCX_H

#include "RenderBackend.h"
#include <string>

class IDirectXPcx
{
public:
    // The loader knows nothing about the window, graphics API or surface handle.
    bool LoadPcxImage(const char* filename, int width, int height,
                      t5c::render::ImageTarget& target, bool fitBackground = false);
    bool LoadPackScreen(const char* screenId, int width, int height,
                        t5c::render::ImageTarget& target, std::string& selected);
};

#endif
