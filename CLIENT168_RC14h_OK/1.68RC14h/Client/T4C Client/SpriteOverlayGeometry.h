#ifndef T5C_SPRITE_OVERLAY_GEOMETRY_H
#define T5C_SPRITE_OVERLAY_GEOMETRY_H
#include <cstdint>

namespace t5c { namespace render {
struct OverlayRect { int left, top, right, bottom; };
struct OverlayGeometry { OverlayRect source, destination; int originX, originY; };

// Same half-open source/destination clipping as an unscaled RGB565 sprite blit.
// Limit sprite dimensions for the initial small final-layer sprite path.
inline bool ClipStaticOverlay(int x, int y, int width, int height,
                              const OverlayRect& clip, OverlayGeometry& out) {
    if (width <= 0 || height <= 0 || width > 512 || height > 512 ||
        clip.left < 0 || clip.top < 0 || clip.right <= clip.left ||
        clip.bottom <= clip.top || clip.right > 8192 || clip.bottom > 8192)
        return false;
    const auto right = static_cast<std::int64_t>(x) + width;
    const auto bottom = static_cast<std::int64_t>(y) + height;
    if (right <= clip.left || bottom <= clip.top || x >= clip.right || y >= clip.bottom)
        return false;
    const int l = x < clip.left ? clip.left : x;
    const int t = y < clip.top ? clip.top : y;
    const int r = right > clip.right ? clip.right : static_cast<int>(right);
    const int b = bottom > clip.bottom ? clip.bottom : static_cast<int>(bottom);
    out = {{l-x,t-y,r-x,b-y},{l,t,r,b},x,y};
    return true;
}
}} // namespace t5c::render
#endif
