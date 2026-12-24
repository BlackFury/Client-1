#ifndef T5C_RUST_SPRITE_NCK_H
#define T5C_RUST_SPRITE_NCK_H

#include <cstddef>
#include <cstdint>
#include "CommonShadowLayer.h"

// Decode the packed NCK stream to four-byte-aligned indexed rows.
// The buffers must be disjoint; Rust initializes every byte on success.
extern "C" int __cdecl t5c_nck_unpack_indexed(
    const unsigned char* data, size_t dataLen,
    unsigned char* output, size_t outputLen,
    size_t width, size_t height, unsigned char transparent);

struct NckDrawParams {
    int32_t anchorX, anchorY;
    int32_t clipStart, clipEnd, clipTop, clipBottom;
    uint32_t spriteHeight, flags, outlineColor;
    uint32_t down[3], up[3];
};

static_assert(sizeof(NckDrawParams) == 60, "NCK drawing C ABI layout");

enum NckDrawFlags : uint32_t {
    NckMirror = 1, NckOutline = 2, NckInvisible = 4, NckOverlap = 8,
    NckCaptureAlphaShadow = 0x100, // fused capture only; initialized prelight surface
    NckCaptureUnderlay = 0x200 // append packed original backdrop after compact RGBA mask
};

// The RGB16 surface may contain uninitialized bytes. Only visible run pixels
// are written. 2 = drew pixels; 1 = valid no-op; 0 = invalid input/stream.
extern "C" int __cdecl t5c_nck_draw_rgb16(
    const unsigned char* data, size_t dataLen,
    const unsigned char* palette, size_t paletteLen,
    unsigned char* dest, size_t destLen,
    size_t width, size_t height, size_t pitch, const NckDrawParams* params);

struct NckSurfaceLayout { uint32_t width,height,pitch,baseMod4; };
struct NckGpuSprite { uint32_t x,y,width,height,shadowWrites; };
static_assert(sizeof(NckSurfaceLayout)==16 && sizeof(NckGpuSprite)==20,"NCK mask ABI");
extern "C" int __cdecl t5c_nck_mask_rgba(const unsigned char* data,size_t dataLen,
    const unsigned char* palette,size_t paletteLen,const NckSurfaceLayout* layout,const NckDrawParams* params,
    unsigned char* output,size_t outputLen,NckGpuSprite* meta);
// Single traversal for ordinary resident NCK draws. -1 means rejected before
// any CPU write; 0/1/2 preserve the direct renderer status. A zero-size meta
// means no usable mask; the CPU result must still be retained.
 // NckCaptureAlphaShadow requires initialized destination pixels; mask A=128
 // or 129 encodes a shadow coverage sample with the original RGB565 in RG.
 // NckCaptureUnderlay also requires an initialized destination and sufficient
 // output capacity (6 bytes per bounded pixel); exact packed RGB565 follows
 // the compact 4-byte mask for the returned rectangle.
extern "C" int __cdecl t5c_nck_draw_capture_rgb16(const unsigned char* data,size_t dataLen,
    const unsigned char* palette,size_t paletteLen,unsigned char* dest,size_t destLen,
    size_t width,size_t height,size_t pitch,const NckDrawParams* params,
    unsigned char* output,size_t outputLen,NckGpuSprite* meta);
// Initialized prelight-only tracking. The old CPU draw is unchanged.
extern "C" int __cdecl t5c_nck_draw_layer_rgb16(
    const unsigned char*,size_t,const unsigned char*,size_t,unsigned char*,size_t,
    size_t,size_t,size_t,const NckDrawParams*,t5c::render::ShadowCell*,size_t,unsigned,unsigned,unsigned);
extern "C" int __cdecl t5c_nck_draw_capture_layer_rgb16(
    const unsigned char*,size_t,const unsigned char*,size_t,unsigned char*,size_t,
    size_t,size_t,size_t,const NckDrawParams*,unsigned char*,size_t,NckGpuSprite*,
    t5c::render::ShadowCell*,size_t,unsigned,unsigned,unsigned);
#endif
