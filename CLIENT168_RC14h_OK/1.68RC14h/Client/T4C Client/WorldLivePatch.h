#ifndef T5C_WORLD_LIVE_PATCH_H
#define T5C_WORLD_LIVE_PATCH_H
#include <cstddef>
#include <cstring>

namespace t5c { namespace world_capture {

// Commit a GPU readback only when ALL of the original visible rows still
// match. Never touch row padding, and never write any bytes on conflict.
// The caller holds the destination lock; all buffers must be disjoint.
inline bool TryPublishPatch(unsigned char* dest,std::size_t span,std::size_t pitch,
    unsigned width,unsigned height,const unsigned char* before,const unsigned char* after,std::size_t packedLen) {
    if (!dest || !before || !after || !width || !height || width>512 || height>512) return false;
    const auto row=static_cast<std::size_t>(width)*2;
    if (pitch<row || span<row || (height-1)>(span-row)/pitch || packedLen!=row*height) return false;
    for (unsigned y=0;y<height;++y)
        if (std::memcmp(dest+static_cast<std::size_t>(y)*pitch,before+static_cast<std::size_t>(y)*row,row)!=0) return false;
    for (unsigned y=0;y<height;++y)
        std::memcpy(dest+static_cast<std::size_t>(y)*pitch,after+static_cast<std::size_t>(y)*row,row);
    return true;
}
}}
#endif
