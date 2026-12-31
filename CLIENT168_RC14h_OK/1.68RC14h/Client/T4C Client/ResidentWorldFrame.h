#ifndef T5C_RESIDENT_WORLD_FRAME_H
#define T5C_RESIDENT_WORLD_FRAME_H

#include "RenderLaunch.h"
#include "ResidentSpriteBatch.h"
#include "MotionCapture.h"
#include <vector>
#include <cstring>
#include <chrono>
#include <string>

namespace t5c { namespace render {

// CPU reference is retained for post-light text/effects and fallback. The
// lighting inputs and reference are immutable, same-thread, one-shot staging
// data. No GPU work or readback occurs while the old surfaces are locked.
inline bool ResidentWorldEnabled() {
    static const bool enabled=[] {
        const auto mode=ReadLaunchOptions().world;
        return mode.live && !mode.capture && !EnvEquals("T5C_WORLD_GPU_PATCH_LEGACY","1");
    }();
    return enabled;
}
inline bool ResidentNckEnabled() {
    static const bool enabled=ResidentWorldEnabled() && !EnvEquals("T5C_WORLD_GPU_NCK","0");
    return enabled;
}
inline bool ResidentRawEnabled() {
    static const bool enabled=ResidentWorldEnabled() && !EnvEquals("T5C_WORLD_GPU_RAW","0");
    return enabled;
}
inline bool ResidentSpritesEnabled() { return ResidentNckEnabled() || ResidentRawEnabled(); }
struct ResidentWorldFrame {
    ResidentSpriteBatch sprites;
    std::vector<unsigned char> source, light, reference;
    unsigned width=0,height=0,mode=0,mask=0,shift=0;
    unsigned cropX=0,cropY=0,cropW=0,cropH=0;
    bool Zoomed() const { return cropX!=0 || cropY!=0 || cropW!=width || cropH!=height; }
    bool ready=false,preparePending=false;
    void PrepareForGpu() {
        if(!preparePending) return;
        preparePending=false;
        const auto started=std::chrono::steady_clock::now();
        static const bool contours=EnvEquals("T5C_WORLD_HD_V11_CONTOURS","1") && EnvEquals("T5C_WORLD_HD","1");
        sprites.Prepare(source,width,height,contours);
        sprites.prepareUs=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-started).count());
    }
};
inline ResidentWorldFrame& ResidentFrame() {
    static thread_local ResidentWorldFrame frame;
    return frame;
}
// Exact rectangle passed to the legacy RGB565 stretch. An invalid or failed
// stretch must never present the unzoomed GPU world over the CPU frame.
inline void SetResidentCrop(long x,long y,long w,long h,bool blitOK) {
    auto& f=ResidentFrame();
    if (!f.ready) return;
    if (!blitOK || x<0 || y<0 || w<=0 || h<=0 ||
        static_cast<unsigned long long>(x)+w>f.width ||
        static_cast<unsigned long long>(y)+h>f.height) { f.ready=false;return; }
    f.cropX=static_cast<unsigned>(x);f.cropY=static_cast<unsigned>(y);
    f.cropW=static_cast<unsigned>(w);f.cropH=static_cast<unsigned>(h);
}
struct ScreenshotRequest {
    std::wstring directory;
    bool saved=false;
};
inline ScreenshotRequest& FrameScreenshot() {
    static thread_local ScreenshotRequest request;
    return request;
}
inline void ClearResidentFrame() { auto& f=ResidentFrame();f.ready=false;f.preparePending=false;f.sprites.Reset();WorldMotion().Reset(); }

// The old light loops operate on aligned 2x2 logical pixels. Limit this
// migration to the full-frame, zero-offset path before the zoom stretch. Other geometry
// remains the historical CPU renderer.
class ResidentLightCapture {
public:
    ResidentLightCapture(const unsigned char* src,const unsigned char* dst,
        long sp,long dp,const unsigned short* light,unsigned w,unsigned h,
        bool simple,bool geometrySupported) : dest_(dst),pitch_(dp) {
        auto& f=ResidentFrame();
        f.ready=false;f.preparePending=false;
        if (!ResidentWorldEnabled()) return;
        if (!geometrySupported || !src || !dst || !light ||
            w<2 || h<2 || w>2048 || h>2048 || (w&1) || (h&1) ||
            sp<static_cast<long>(w*2) || dp<static_cast<long>(w*2) ||
            (sp&1) || (dp&1)) {
            static thread_local bool reported=false;
            if (!reported) {
                reported=true;
                char msg[160]={};
                sprintf_s(msg,sizeof(msg),"unsupported geometry; CPU fallback logical=%ux%u pitch=%ld/%ld logical_full=%u",
                    w,h,sp,dp,geometrySupported?1u:0u);
                TraceRenderLaunch("world-resident",msg);
            }
            return;
        }
        try {
            const size_t row=static_cast<size_t>(w)*2;
            f.source.resize(row*h);
            f.reference.resize(row*h);
            if (static_cast<size_t>(sp)==row) std::memcpy(f.source.data(),src,row*h);
            else for(unsigned y=0;y<h;++y)
                std::memcpy(f.source.data()+row*y,src+static_cast<size_t>(sp)*y,row);
            f.mode=simple?1u:0u;
            f.mask=0;f.shift=0;
            if(simple) {
                unsigned mask=0,shift=0;
                std::memcpy(&mask,light,4);std::memcpy(&shift,light+2,4);
                if (shift>5 || (mask&0xffffu)!=(mask>>16)) return;
                f.mask=mask&0xffffu; f.shift=shift;
                f.light.assign(2,0);
            } else {
                const size_t n=static_cast<size_t>(w/2)*(h/2)*2;
                const auto* p=reinterpret_cast<const unsigned char*>(light);
                f.light.assign(p,p+n);
            }
            f.width=w; f.height=h;
            f.cropX=f.cropY=0;f.cropW=w;f.cropH=h;
            // Prepare alters only the immutable upload copy, never the CPU surface.
            if (ResidentSpritesEnabled()) {
                // Capture ends here. Ownership and the packed common shadow
                // mask are prepared from this immutable frame by the presenter.
                f.sprites.commonShadows.Seal();f.sprites.Seal();f.preparePending=true;
            }
            active_=true;
        } catch (...) { active_=false; }
    }
    void Complete() {
        if (!active_) return;
        auto& f=ResidentFrame();
        const size_t row=static_cast<size_t>(f.width)*2;
        if (static_cast<size_t>(pitch_)==row) std::memcpy(f.reference.data(),dest_,row*f.height);
        else for(unsigned y=0;y<f.height;++y)
            std::memcpy(f.reference.data()+row*y,dest_+static_cast<size_t>(pitch_)*y,row);
        f.ready=true;
        static thread_local bool reported=false;
        if (!reported) {
            reported=true;
            char msg[128]={};
            sprintf_s(msg,sizeof(msg),"lighting inputs captured logical=%ux%u mode=%u; CPU reference retained",f.width,f.height,f.mode);
            TraceRenderLaunch("world-resident",msg);
        }
        active_=false;
    }
    ResidentLightCapture(const ResidentLightCapture&)=delete;
    ResidentLightCapture& operator=(const ResidentLightCapture&)=delete;
private:
    const unsigned char* dest_;
    long pitch_;
    bool active_=false;
};
}}
#endif
