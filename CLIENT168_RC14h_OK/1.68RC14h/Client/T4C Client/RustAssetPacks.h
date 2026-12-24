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

struct T5CWorldRgbaView {
    const unsigned char* pixels; std::size_t len; unsigned width,height,scale;
};
extern "C" int T5C_ASSET_CALL t5c_world_sprite_rgba(const unsigned char* name,std::size_t len,
    unsigned width,unsigned height,T5CWorldRgbaView* view);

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
