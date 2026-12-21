#ifndef T5C_RUST_ARCHIVE_H
#define T5C_RUST_ARCHIVE_H
#include <stddef.h>
#include <stdint.h>

// Read-only owner handle. Mode 1 is the legacy VSB XOR; mode 0 skips the
// four-byte DDA file prefix. Logical offsets are always relative to data.
extern "C" {
    void* __cdecl t5c_archive_open(const uint16_t* path, size_t path_len,
        int encrypted, uint64_t* physical_size);
    int __cdecl t5c_archive_read(void* handle, uint64_t offset,
        unsigned char* output, size_t len);
    void __cdecl t5c_archive_close(void* handle);
}
#endif
