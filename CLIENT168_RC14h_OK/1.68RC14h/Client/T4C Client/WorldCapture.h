#ifndef T5C_WORLD_CAPTURE_H
#define T5C_WORLD_CAPTURE_H
#include "WorldCaptureAbi.h"
#include "V2Sprite.h"
#include "RenderLaunch.h"

namespace t5c { namespace world_capture {

// Only used on sampled UpdateView calls. The old renderer still executes
// every draw synchronously, with its original ordering and return values.
class FrameScope {
public:
    FrameScope(LPDIRECTDRAWSURFACE preLight,unsigned width,unsigned height,bool normalWorld)
        : previous_(Active()) {
        // Nested passes do not leak into the outer sample.
        Active()=nullptr;
        if (previous_ || !normalWorld || !Enabled()) return;
        static thread_local unsigned long long frame=0,next=0;
        frame_ = ++frame;
        const auto now=GetTickCount64();
        if (now<next) return;
        next=now+5000;
        start_=now;
        handle_=t5c_world_capture_begin(width,height);
        if (!handle_) {
            t5c::render::TraceRenderLaunch("world-capture","sample allocation/geometry rejected; legacy rendering unchanged");
            return;
        }
        preLight_=preLight;
        backBuffer_=lpDXDirectDraw ? lpDXDirectDraw->GetBackBufferDirect() : nullptr;
        Active()=this;
    }
    ~FrameScope() {
        Active()=previous_;
        if (!handle_) return;
        Summary s={};
        if (!t5c_world_capture_finish(handle_,complete_?1u:0u,&s)) {
            t5c::render::TraceRenderLaunch("world-capture","sample finalization rejected; legacy rendering unchanged");
            return;
        }
        char msg[1024]={};
        sprintf_s(msg,sizeof(msg),
            "sample=%llu logical=%ux%u complete=%u elapsed_ms=%llu observed=%u retained=%u dropped=%u coverage=V2Sprite-only "
            "raw=%u nck=%u other=%u targets[prelight=%u backbuffer=%u other=%u] conservative[raw=%u nck=%u] "
            "mirror=%u wrap=%u special=%u clipped_out=%u named=%u phase_mask=0x%03x bad_phases=%u "
            "passes[terrain=%u water=%u anim=%u selection=%u shadow=%u objects=%u overlap=%u weather=%u lighting=%u postlight=%u] order_digest=%08x",
            frame_,s.width,s.height,s.completed,static_cast<unsigned long long>(GetTickCount64()-start_),s.seen,s.retained,s.dropped,
            s.raw,s.nck,s.other,s.preLight,s.backBuffer,s.otherTarget,s.basicRaw,s.basicNck,s.mirrored,s.wrapped,s.special,s.clippedOut,
            s.named,s.phaseMask,s.badPhases,s.phaseCounts[0],s.phaseCounts[1],s.phaseCounts[2],s.phaseCounts[3],s.phaseCounts[4],
            s.phaseCounts[5],s.phaseCounts[6],s.phaseCounts[7],s.phaseCounts[8],s.phaseCounts[9],s.digest);
        t5c::render::TraceRenderLaunch("world-capture",msg);
    }
    FrameScope(const FrameScope&)=delete;
    FrameScope& operator=(const FrameScope&)=delete;
    void Enter(Phase phase) { if(handle_) t5c_world_capture_phase(handle_,phase); }
    void Complete() { complete_=true; }

    static void Observe(const CV2Sprite& sprite,LONG x,LONG y,const V2SPRITEFX* fx,bool semi,unsigned char alpha) {
        auto* current=Active();
        if (!current || !sprite.m_lpV2SpriteInfo || !fx) return;
        const auto& h=sprite.m_lpV2SpriteInfo->Header;
        Command c={};
        c.comp=h.dwCompType;c.width=h.dwWidth;c.height=h.dwHeight;c.transparency=h.ushTransparency;c.transColor=h.ushTransColor;
        c.fx=fx->dwFX;c.alpha=alpha;c.x=x;c.y=y;
        const bool mirror=(fx->dwFX&FX_LEFTRIGHTMIRROR)!=0;
        c.offX=mirror?h.shOffX2:h.shOffX1;
        c.offY=mirror?h.shOffY2:h.shOffY1;
        auto* target=fx->lpDirectDrawSurface;
        c.target=target && target==current->preLight_ ? PreLight :
            (!target || target==current->backBuffer_ ? BackBuffer : Other);
        if (fx->lpClipRect) { c.geometryFlags|=HasClip;CopyRectValue(c.clip,*fx->lpClipRect); }
        if (fx->lpWrapRect) { c.geometryFlags|=HasWrap;CopyRectValue(c.wrap,*fx->lpWrapRect); }
        if (semi) c.geometryFlags|=SemiTransparent;
        // Name hash is only a trace discriminator. Palette variants and
        // dynamic resources may have the same name; never use it to cache pixels.
        if (!sprite.m_strName.empty()) {
            c.nameTag=2166136261u;
            const auto limit=sprite.m_strName.size()<256 ? sprite.m_strName.size() : 256;
            for (std::size_t i=0;i<limit;++i)
                c.nameTag=(c.nameTag^static_cast<unsigned char>(sprite.m_strName[i]))*16777619u;
        }
        t5c_world_capture_record(current->handle_,&c);
    }
private:
    static FrameScope*& Active() {
        static thread_local FrameScope* current=nullptr;
        return current;
    }
    static bool Enabled() {
        static const bool enabled=[]() {
            const bool on=t5c::render::EnvEquals("T5C_WORLD_CAPTURE","1");
            t5c::render::TraceRenderLaunch("world-capture",on ?
                "enabled: ordered diagnostic samples every 5 s; legacy renderer still active" :
                "disabled (set T5C_WORLD_CAPTURE=1 to sample); legacy renderer still active");
            return on;
        }();
        return enabled;
    }
    static void CopyRectValue(std::int32_t (&out)[4],const RECT& r) {
        out[0]=r.left;out[1]=r.top;out[2]=r.right;out[3]=r.bottom;
    }
    FrameScope* previous_=nullptr;
    void* handle_=nullptr;
    LPDIRECTDRAWSURFACE preLight_=nullptr,backBuffer_=nullptr;
    unsigned long long frame_=0,start_=0;
    bool complete_=false;
};
}}
#endif
