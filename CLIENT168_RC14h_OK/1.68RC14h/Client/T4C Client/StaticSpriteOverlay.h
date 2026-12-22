#ifndef T5C_STATIC_SPRITE_OVERLAY_H
#define T5C_STATIC_SPRITE_OVERLAY_H

#include <windows.h>
#include <climits>
#include "SurfaceCompat.h"
#include "LegacyRgb565Surface.h"
#include "SpriteOverlayGeometry.h"
#include "V2Sprite.h"
#include "OrderedOverlayQueue.h"
#include "RenderLaunch.h"
#include "RustAssetPacks.h"
#include <cstdio>

namespace t5c { namespace render {

// Cached immutable view; no filesystem or decode operation on each frame.
// Selection and failure diagnostics are deliberately emitted only once.
inline const T5CCursorRgbaView& NativeCursorAsset() {
    static const T5CCursorRgbaView view = []() {
        T5CCursorRgbaView asset = {};
        char option[8] = {};
        if (GetEnvironmentVariableA("T5C_PNG_CURSOR",option,sizeof(option)) == 1 && option[0]=='0') {
            TraceRenderLaunch("cursor-png", "native PNG cursor disabled by T5C_PNG_CURSOR=0; using historical cursor");
            return asset;
        }
        if (t5c_cursor_rgba(&asset) && asset.pixels && asset.path && asset.width && asset.height) {
            char message[384] = {};
            sprintf_s(message,sizeof(message),"selected %s (%ux%u straight RGBA8; %u rejected candidates)",
                asset.path,asset.width,asset.height,asset.rejected);
            TraceRenderLaunch("cursor-png",message);
        } else {
            char message[160] = {};
            sprintf_s(message,sizeof(message),"no valid PNG cursor (%u rejected candidates); using historical cursor",asset.rejected);
            TraceRenderLaunch("cursor-png",message);
            asset = {};
        }
        return asset;
    }();
    return view;
}


// Frame-local command; retains the source so a failed GPU presentation can
// replay the *same* clipped legacy blit without sampling the cursor again.
// Only raw, opaque/color-keyed static sprites, no glow/alpha/outline/mirroring.
class StaticSpriteOverlay {
public:
    StaticSpriteOverlay() = default;
    ~StaticSpriteOverlay() { Reset(); }
    void Reset() { if (surface_) surface_->Release(); surface_ = nullptr; native_ = {}; }
    StaticSpriteOverlay(const StaticSpriteOverlay&) = delete;
    StaticSpriteOverlay& operator=(const StaticSpriteOverlay&) = delete;

    bool Capture(CV2Sprite* sprite, int x, int y, const RECT& clip, bool interfaceSprite, bool normalCursor) {
        if (surface_ || !sprite || !sprite->m_lpV2SpriteInfo) return false;
        const auto& info = *sprite->m_lpV2SpriteInfo;
        const auto& h = info.Header;
        if (h.dwCompType != COMP_DD || h.ushTransparency > 3 || !info.Data.lpDDSurface)
            return false;
        const auto ox = static_cast<std::int64_t>(x) + h.shOffX1;
        const auto oy = static_cast<std::int64_t>(y) + h.shOffY1;
        if (ox < INT_MIN || ox > INT_MAX || oy < INT_MIN || oy > INT_MAX)
            return false;
        if (!ClipStaticOverlay(static_cast<int>(ox), static_cast<int>(oy),
                               h.dwWidth, h.dwHeight,
                               {static_cast<int>(clip.left),static_cast<int>(clip.top),static_cast<int>(clip.right),static_cast<int>(clip.bottom)}, geometry_)) return false;
        auto* src = info.Data.lpDDSurface;
        DDSURFACEDESC desc = {};
        desc.dwSize = sizeof(desc);
        if (FAILED(src->GetSurfaceDesc(&desc)) || !IsGameRgb565(desc.ddpfPixelFormat) ||
            desc.dwWidth < h.dwWidth || desc.dwHeight < h.dwHeight) return false;
        if (h.ushTransparency && FAILED(src->GetColorKey(DDCKEY_SRCBLT, &key_))) return false;
        src->AddRef();
        surface_ = src;
        width_ = h.dwWidth;
        height_ = h.dwHeight;
        keyed_ = h.ushTransparency != 0;
        interface_ = interfaceSprite;
        // The old sprite remains retained for an exact CPU replay if the
        // new PNG cannot be staged. Its replacement uses the cursor's logical
        // point as the top-left hotspot, not historical artwork offsets.
        if (normalCursor) {
            const auto& png = NativeCursorAsset();
            if (png.pixels && png.width <= 512 && png.height <= 512 &&
                ClipStaticOverlay(x,y,png.width,png.height,
                    {static_cast<int>(clip.left),static_cast<int>(clip.top),static_cast<int>(clip.right),static_cast<int>(clip.bottom)},nativeGeometry_)) {
                native_ = png;
            }
        }
        return true;
    }

    bool Valid() const { return surface_ != nullptr; }
    LPDIRECTDRAWSURFACE Surface() const { return surface_; }
    unsigned Width() const { return width_; }
    unsigned Height() const { return height_; }
    bool Keyed() const { return keyed_; }
    bool InterfaceSprite() const { return interface_; }
    DDCOLORKEY Key() const { return key_; }
    const OverlayGeometry& Geometry() const { return geometry_; }
    const T5CCursorRgbaView& Native() const { return native_; }
    const OverlayGeometry& NativeGeometry() const { return nativeGeometry_; }

    HRESULT ReplayCpu(LPDIRECTDRAWSURFACE target) const {
        if (!target || !surface_) return E_INVALIDARG;
        RECT src = {geometry_.source.left,geometry_.source.top,geometry_.source.right,geometry_.source.bottom};
        RECT dst = {geometry_.destination.left,geometry_.destination.top,geometry_.destination.right,geometry_.destination.bottom};
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.ddckSrcColorkey = key_;
        return target->Blt(&dst,surface_,&src,DDBLT_WAIT | (keyed_ ? DDBLT_KEYSRCOVERRIDE : 0),keyed_ ? &fx : nullptr);
    }

private:
    LPDIRECTDRAWSURFACE surface_ = nullptr;
    unsigned width_ = 0, height_ = 0;
    bool keyed_ = false, interface_ = false;
    DDCOLORKEY key_ = {};
    OverlayGeometry geometry_ = {};
    T5CCursorRgbaView native_ = {};
    OverlayGeometry nativeGeometry_ = {};
};
// Commands can only be deferred over other compatible tail sprites. Before
// rendering any CPU-only operation, replay and clear the queue on the CPU.
class StaticSpriteBatch {
public:
    std::size_t Size() const { return queue_.Size(); }
    const StaticSpriteOverlay& At(std::size_t i) const { return queue_.At(i); }
    bool Capture(CV2Sprite* sprite, int x, int y, const RECT& clip, bool interfaceSprite, bool normalCursor) {
        return queue_.Append([&](StaticSpriteOverlay& entry) {
            return entry.Capture(sprite,x,y,clip,interfaceSprite,normalCursor);
        });
    }
    void FlushCpu(LPDIRECTDRAWSURFACE target) {
        if (!queue_.Flush([&](const StaticSpriteOverlay& entry) {
            return SUCCEEDED(entry.ReplayCpu(target));
        })) TraceRenderLaunch("sprite", "CPU replay of ordered sprite layer failed");
    }
    // Only the explicit raw backbuffer blit is eligible. FX requiring
    // different targets, wrapping, mirroring or blending are barriers.
    void DrawOrQueue(CV2Sprite& sprite, int x, int y, V2SPRITEFX& fx,
                     LPDIRECTDRAWSURFACE target, bool defer, bool interfaceSprite) {
        if (defer && fx.lpClipRect && !fx.dwFX && !fx.lpWrapRect && !fx.lpDirectDrawSurface &&
            Capture(&sprite,x,y,*fx.lpClipRect,interfaceSprite,false)) return;
        FlushCpu(target);
        sprite.DrawSpriteN(x,y,&fx);
    }
private:
    OrderedOverlayQueue<StaticSpriteOverlay,8> queue_;
};

}} // namespace t5c::render
#endif
