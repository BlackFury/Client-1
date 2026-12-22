#ifndef T5C_RUST_SPRITE_RESOURCE_H
#define T5C_RUST_SPRITE_RESOURCE_H
#include <stddef.h>
#include <stdint.h>

// Explicit fixed-width ABI; never cast archive bytes to this struct.
struct T5cSpriteHeader {
    uint16_t kind, flags, width, height;
    int16_t x1, y1, x2, y2;
    uint16_t transparency, transparent_index;
    uint32_t unpacked, packed;
};
static_assert(sizeof(T5cSpriteHeader) == 28, "sprite metadata ABI");
static_assert(offsetof(T5cSpriteHeader, unpacked) == 20, "sprite metadata ABI");
static_assert(offsetof(T5cSpriteHeader, packed) == 24, "sprite metadata ABI");
extern "C" {
    int __cdecl t5c_sprite_decode_header(const unsigned char* data, size_t len, T5cSpriteHeader* out);
    int __cdecl t5c_sprite_read_payload(void* archive, uint64_t offset, const T5cSpriteHeader* header,
        unsigned char* output, size_t capacity, size_t* written);
    size_t __cdecl t5c_sprite_zip_capacity(const unsigned char* data, size_t len);
    int __cdecl t5c_sprite_unpack_zip(const unsigned char* data, size_t len,
        unsigned char* output, size_t capacity, uint16_t width, uint16_t height, size_t* written);
}
#endif
