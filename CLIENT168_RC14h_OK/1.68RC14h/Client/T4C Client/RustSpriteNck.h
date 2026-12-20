#ifndef T5C_RUST_SPRITE_NCK_H
#define T5C_RUST_SPRITE_NCK_H

#include <cstddef>

// Decode the packed NCK stream to four-byte-aligned indexed rows.
// The buffers must be disjoint; Rust initializes every byte on success.
extern "C" int __cdecl t5c_nck_unpack_indexed(
    const unsigned char* data, size_t dataLen,
    unsigned char* output, size_t outputLen,
    size_t width, size_t height, unsigned char transparent);

#endif
