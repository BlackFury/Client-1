#ifndef T5C_RUST_ASSET_PACKS_H
#define T5C_RUST_ASSET_PACKS_H
#include <cstddef>
#include <cstring>

#if defined(_WIN32)
#define T5C_ASSET_CALL __cdecl
#else
#define T5C_ASSET_CALL
#endif
extern "C" int T5C_ASSET_CALL t5c_asset_candidate(
    unsigned int kind, const unsigned char* name, std::size_t nameLen,
    std::size_t ordinal, unsigned char* output, std::size_t capacity);
extern "C" int T5C_ASSET_CALL t5c_png_fit_rgb16(
    const unsigned char* input, std::size_t inputSize,
    unsigned char* output, std::size_t outputSize,
    std::size_t width, std::size_t height, std::size_t pitch,
    unsigned short red, unsigned short green, unsigned short blue);

// Process-lifetime Rust-owned, straight RGBA8 cursor texture.
struct T5CCursorRgbaView {
    const unsigned char* pixels;
    std::size_t len;
    unsigned width, height;
    const char* path;
    unsigned rejected;
};
extern "C" int T5C_ASSET_CALL t5c_cursor_rgba(T5CCursorRgbaView* view);

// A decoded world asset is borrowed only while its native RAII guard
// holds the opaque lease. Identity is a monotonic Rust decoder generation.
struct T5CWorldRgbaView {
    const unsigned char* pixels; std::size_t len; unsigned width,height,scale,id;
    const void* lease;
};
extern "C" int T5C_ASSET_CALL t5c_world_sprite_acquire(const unsigned char* name,std::size_t len,
    unsigned width,unsigned height,T5CWorldRgbaView* view);
extern "C" int T5C_ASSET_CALL t5c_terrain_sprite_acquire(const unsigned char* name,std::size_t len,
    unsigned width,unsigned height,T5CWorldRgbaView* view);
extern "C" void T5C_ASSET_CALL t5c_world_sprite_release(const void* lease);
// Exact resolved provider identity; existing lease ABI is unchanged.
extern "C" int T5C_ASSET_CALL t5c_world_sprite_is_v10(const void* lease);
extern "C" unsigned T5C_ASSET_CALL t5c_world_sprite_character_provider(const void* lease);
struct T5CWorldV10CacheStats {
    unsigned long long hits,loads,rejected,evictions,bytes,entries,load_us,load_max_us,total_bytes,total_entries;
};
static_assert(sizeof(T5CWorldV10CacheStats)==80,"V10 cache statistics ABI");
extern "C" int T5C_ASSET_CALL t5c_world_v10_cache_stats(T5CWorldV10CacheStats* out);
extern "C" int T5C_ASSET_CALL t5c_world_character_cache_stats(unsigned provider,T5CWorldV10CacheStats* out);
extern "C" int T5C_ASSET_CALL t5c_terrain_asset_observed(const unsigned char* name,std::size_t len,
    unsigned width,unsigned height,unsigned mode,unsigned transparency,int ox1,int oy1,int ox2,int oy2,
    unsigned mirror,unsigned wrap);
struct T5CWorldRgbaLease {
    T5CWorldRgbaView view={};
    T5CWorldRgbaLease(const unsigned char* name,std::size_t len,unsigned w,unsigned h,bool terrain=false) {
        if(terrain) t5c_terrain_sprite_acquire(name,len,w,h,&view);
        else t5c_world_sprite_acquire(name,len,w,h,&view);
    }
    ~T5CWorldRgbaLease() {if(view.lease) t5c_world_sprite_release(view.lease);}
    T5CWorldRgbaLease(const T5CWorldRgbaLease&)=delete;
    T5CWorldRgbaLease& operator=(const T5CWorldRgbaLease&)=delete;
    explicit operator bool() const {return view.lease!=nullptr && view.id!=0;}
};

namespace t5c { namespace assets {
enum class Kind : unsigned int { Screen = 0, Audio = 1, Sprite = 2 };
inline bool Candidate(Kind kind, const char* name, std::size_t ordinal, char* path, std::size_t capacity)
{
    return name && t5c_asset_candidate(static_cast<unsigned int>(kind),
        reinterpret_cast<const unsigned char*>(name), std::strlen(name), ordinal,
        reinterpret_cast<unsigned char*>(path), capacity) != 0;
}
}}
#endif
