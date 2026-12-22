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

namespace t5c { namespace render {

// Frame-local command; retains the source so a failed GPU presentation can
// replay the *same* clipped legacy blit without sampling the cursor again.
// Only raw, opaque/color-keyed static sprites, no glow/alpha/outline/mirroring.
class StaticSpriteOverlay {
public:
    StaticSpriteOverlay() = default;
    ~StaticSpriteOverlay() { Reset(); }
    void Reset() { if (surface_) surface_->Release(); surface_ = nullptr; }
    StaticSpriteOverlay(const StaticSpriteOverlay&) = delete;
    StaticSpriteOverlay& operator=(const StaticSpriteOverlay&) = delete;

    bool Capture(CV2Sprite* sprite, int x, int y, const RECT& clip, bool interfaceSprite) {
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
};
// Commands can only be deferred over other compatible tail sprites. Before
// rendering any CPU-only operation, replay and clear the queue on the CPU.
class StaticSpriteBatch {
public:
    std::size_t Size() const { return queue_.Size(); }
    const StaticSpriteOverlay& At(std::size_t i) const { return queue_.At(i); }
    bool Capture(CV2Sprite* sprite, int x, int y, const RECT& clip, bool interfaceSprite) {
        return queue_.Append([&](StaticSpriteOverlay& entry) {
            return entry.Capture(sprite,x,y,clip,interfaceSprite);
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
            Capture(&sprite,x,y,*fx.lpClipRect,interfaceSprite)) return;
        FlushCpu(target);
        sprite.DrawSpriteN(x,y,&fx);
    }
private:
    OrderedOverlayQueue<StaticSpriteOverlay,8> queue_;
};

}} // namespace t5c::render
#endif
