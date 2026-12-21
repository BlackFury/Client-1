#ifndef T5C_RUST_RESOURCE_INDEX_H
#define T5C_RUST_RESOURCE_INDEX_H
#include <stddef.h>
#include <stdint.h>

struct T5cSpriteIndexEntry {
    unsigned char name[64];
    uint32_t offset;
    uint32_t file;
};
struct T5cPaletteIndexEntry {
    unsigned char name[64];
    unsigned char colors[768];
};
struct T5cSoundIndexEntry {
    unsigned char name[256];
    uint32_t offset;
    uint32_t size;
    uint16_t rate;
    uint8_t bits;
    uint8_t reserved;
};
static_assert(sizeof(T5cSpriteIndexEntry) == 72, "sprite index ABI");
static_assert(sizeof(T5cPaletteIndexEntry) == 832, "palette index ABI");
static_assert(sizeof(T5cSoundIndexEntry) == 268, "sound index ABI");

extern "C" {
    void* __cdecl t5c_index_parse(const unsigned char* data, size_t len, uint32_t kind);
    void* __cdecl t5c_index_read_vsb(void* archive);
    size_t __cdecl t5c_index_count(const void* index);
    size_t __cdecl t5c_index_skipped(const void* index);
    uint64_t __cdecl t5c_index_vsb_end(const void* index);
    int __cdecl t5c_index_sprite_at(const void* index, size_t i, T5cSpriteIndexEntry* out);
    int __cdecl t5c_index_palette_at(const void* index, size_t i, T5cPaletteIndexEntry* out);
    int __cdecl t5c_index_sound_at(const void* index, size_t i, T5cSoundIndexEntry* out);
    void __cdecl t5c_index_free(void* index);
}

// Rust's temporary validated index has one owner; the C++ caches preserve their
// existing layouts, order, comparison rules and reference counts.
class T5cResourceIndex {
    void* handle_;
    T5cResourceIndex(const T5cResourceIndex&) = delete;
    T5cResourceIndex& operator=(const T5cResourceIndex&) = delete;
public:
    explicit T5cResourceIndex(void* handle) : handle_(handle) {}
    ~T5cResourceIndex() { t5c_index_free(handle_); }
    bool Valid() const { return handle_ != NULL; }
    size_t Count() const { return t5c_index_count(handle_); }
    size_t Skipped() const { return t5c_index_skipped(handle_); }
    uint64_t VsbEnd() const { return t5c_index_vsb_end(handle_); }
    bool Get(size_t i, T5cSpriteIndexEntry& out) const { return t5c_index_sprite_at(handle_, i, &out) != 0; }
    bool Get(size_t i, T5cPaletteIndexEntry& out) const { return t5c_index_palette_at(handle_, i, &out) != 0; }
    bool Get(size_t i, T5cSoundIndexEntry& out) const { return t5c_index_sound_at(handle_, i, &out) != 0; }
};
#endif
