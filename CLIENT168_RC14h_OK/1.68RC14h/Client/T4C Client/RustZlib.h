#ifndef T5C_RUST_ZLIB_H
#define T5C_RUST_ZLIB_H

#include <stddef.h>

extern "C" int __cdecl t5c_zlib_inflate(
    const unsigned char* source, size_t sourceLen,
    unsigned char* dest, size_t capacity, size_t* written);

#include "RenderLaunch.h"

namespace t5c { namespace resource {
enum class Kind { Config, Zone, Radar, GPS, Index, Sprite, Palette };

// Preserve the zlib uncompress calling convention used by the legacy C++
// code. The capacity is replaced with the actual byte count only on success.
template<Kind K>
inline int Inflate(unsigned char* dest, unsigned long* destLen,
    const unsigned char* source, unsigned long sourceLen)
{
    if (!destLen)
        return -3;
    size_t written = 0;
    const int status = t5c_zlib_inflate(source, sourceLen, dest, *destLen, &written);
    if (status == 0)
    {
        *destLen = static_cast<unsigned long>(written);
        static volatile LONG traced = 0;
        if (InterlockedCompareExchange(&traced, 1, 0) == 0)
        {
            const char* names[] = {
                "Rust zlib decompression active: launcher config",
                "Rust zlib decompression active: zone map",
                "Rust zlib decompression active: radar map",
                "Rust zlib decompression active: GPS map",
                "Rust zlib decompression active: sprite index",
                "Rust zlib decompression active: sprite pixels",
                "Rust zlib decompression active: palettes",
            };
            t5c::render::TraceRenderLaunch("resource", names[static_cast<int>(K)]);
        }
    }
    else
    {
        static volatile LONG failed = 0;
        if (InterlockedCompareExchange(&failed, 1, 0) == 0)
            t5c::render::TraceRenderLaunch("resource", "Rust zlib decompression rejected a stream");
    }
    return status;
}
}}
#endif
