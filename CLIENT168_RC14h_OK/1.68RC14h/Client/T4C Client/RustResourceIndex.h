#ifndef T5C_RUST_RESOURCE_INDEX_H
#define T5C_RUST_RESOURCE_INDEX_H
#include <stddef.h>
#include <stdint.h>
#include <ctype.h>
#include <string.h>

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
    int __cdecl t5c_index_prepare_lookup(void* index, const unsigned char* fold);
    size_t __cdecl t5c_index_find(const void* index, const unsigned char* id, size_t len);
    size_t __cdecl t5c_index_palette_find(const void* index, const unsigned char* id, size_t len, int number);
    size_t __cdecl t5c_index_unique(const void* index);
    void __cdecl t5c_index_free(void* index);
}

// Rust owns the parsed index and named lookup for its entire lifetime.
// A separate Rust cache tracks native addresses and counts at these ordinals.
class T5cResourceIndex {
    void* handle_;
    T5cResourceIndex(const T5cResourceIndex&) = delete;
    T5cResourceIndex& operator=(const T5cResourceIndex&) = delete;
public:
    explicit T5cResourceIndex(void* handle = NULL) : handle_(handle) {}
    ~T5cResourceIndex() { t5c_index_free(handle_); }
    void Swap(T5cResourceIndex& other) { void* tmp = handle_; handle_ = other.handle_; other.handle_ = tmp; }
    void Reset() { t5c_index_free(handle_); handle_ = NULL; }
    bool PrepareLookup()
    {
        unsigned char fold[256];
        for (int i = 0; i < 256; ++i) fold[i] = static_cast<unsigned char>(tolower(i));
        return t5c_index_prepare_lookup(handle_, fold) != 0;
    }
    size_t Find(const char* id) const
    {
        return id ? t5c_index_find(handle_, reinterpret_cast<const unsigned char*>(id), strlen(id)) : static_cast<size_t>(-1);
    }
    size_t FindPalette(const char* id, int number) const
    {
        return id ? t5c_index_palette_find(handle_, reinterpret_cast<const unsigned char*>(id), strlen(id), number) : static_cast<size_t>(-1);
    }
    size_t Unique() const { return t5c_index_unique(handle_); }
    bool Valid() const { return handle_ != NULL; }
    size_t Count() const { return t5c_index_count(handle_); }
    size_t Skipped() const { return t5c_index_skipped(handle_); }
    uint64_t VsbEnd() const { return t5c_index_vsb_end(handle_); }
    bool Get(size_t i, T5cSpriteIndexEntry& out) const { return t5c_index_sprite_at(handle_, i, &out) != 0; }
    bool Get(size_t i, T5cPaletteIndexEntry& out) const { return t5c_index_palette_at(handle_, i, &out) != 0; }
    bool Get(size_t i, T5cSoundIndexEntry& out) const { return t5c_index_sound_at(handle_, i, &out) != 0; }
};
#endif
