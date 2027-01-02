#ifndef T5C_WORLD_CAPTURE_H
#define T5C_WORLD_CAPTURE_H
#include "WorldCaptureAbi.h"
#include "V2Sprite.h"
#include "RenderLaunch.h"
#include "ResidentWorldFrame.h"
#include <vector>
#include <chrono>
#include <array>

#include "WorldProbeAbi.h"
#include "WorldBatchCapture.h"
#include "RustNckDraw.h"
#include "WorldLivePatch.h"
#include "SpriteReferenceDiagnostic.h"
#include "ArmorSignReference.h"
#include "RustAssetPacks.h"
#include "TerrainBenchCache.h"
#include "TerrainSelection.h"
#include "ReferenceLogBudget.h"
#include <mutex>
#include <atomic>

namespace t5c { namespace world_capture {

// Inventory is scoped to the real map-assembly target, not a global
// frame or a guessed tile name. The map can be built outside UpdateView
// and on a different thread from the renderer.
class TerrainInventoryScope {
public:
    explicit TerrainInventoryScope(LPDIRECTDRAWSURFACE target): previous_(Target()) {
        static const bool enabled=t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1");
        Target()=(enabled || BenchEnabled())?target:nullptr;
    }
    ~TerrainInventoryScope() {Target()=previous_;}
    TerrainInventoryScope(const TerrainInventoryScope&)=delete;
    TerrainInventoryScope& operator=(const TerrainInventoryScope&)=delete;
    static void Observe(const CV2Sprite& sprite,const V2SPRITEFX* fx) {
        static const bool enabled=t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1");
        if(!enabled || !Target() || !fx || fx->lpDirectDrawSurface!=Target() || !sprite.m_lpV2SpriteInfo ||
           sprite.m_strName.empty() || (fx->dwFX&FX_NODRAW)) return;
        const auto& h=sprite.m_lpV2SpriteInfo->Header;
        const auto started=std::chrono::steady_clock::now();
        t5c_terrain_asset_observed(reinterpret_cast<const unsigned char*>(sprite.m_strName.data()),
            sprite.m_strName.size(),h.dwWidth,h.dwHeight,h.dwCompType,h.ushTransparency,
            h.shOffX1,h.shOffY1,h.shOffX2,h.shOffY2,(fx->dwFX&FX_LEFTRIGHTMIRROR)?1u:0u,fx->lpWrapRect?1u:0u);
        CallCount().fetch_add(1,std::memory_order_relaxed);
        CallUs().fetch_add(static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-started).count()),std::memory_order_relaxed);
    }
    static unsigned long long InventoryCalls() {return CallCount().load(std::memory_order_relaxed);}
    static unsigned long long InventoryUs() {return CallUs().load(std::memory_order_relaxed);}
    static bool BenchEnabled() {
        static const bool enabled=t5c::render::EnvEquals("T5C_WORLD_HD","1") &&
            t5c::render::ResidentSpritesEnabled();
        return enabled;
    }
    static bool BenchTarget(LPDIRECTDRAWSURFACE target) {return BenchEnabled() && target && target==Target();}
private:
    static std::atomic<unsigned long long>& CallCount() {static std::atomic<unsigned long long> value{0};return value;}
    static std::atomic<unsigned long long>& CallUs() {static std::atomic<unsigned long long> value{0};return value;}
    static LPDIRECTDRAWSURFACE& Target() {static thread_local LPDIRECTDRAWSURFACE target=nullptr;return target;}
    LPDIRECTDRAWSURFACE previous_;
};

// A Sprite (not a CV2Sprite) is used for the actual blended tile.
// Associate its surface with the source identities only for its synchronous
// DrawSprite call on this thread. No global current tile or guessed geometry.
class TerrainTransitionScope {
public:
    using Tile=t5c::terrain_bench::TransitionTile;
    static bool Enabled(LPDIRECTDRAWSURFACE target) {
        static const bool enabled=!t5c::render::EnvEquals("T5C_WORLD_HD_TRANSITIONS","0");
        return enabled && TerrainInventoryScope::BenchTarget(target);
    }
    TerrainTransitionScope(const Tile* mix,LPDIRECTDRAWSURFACE source,LPDIRECTDRAWSURFACE target,
                           const CV2Sprite& a,const CV2Sprite& b,const CV2Sprite& mask,RECT* wrap)
        : tile(mix),materials{&a,&b},selector(mask),surface(source),previous_(Active()) {
        Active()=mix && source?this:nullptr;
        if(!Active()) return;
        static const bool inventory=t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1");
        if(inventory) {
            V2SPRITEFX fx={};fx.lpDirectDrawSurface=target;fx.lpWrapRect=wrap;
            TerrainInventoryScope::Observe(a,&fx);TerrainInventoryScope::Observe(b,&fx);
        }
    }
    ~TerrainTransitionScope() {Active()=previous_;}
    TerrainTransitionScope(const TerrainTransitionScope&)=delete;
    TerrainTransitionScope& operator=(const TerrainTransitionScope&)=delete;
    static const TerrainTransitionScope* For(LPDIRECTDRAWSURFACE source) {
        const auto* scope=Active();
        return scope && scope->surface==source?scope:nullptr;
    }
    static bool Eligible(const CV2Sprite& material) {
        if(!material.m_lpV2SpriteInfo || material.m_strName.empty() || material.m_strName.size()>96) return false;
        const auto& h=material.m_lpV2SpriteInfo->Header;
        // GetSurfaceMemory returns the original raw image in this mode.
        // Other modes rasterize through a temporary surface, whose UVs
        // and coverage may be different: leave them with the CPU.
        return h.dwCompType==COMP_DD && h.dwWidth==Tile::Width && h.dwHeight==Tile::Height;
    }
    const Tile* tile;
    const CV2Sprite* materials[2];
    const CV2Sprite& selector;
private:
    static const TerrainTransitionScope*& Active() {
        static thread_local const TerrainTransitionScope* scope=nullptr;return scope;
    }
    LPDIRECTDRAWSURFACE surface;
    const TerrainTransitionScope* previous_;
};

// Live is explicitly opt-in. The diagnostic remains a separate CPU-reference
// path. Live GPU patches are published synchronously at the exact NCK call site.
class FrameScope {
public:
    FrameScope(LPDIRECTDRAWSURFACE preLight,unsigned width,unsigned height,bool normalWorld)
        : previous_(Active()) {
        // A newly begun world update invalidates an unpresented snapshot.
        if (!previous_) t5c::render::ClearResidentFrame();
        // Nested passes do not leak into the outer sample.
        Active()=nullptr;
        if (previous_ || !normalWorld) return;
        phaseWidth_=width;phaseHeight_=height;
        phaseStart_=PhaseClock::now();phaseTiming_=true;
        // A live scope spans every normal UpdateView; diagnostic sampling
        // still uses the original five-second interval and original CPU draw.
        live_=LiveEnabled() && preLight && width && height &&
            width<=BatchCapture::MaxSide && height<=BatchCapture::MaxSide;
        resident_=t5c::render::ResidentSpritesEnabled() && preLight && width && height &&
            width<=BatchCapture::MaxSide && height<=BatchCapture::MaxSide;
        motion_=t5c::render::ResidentWorldEnabled() && t5c::render::MotionEnabled() &&
            preLight && width && height && width<=BatchCapture::MaxSide && height<=BatchCapture::MaxSide;
        if (resident_) t5c::render::ResidentFrame().sprites.Reset(width,height);
        if (live_ || resident_ || motion_ || t5c::armor_reference::Enabled()) {
            preLight_=preLight;probeWidth_=width;probeHeight_=height;
            Active()=this;
        }
        if (!Enabled()) return;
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
        probeWidth_=width;probeHeight_=height;
        probe_.SetSize(width,height);
        backBuffer_=lpDXDirectDraw ? lpDXDirectDraw->GetBackBufferDirect() : nullptr;
        Active()=this;
    }
    ~FrameScope() {
        Active()=previous_;
        if (live_) FinishLive();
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
        FinishProbe();
    }
    FrameScope(const FrameScope&)=delete;
    FrameScope& operator=(const FrameScope&)=delete;
    void Enter(Phase phase) {
        if(phaseTiming_) {
            if(phase!=static_cast<Phase>(static_cast<unsigned>(referencePhase_)+1)) phaseTiming_=false;
            else RecordPhase();
        }
        referencePhase_=phase;
        if(handle_) t5c_world_capture_phase(handle_,phase);
        inShadowPass_=phase==Shadow;
        static const bool common=!t5c::render::EnvEquals("T5C_WORLD_GPU_COMMON_SHADOWS","0") &&
            !t5c::render::EnvEquals("T5C_WORLD_GPU_SHADOWS","0");
        if(inShadowPass_ && common && resident_ && initializedWidth_>=probeWidth_ && initializedHeight_>=probeHeight_) {
            auto& layer=t5c::render::ResidentFrame().sprites.commonShadows;
            const auto start=PhaseClock::now();
            layer.Begin(probeWidth_,probeHeight_);
            shadowInitUs_=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(PhaseClock::now()-start).count());
        }
        // The entire pre-object surface was initialized by the terrain blit.
        // Capture after water/animation/selection, before shadow/object draws.
        static const bool layers=!t5c::render::EnvEquals("T5C_WORLD_GPU_LAYERS","0");
        if (phase==Shadow && layers && resident_ && motion_ && initializedWidth_>=probeWidth_ && initializedHeight_>=probeHeight_) {
            auto& batch=t5c::render::ResidentFrame().sprites;
            const RECT rect={0,0,static_cast<LONG>(probeWidth_),static_cast<LONG>(probeHeight_)};
            const auto start=PhaseClock::now();
            if(CopyRegion(preLight_,rect,batch.backdrop,BatchCapture::MaxSide)) batch.MarkBackdrop();
            else batch.backdrop.clear();
            shadowBackdropUs_=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(PhaseClock::now()-start).count());
        }
    }
    // Track only the native assembly surface, never a second drawing of a tile.
    static void TerrainBenchReset() {
        if(!TerrainInventoryScope::BenchEnabled()) return;
        auto& state=BenchState();std::lock_guard<std::mutex> guard(state.mutex);
        state.fractal.Reset();state.smooth.Reset();
    }
    static void TerrainBenchCopy(HRESULT hr,const RECT& src,const RECT& dst) {
        if(!TerrainInventoryScope::BenchEnabled()) return;
        auto& state=BenchState();std::lock_guard<std::mutex> guard(state.mutex);
        try {
            if(hr==DD_OK) state.copyCapacity+=state.smooth.CopyFrom(state.fractal,BenchRect(src),BenchRect(dst));
            else state.smooth.Erase(BenchRect(dst));
        } catch(...) {state.smooth.Reset();}
    }
    void TerrainBenchPresent(HRESULT hr,const RECT& src,const RECT& dst) {
        if(hr!=DD_OK || !resident_ || !TerrainInventoryScope::BenchEnabled()) return;
        auto& state=BenchState();
        try {
            using Batch=t5c::render::ResidentSpriteBatch;
            static const unsigned limit=t5c::render::EnvEquals("T5C_WORLD_HD_LEGACY_LIMIT","1")?224u:Batch::MaxTerrainDraws;
            static thread_local unsigned long long next=0;
            static thread_local unsigned frames=0,peakEligible=0,peakRefused=0;
            static thread_local unsigned long long sumEligible=0,sumRetained=0,sumLimit=0,sumBytes=0,sumInvalid=0,sumAllocation=0,sumMask=0,sumBuild=0;
            const auto now=GetTickCount64();const bool report=now>=next;
            unsigned examples=0;
            auto& batch=t5c::render::ResidentFrame().sprites;
            const t5c::terrain_bench::Rect frame={0,0,static_cast<int>(probeWidth_),static_cast<int>(probeHeight_)};
            size_t fractalRecords=0,smoothRecords=0;
            unsigned long long transitionCalls=0,transitionSelected=0,transitionRetained=0,transitionAlpha=0,
                transitionCapacity=0,transitionMissing=0,transitionUs=0,copyCapacity=0,fractalCapacity=0,smoothCapacity=0,
                assemblyLookup=0,assemblyUnavailable=0;
            {
                std::lock_guard<std::mutex> guard(state.mutex);
                batch.terrainSelection=t5c::terrain_bench::SelectTerrain(state.smooth,BenchRect(src),BenchRect(dst),frame,batch,limit,
                    [&](const t5c::terrain_bench::Candidate& item,unsigned cx,unsigned cy,const char* reason) {
                        if(!report || examples>=6) return;
                        ++examples;
                        const auto& p=*item.patch;const auto& r=item.dst;
                        char msg[256]={};sprintf_s(msg,sizeof(msg),"terrain-refused: name=%.96s dest=%d,%d,%d,%d crop=%u,%u mirror=%u reason=%s",
                            p.name.c_str(),r.l,r.t,r.r,r.b,cx,cy,p.mirror?1u:0u,reason);
                        t5c::render::TraceRenderLaunch("world-hd",msg);
                    });
                fractalRecords=state.fractal.Patches().size();smoothRecords=state.smooth.Patches().size();
                fractalCapacity=state.fractal.CapacityRejects();smoothCapacity=state.smooth.CapacityRejects();
                assemblyLookup=state.assemblyLookup;assemblyUnavailable=state.assemblyUnavailable;
                transitionCalls=state.transitionCalls;transitionSelected=state.transitionSelected;
                transitionRetained=state.transitionRetained;transitionAlpha=state.transitionAlpha;
                transitionCapacity=state.transitionCapacity;transitionMissing=state.transitionMissing;
                transitionUs=state.transitionUs;copyCapacity=state.copyCapacity;
            }
            const auto& q=batch.terrainSelection;
            ++frames;sumEligible+=q.eligible;sumRetained+=q.retained;sumLimit+=q.limit;sumBytes+=q.bytes;
            sumInvalid+=q.invalid;sumAllocation+=q.allocation;sumMask+=q.maskBytes;sumBuild+=q.buildUs;
            peakEligible=(std::max)(peakEligible,q.eligible);peakRefused=(std::max)(peakRefused,q.eligible-q.retained);
            // Per-frame counters, one periodic aggregate (plus bounded examples).
            if(report) {
                next=now+5000;
                char msg[768]={};sprintf_s(msg,sizeof(msg),
                    "terrain-hd: visible_records=%u eligible_records=%u refused_limit=%u refused_bytes=%u refused_invalid=%u refused_allocation=%u refused_metadata=%u reference_pixels=%u staged_bytes=%u stage_us=%llu reserved=%u cache_records=%zu/%zu cache_capacity_total=%llu/%llu copy_capacity_total=%llu assembly_lookup_total=%llu assembly_unavailable_total=%llu inventory_calls_total=%llu inventory_us_total=%llu",
                    q.retained,q.eligible,q.limit,q.bytes,q.invalid,q.allocation,q.metadata,q.pixels,q.maskBytes,q.buildUs,limit,
                    fractalRecords,smoothRecords,fractalCapacity,smoothCapacity,copyCapacity,assemblyLookup,assemblyUnavailable,TerrainInventoryScope::InventoryCalls(),TerrainInventoryScope::InventoryUs());
                t5c::render::TraceRenderLaunch("world-hd",msg);
                sprintf_s(msg,sizeof(msg),"terrain-selection: frames=%u peak_eligible=%u peak_refused=%u eligible_total=%llu retained_total=%llu refused_limit_total=%llu refused_bytes_total=%llu refused_invalid_total=%llu refused_allocation_total=%llu mask_bytes_total=%llu build_mean_us=%llu",
                    frames,peakEligible,peakRefused,sumEligible,sumRetained,sumLimit,sumBytes,sumInvalid,sumAllocation,sumMask,sumBuild/frames);
                t5c::render::TraceRenderLaunch("world-hd",msg);
                frames=peakEligible=peakRefused=0;sumEligible=sumRetained=sumLimit=sumBytes=sumInvalid=sumAllocation=sumMask=sumBuild=0;
                sprintf_s(msg,sizeof(msg),
                    "terrain-transition: active=%u fragments_total=%llu selected_cells_total=%llu certified_cells_total=%llu absent_or_unsupported_total=%llu alpha_rejected_total=%llu cache_capacity_cells_total=%llu assembly_us_total=%llu",
                    !t5c::render::EnvEquals("T5C_WORLD_HD_TRANSITIONS","0")?1u:0u,
                    transitionCalls,transitionSelected,transitionRetained,transitionMissing,transitionAlpha,transitionCapacity,transitionUs);
                t5c::render::TraceRenderLaunch("world-hd",msg);
            }
        } catch(...) {} // CPU terrain is already intact
    }
    static void TerrainUncertainWrite(LPDIRECTDRAWSURFACE target,const RECT& dst) {
        if(!TerrainInventoryScope::BenchTarget(target)) return;
        auto& state=BenchState();std::lock_guard<std::mutex> guard(state.mutex);
        state.fractal.Erase(BenchRect(dst));
    }
    static bool TerrainAssetValid(const T5CWorldRgbaLease& asset,unsigned w,unsigned h) {
        const auto& v=asset.view;
        return asset && w && h && w<=BatchCapture::MaxSprite && h<=BatchCapture::MaxSprite &&
            (v.scale==1 || v.scale==2 || v.scale==4) && v.width==w*v.scale && v.height==h*v.scale &&
            v.len==static_cast<size_t>(v.width)*v.height*4;
    }
    static void TerrainReport(const std::string& name,unsigned w,unsigned h,bool found,bool valid,unsigned mismatch,const char* path) {
        static thread_local t5c::reference_log::WindowBudget<64> samples;
        unsigned hash=2166136261u;
        for(unsigned char c:name) hash=t5c::reference_log::Mix(hash,c);
        for(unsigned v:{w,h,found?1u:0u,valid?1u:0u,mismatch?1u:0u}) hash=t5c::reference_log::Mix(hash,v);
        if(samples.Accept(GetTickCount64(),hash)) {
            char msg[256]={};sprintf_s(msg,sizeof(msg),"terrain-hd: %s name=%.96s logical=%ux%u found=%u certified_write=%u mask_mismatches=%u; CPU reference retained",
                path,name.c_str(),w,h,found?1u:0u,valid?1u:0u,mismatch);
            t5c::render::TraceRenderLaunch("world-hd",msg);
        }
    }
    // Called after the real legacy Sprite (not CV2Sprite) Blt. Unknown
    // composites must invalidate previous HD ownership, including same-color
    // CPU writes; only the named binary transition can claim new cells.
    static void TerrainTransitionWrite(LPDIRECTDRAWSURFACE target,LPDIRECTDRAWSURFACE source,
                                       const RECT& dst,const RECT& src,HRESULT hr,bool uncertain) {
        if(!TerrainInventoryScope::BenchTarget(target)) return;
        const auto r=BenchRect(dst);
        if(!r.valid()) return;
        const auto* context=TerrainTransitionScope::For(source);
        auto& state=BenchState();std::lock_guard<std::mutex> guard(state.mutex);
        if(!context || uncertain || hr!=DD_OK) {state.fractal.Erase(r);return;}
        const auto start=PhaseClock::now();
        try {
            using namespace t5c::terrain_bench;
            const auto& a=*context->materials[0];const auto& b=*context->materials[1];
            const bool ea=TerrainTransitionScope::Eligible(a),eb=TerrainTransitionScope::Eligible(b);
            const T5CWorldRgbaLease la(reinterpret_cast<const unsigned char*>(a.m_strName.data()),ea?a.m_strName.size():0,
                TransitionTile::Width,TransitionTile::Height,true);
            const T5CWorldRgbaLease lb(reinterpret_cast<const unsigned char*>(b.m_strName.data()),eb?b.m_strName.size():0,
                TransitionTile::Width,TransitionTile::Height,true);
            const bool fa=ea && TerrainAssetValid(la,TransitionTile::Width,TransitionTile::Height);
            const bool fb=eb && TerrainAssetValid(lb,TransitionTile::Width,TransitionTile::Height);
            const TransitionAsset assets[2]={{&a.m_strName,fa?la.view.pixels:nullptr,fa?la.view.scale:0},
                                              {&b.m_strName,fb?lb.view.pixels:nullptr,fb?lb.view.scale:0}};
            const auto result=state.fractal.RecordTransition(*context->tile,BenchRect(src),r,assets);
            ++state.transitionCalls;
            for(unsigned m=0;m<2;++m) {
                state.transitionSelected+=result.selected[m];state.transitionRetained+=result.retained[m];
                state.transitionAlpha+=result.alphaRejected[m];state.transitionCapacity+=result.capacityRejected[m];
                if(!assets[m].hd) state.transitionMissing+=result.selected[m];
            }
            state.transitionUs+=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(PhaseClock::now()-start).count());
            static const bool inventory=t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1");
            if(fa || fb || inventory) {
                static thread_local t5c::reference_log::WindowBudget<48> samples;
                static thread_local t5c::reference_log::UniqueBudget<24> startupSamples;
                unsigned hash=2166136261u;
                for(const auto* name:{&a.m_strName,&b.m_strName,&context->selector.m_strName})
                    hash=t5c::reference_log::Text(hash,name->c_str());
                hash=t5c::reference_log::Mix(hash,(fa?1u:0u)|(fb?2u:0u));
                if(inventory?samples.Accept(GetTickCount64(),hash):startupSamples.Accept(hash)) {
                    char msg[640]={};sprintf_s(msg,sizeof(msg),
                        "terrain-transition: A=%.96s B=%.96s mask=%.96s src=%ld,%ld,%ld,%ld dst=%ld,%ld,%ld,%ld raw=%u/%u hd=%u/%u selected=%u/%u retained=%u/%u alpha_rejected=%u/%u capacity_rejected=%u/%u certified=%u",
                        a.m_strName.c_str(),b.m_strName.c_str(),context->selector.m_strName.c_str(),
                        src.left,src.top,src.right,src.bottom,dst.left,dst.top,dst.right,dst.bottom,
                        ea?1u:0u,eb?1u:0u,fa?1u:0u,fb?1u:0u,result.selected[0],result.selected[1],
                        result.retained[0],result.retained[1],result.alphaRejected[0],result.alphaRejected[1],
                        result.capacityRejected[0],result.capacityRejected[1],result.valid?1u:0u);
                    t5c::render::TraceRenderLaunch("world-hd",msg);
                }
            }
        } catch(...) {state.fractal.Erase(r);}
    }
    // Called after each real RAW blit, including circular fragments.
    static void TerrainRawWrite(LPDIRECTDRAWSURFACE target,LPDIRECTDRAWSURFACE source,
                                const RECT& dst,const RECT& src,bool keyed,HRESULT hr,
                                const std::string& name,unsigned logicalW,unsigned logicalH,bool mirrored) {
        if(!TerrainInventoryScope::BenchTarget(target)) return;
        const auto r=BenchRect(dst),sourceRect=BenchRect(src);
        if(!r.valid()) return;
        auto& state=BenchState();std::lock_guard<std::mutex> guard(state.mutex);
        if(hr!=DD_OK) {state.fractal.Erase(r);return;}
        try {
            const T5CWorldRgbaLease asset(reinterpret_cast<const unsigned char*>(name.data()),name.size(),logicalW,logicalH,true);
            const bool found=TerrainAssetValid(asset,logicalW,logicalH);
            ++state.assemblyLookup;if(!found) ++state.assemblyUnavailable;
            static const bool terrainDiagnostics=t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1");
            if(!found && terrainDiagnostics) TerrainReport(name,logicalW,logicalH,false,false,0,"RAW");
            if(!found && !state.fractal.Intersects(r)) return;
            if(!found && !keyed) {state.fractal.Erase(r);return;}
            DDCOLORKEY key={};std::vector<unsigned char> pixels;
            if(!source || (keyed && (source->GetColorKey(DDCKEY_SRCBLT,&key)!=DD_OK || key.dwColorSpaceLowValue>key.dwColorSpaceHighValue ||
                key.dwColorSpaceHighValue>65535)) || !CopyRegion(source,src,pixels,BatchCapture::MaxSprite)) {
                state.fractal.Erase(r);if(found) TerrainReport(name,logicalW,logicalH,true,false,0,"RAW");return;
            }
            const auto& v=asset.view;
            const auto result=state.fractal.RecordRaw(name,logicalW,logicalH,sourceRect,r,mirrored,pixels.data(),pixels.size(),
                keyed,key.dwColorSpaceLowValue,key.dwColorSpaceHighValue,found?v.pixels:nullptr,found?v.scale:0);
            if(!result.valid) state.fractal.Erase(r);
            if(found) TerrainReport(name,logicalW,logicalH,true,result.valid,result.mismatches,"RAW");
        } catch(...) {state.fractal.Erase(r);}
    }
    void TerrainInitialized(HRESULT result,const RECT& rect) {
        if (resident_ && result==DD_OK && rect.left==0 && rect.top==0 &&
            rect.right>0 && rect.bottom>0) {
            initializedWidth_=static_cast<unsigned>(rect.right);
            initializedHeight_=static_cast<unsigned>(rect.bottom);
        }
    }
    void Camera(unsigned world,int x,int y) {
        referenceWorld_=world;referenceX_=x;referenceY_=y;
        if (motion_) t5c::render::WorldMotion().Camera(world,x,y,GetTickCount64());
    }
    void Complete() {
        complete_=true;
        if (motion_) t5c::render::WorldMotion().Complete();
        if(phaseTiming_ && referencePhase_==PostLight) {RecordPhase();ReportPhases();phaseTiming_=false;}
    }

    static void Observe(const CV2Sprite& sprite,LONG x,LONG y,const V2SPRITEFX* fx,bool semi,unsigned char alpha) {
        TerrainInventoryScope::Observe(sprite,fx);
        auto* current=Active();
        if(t5c::armor_reference::Enabled() && t5c::armor_reference::Index(sprite.m_strName.c_str())>=0) {
            static const char* phases[]={"terrain","water","animated","selection","shadow","objects","overlap","weather","lighting","postlight"};
            t5c::armor_reference::Observe(sprite,x,y,fx,semi,current && fx && fx->lpDirectDrawSurface==current->preLight_,
                current && current->referencePhase_<PhaseCount?phases[current->referencePhase_]:"outside-world",
                current?current->referenceWorld_:0,current?current->referenceX_:0,current?current->referenceY_:0,
                current?current->probeWidth_:0,current?current->probeHeight_:0);
        }
        if (!current || !sprite.m_lpV2SpriteInfo || !fx) return;
        const auto& h=sprite.m_lpV2SpriteInfo->Header;
        if (current->motion_ && fx->lpDirectDrawSurface==current->preLight_ &&
            !(fx->dwFX&FX_NODRAW) && !fx->lpWrapRect) {
            const auto& actor=t5c::render::ActiveActorAnchor();
            if (actor.id && h.dwWidth && h.dwHeight && h.dwWidth<=512 && h.dwHeight<=512) {
                const bool mirror=(fx->dwFX&FX_LEFTRIGHTMIRROR)!=0;
                long long left=static_cast<long long>(x)+(mirror?h.shOffX2:h.shOffX1);
                long long top=static_cast<long long>(y)+(mirror?h.shOffY2:h.shOffY1);
                long long right=left+h.dwWidth,bottom=top+h.dwHeight;
                if (fx->lpClipRect) {
                    const auto& r=*fx->lpClipRect;
                    if (left<r.left) left=r.left;if (top<r.top) top=r.top;
                    if (right>r.right) right=r.right;if (bottom>r.bottom) bottom=r.bottom;
                }
                if (left<0) left=0;if (top<0) top=0;
                if (right>current->probeWidth_) right=current->probeWidth_;
                if (bottom>current->probeHeight_) bottom=current->probeHeight_;
                if (left<right && top<bottom)
                    t5c::render::WorldMotion().Record(actor.id,actor.type,actor.x,actor.y,
                        static_cast<int>(left),static_cast<int>(top),static_cast<int>(right),static_cast<int>(bottom));
            }
        }
        if (!current->handle_) return;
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
    static void ReferencePlacement(LPDIRECTDRAWSURFACE target,const RECT& dest,const RECT& src,bool mirror,unsigned flags) {
        if(!t5c::sprite_reference::Enabled() || dest.left>=dest.right || dest.top>=dest.bottom) return;
        const auto* c=Active();
        static const char* phases[]={"terrain","water","animated","selection","shadow","objects","overlap","weather","lighting","postlight"};
        const bool pre=c && target && target==c->preLight_;
        const auto phase=c && c->referencePhase_<PhaseCount?phases[c->referencePhase_]:"outside-world";
        t5c::sprite_reference::Placement("RockDoor1",pre?"lpPreLightSurface":"other",phase,dest,src,mirror,
            c?c->referenceWorld_:0,c?c->referenceX_:0,c?c->referenceY_:0,c?c->probeWidth_:0,c?c->probeHeight_:0,flags);
    }
    static void ArmorPlacement(LPDIRECTDRAWSURFACE target,const std::string& name,unsigned w,unsigned h,
        const RECT& dest,const RECT& src,bool mirror,const char* mode,bool basic) {
        const auto* c=Active();
        const bool pre=c && target && target==c->preLight_;
        const bool raw=strcmp(mode,"RAW")==0;
        const char* reason=!pre?"excluded:non-prelight":!basic?"excluded:flags-or-geometry":
            !c->resident_ || (raw?!t5c::render::ResidentRawEnabled():!t5c::render::ResidentNckEnabled())?"excluded:resident-disabled":
            (dest.left<0 || dest.top<0 || dest.right>static_cast<LONG>(c->probeWidth_) || dest.bottom>static_cast<LONG>(c->probeHeight_))?"excluded:bounds":
            "candidate:budget-and-ownership-unverified";
        t5c::armor_reference::Placement(name,w,h,dest,src,mirror,mode,reason);
    }
    static t5c::render::SpriteActorKey CurrentActor() {
        const auto* current=Active();
        if (!current || (!current->motion_ && !current->resident_)) return {};
        const auto& a=t5c::render::ActiveActorAnchor();
        return {a.id,a.type};
    }
    static HRESULT SoftShadowBlt(LPDIRECTDRAWSURFACE target,LPDIRECTDRAWSURFACE blended,
                           LPDIRECTDRAWSURFACE sprite,RECT& destination,RECT& blendedRect,RECT& spriteRect,
                           unsigned alpha,unsigned key,const std::string& name) {
        auto* current=Active();
        auto& layer=t5c::render::ResidentFrame().sprites.commonShadows;
        const auto w=destination.right-destination.left,h=destination.bottom-destination.top;
        const bool eligible=current && current->inShadowPass_ && target==current->preLight_ &&
            name=="PlayerShadow" && destination.left>=0 && destination.top>=0 && w>0 && h>0 &&
            layer.Rect(destination.left,destination.top,w,h) && w<=512 && h<=512;
        static thread_local std::vector<unsigned char> before,after,ink;
        const bool captured=eligible &&
            CopyRegion(target,destination,before,BatchCapture::MaxSprite) &&
            CopyRegion(blended,blendedRect,after,BatchCapture::MaxSprite) &&
            CopyRegion(sprite,spriteRect,ink,BatchCapture::MaxSprite) &&
            before.size()==after.size() && ink.size()==after.size() &&
            after.size()==static_cast<size_t>(w)*h*2;
        const HRESULT result=target->BltFast(destination.left,destination.top,blended,&blendedRect,DDBLTFAST_WAIT);
        if(captured && result==DD_OK) {
            for(unsigned y=0;y<static_cast<unsigned>(h);++y) for(unsigned x=0;x<static_cast<unsigned>(w);++x) {
                const auto i=2*(static_cast<size_t>(y)*w+x);const auto color=layer.Read(ink.data()+i);
                if(color==key) continue;
                const auto a=layer.Read(before.data()+i),b=layer.Read(after.data()+i);
                const auto opacity=layer.SoftOpacity(a,b,color,alpha);
                if(opacity) layer.Record(destination.left+x,destination.top+y,a,b,opacity,false);
                else if(a!=b) layer.Occlude(destination.left+x,destination.top+y,1,1);
            }
        } else if(eligible) layer.Occlude(destination.left,destination.top,w,h);
        return result;
    }
    static bool HasHdRaw(LPDIRECTDRAWSURFACE target,const std::string& name,unsigned w,unsigned h) {
        const auto* current=Active();
        static const bool enabled=t5c::render::EnvEquals("T5C_WORLD_HD","1");
        if(!enabled || !current || !current->resident_ || target!=current->preLight_ ||
            !t5c::render::ResidentRawEnabled() || name.empty()) return false;
        const T5CWorldRgbaLease asset(reinterpret_cast<const unsigned char*>(name.data()),name.size(),w,h);
        return static_cast<bool>(asset);
    }
    template<class Draw>
    static HRESULT HdRawDraw(LPDIRECTDRAWSURFACE target,LPDIRECTDRAWSURFACE source,
        const RECT& dest,const RECT& src,bool keyed,unsigned low,unsigned high,
        const std::string& name,unsigned logicalW,unsigned logicalH,bool mirrored,
        bool outlined,unsigned opacity,Draw draw) {
        auto* current=Active();
        auto& batch=t5c::render::ResidentFrame().sprites;
        const auto w=static_cast<long long>(dest.right)-dest.left,h=static_cast<long long>(dest.bottom)-dest.top;
        if(!current || !source || source==target || w<=0 || h<=0 ||
            w>BatchCapture::MaxSprite || h>BatchCapture::MaxSprite || dest.left<0 || dest.top<0 ||
            dest.right>static_cast<LONG>(current->probeWidth_) || dest.bottom>static_cast<LONG>(current->probeHeight_) ||
            src.left<0 || src.top<0 || src.right-src.left!=w || src.bottom-src.top!=h || !batch.BeginRawAttempt())
            return draw();
        static thread_local std::vector<unsigned char> ink,before,after;
        const bool got=CopyRegion(source,src,ink,BatchCapture::MaxSprite) &&
            CopyRegion(target,dest,before,BatchCapture::MaxSprite) && ink.size()==before.size();
        const HRESULT result=draw();
        if(got && result==DD_OK && CopyRegion(target,dest,after,BatchCapture::MaxSprite) &&
            after.size()==ink.size() && batch.AppendHdRaw(ink.data(),before.data(),after.data(),after.size(),
            dest.left,dest.top,static_cast<unsigned>(w),static_cast<unsigned>(h),keyed,low,high,outlined,opacity,CurrentActor())) {
            batch.SetLastAsset(name,logicalW,logicalH,src.left,src.top,mirrored);
            auto& layer=batch.commonShadows;
            // Do not let an earlier shadow overwrite an explicitly captured
            // outline or blended pixel. Unchanged transparent holes remain.
            if(layer.Intersects(dest.left,dest.top,w,h)) {
                for(unsigned yy=0;yy<static_cast<unsigned>(h);++yy) for(unsigned xx=0;xx<static_cast<unsigned>(w);++xx) {
                    const auto i=2*(static_cast<size_t>(yy)*w+xx);
                    const auto v=layer.Read(ink.data()+i);
                    if(!keyed || v<low || v>high || layer.Read(before.data()+i)!=layer.Read(after.data()+i))
                        layer.Occlude(dest.left+xx,dest.top+yy,1,1);
                }
            }
        }
        return result;
    }

    // Called at the exact legacy RAW BltFast branch after all legacy geometry
    // corrections/clipping. Never suppress the CPU draw; keep its HRESULT.
    static HRESULT RawBlt(LPDIRECTDRAWSURFACE target,LPDIRECTDRAWSURFACE source,
                          RECT& destination,RECT& sourceRect,bool keyed,bool simple,const std::string& name,unsigned logicalW,unsigned logicalH,bool mirrored=false) {
        const DWORD flags=DDBLTFAST_WAIT | (keyed ? DDBLTFAST_SRCCOLORKEY : 0);
        if(TerrainInventoryScope::BenchTarget(target)) {
            // Assembly has no prelight/actor layer. Execute the exact CPU
            // operation once, then capture the real packed source on success.
            const HRESULT result=target->BltFast(destination.left,destination.top,source,&sourceRect,flags);
            TerrainRawWrite(target,source,destination,sourceRect,keyed,result,name,logicalW,logicalH,mirrored);
            return result;
        }
        auto* current=Active();
        // The mixed RAW capture may already own the exact packed source.
        // Reuse it for shadow occlusion rather than locking/copying it twice.
        const std::vector<unsigned char>* capturedSource=nullptr;
        DDCOLORKEY capturedKey={};
        auto rawDraw=[&]() {
            auto& layer=t5c::render::ResidentFrame().sprites.commonShadows;
            const auto w=destination.right-destination.left,h=destination.bottom-destination.top;
            const bool touches=current && target==current->preLight_ && destination.left>=0 && destination.top>=0 &&
                w>0 && h>0 && layer.Intersects(destination.left,destination.top,w,h);
            static thread_local std::vector<unsigned char> occluder;
            DDCOLORKEY k={};
            const std::vector<unsigned char>* ink=nullptr;
            // Opaque draws hide the entire rectangle, independent of source
            // colors; only a keyed draw needs the exact visible-pixel mask.
            if(touches && keyed && source) {
                if(capturedSource) {ink=capturedSource;k=capturedKey;}
                else if(source->GetColorKey(DDCKEY_SRCBLT,&k)==DD_OK &&
                        CopyRegion(source,sourceRect,occluder,BatchCapture::MaxSprite)) ink=&occluder;
            }
            const HRESULT result=target->BltFast(destination.left,destination.top,source,&sourceRect,flags);
            if(touches && result==DD_OK) layer.Occlude(destination.left,destination.top,w,h,
                ink?ink->data():nullptr,ink?ink->size():0,keyed,k.dwColorSpaceLowValue,k.dwColorSpaceHighValue);
            return result;
        };
        if(simple && source && HasHdRaw(target,name,logicalW,logicalH)) {
            DDCOLORKEY k={};
            if(!keyed || source->GetColorKey(DDCKEY_SRCBLT,&k)==DD_OK)
                return HdRawDraw(target,source,destination,sourceRect,keyed,k.dwColorSpaceLowValue,k.dwColorSpaceHighValue,
                    name,logicalW,logicalH,mirrored,false,255,rawDraw);
        }
        if (simple && current && current->resident_ && t5c::render::ResidentRawEnabled() &&
            target && target==current->preLight_ && source && source!=target) {
            auto& batch=t5c::render::ResidentFrame().sprites;
            const auto w=static_cast<long long>(destination.right)-destination.left;
            const auto h=static_cast<long long>(destination.bottom)-destination.top;
            if (w>0 && h>0 && w<=BatchCapture::MaxSprite && h<=BatchCapture::MaxSprite &&
                destination.left>=0 && destination.top>=0 && destination.right<=static_cast<LONG>(current->probeWidth_) &&
                destination.bottom<=static_cast<LONG>(current->probeHeight_) && sourceRect.left>=0 && sourceRect.top>=0 &&
                static_cast<long long>(sourceRect.right)-sourceRect.left==w &&
                static_cast<long long>(sourceRect.bottom)-sourceRect.top==h && batch.BeginRawAttempt()) {
                // Capture only the clipped original packed source, not a crop
                // of the destination. Never hold a source lock during the blit.
                static thread_local std::vector<unsigned char> packed,before;
                const auto actor=CurrentActor();
                DDCOLORKEY key={};
                const auto start=std::chrono::steady_clock::now();
                const bool captured=(!keyed || source->GetColorKey(DDCKEY_SRCBLT,&key)==DD_OK) &&
                    CopyRegion(source,sourceRect,packed,BatchCapture::MaxSprite);
                const bool underlay=captured && actor.id && batch.BackdropReady() &&
                    CopyRegion(target,destination,before,BatchCapture::MaxSprite);
                const auto capturedAt=std::chrono::steady_clock::now();
                if(captured) {capturedSource=&packed;capturedKey=key;}
                const HRESULT result=rawDraw();
                const auto appendAt=std::chrono::steady_clock::now();
                if (captured && result==DD_OK &&
                    batch.AppendRaw(packed.data(),packed.size(),static_cast<unsigned>(destination.left),
                        static_cast<unsigned>(destination.top),static_cast<unsigned>(w),static_cast<unsigned>(h),
                        keyed,key.dwColorSpaceLowValue,key.dwColorSpaceHighValue,actor,
                        underlay?before.data():nullptr,underlay?before.size():0))
                {
                    batch.SetLastAsset(name,logicalW,logicalH,sourceRect.left,sourceRect.top,mirrored);
                    if(t5c::armor_reference::Enabled() && batch.drawAssets[batch.draws.size()-1].name==name)
                        t5c::armor_reference::Captured(name,logicalW,logicalH,"RAW",mirrored);
                }
                batch.rawCopyUs+=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                    (capturedAt-start)+(std::chrono::steady_clock::now()-appendAt)).count());
                return result; // exactly one CPU reference draw, even on capture failure
            }
        }
        if (!simple || !current || !current->handle_ || current->probeFailed_ || !target || target!=current->preLight_ ||
            !source || source==target || !ProbeEnabled() || !current->probe_.CanAttempt() || current->rawAttempts_>=8) {
            return rawDraw();
        }
        const auto w=static_cast<long long>(destination.right)-destination.left;
        const auto h=static_cast<long long>(destination.bottom)-destination.top;
        if (w<=0 || h<=0 || w>BatchCapture::MaxSprite || h>BatchCapture::MaxSprite ||
            destination.left<0 || destination.top<0 || destination.right>static_cast<LONG>(current->probeWidth_) ||
            destination.bottom>static_cast<LONG>(current->probeHeight_) || sourceRect.left<0 || sourceRect.top<0 ||
            static_cast<long long>(sourceRect.right)-sourceRect.left!=w ||
            static_cast<long long>(sourceRect.bottom)-sourceRect.top!=h || !current->probe_.BeginAttempt()) {
            return rawDraw();
        }
        ++current->rawAttempts_;
        // Capture the entire visible pre-light frame to identify all
        // intervening CPU writes, not just writes inside this sprite's rect.
        const RECT frame={0,0,static_cast<LONG>(current->probeWidth_),static_cast<LONG>(current->probeHeight_)};
        DDCOLORKEY key={};
        std::vector<unsigned char> before,pixels,after;
        const bool captured=(!keyed || source->GetColorKey(DDCKEY_SRCBLT,&key)==DD_OK) &&
            CopyRegion(target,frame,before,BatchCapture::MaxSide) &&
            CopyRegion(source,sourceRect,pixels,BatchCapture::MaxSprite);
        // Execute the legacy path exactly once even if probing failed.
        const HRESULT result=rawDraw();
        if (captured && result==DD_OK && CopyRegion(target,frame,after,BatchCapture::MaxSide)) {
            const t5c::render::WorldMixedProbeDraw draw={0,0,static_cast<unsigned>(w),static_cast<unsigned>(h),
                static_cast<unsigned>(destination.left),static_cast<unsigned>(destination.top),
                0,keyed?1u:0u,static_cast<unsigned>(key.dwColorSpaceLowValue),static_cast<unsigned>(key.dwColorSpaceHighValue),0,0};
            try { current->probe_.Add(std::move(before),std::move(after),std::move(pixels),draw); }
            catch (...) { current->probeFailed_=true; }
        } else {
            current->probe_.Reject();
        }
        return result;
    }

    // NCK original packed runs + palette + exact CPU destination layout.
    // Live mode replaces the CPU renderer only after committing verified GPU bytes.
    // The diagnostic executes the original CPU draw independently.
    static HRESULT NckDraw(LPDIRECTDRAWSURFACE target,const BYTE* data,size_t dataLen,
                          const BYTE* palette,const NckDrawParams& params,const std::string& name,unsigned logicalW) {
        const bool mirror=(params.flags&NckMirror)!=0;
        if(TerrainInventoryScope::BenchTarget(target)) {
            const T5CWorldRgbaLease asset(reinterpret_cast<const unsigned char*>(name.data()),name.size(),logicalW,params.spriteHeight,true);
            const bool found=TerrainAssetValid(asset,logicalW,params.spriteHeight);
            static const bool terrainDiagnostics=t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1");
            if(!found && terrainDiagnostics) TerrainReport(name,logicalW,params.spriteHeight,false,false,0,"NCK");
            const int span=params.clipEnd-params.clipStart;
            const t5c::terrain_bench::Rect rect={mirror?params.anchorX-span:params.anchorX,
                (std::max)(params.clipTop,params.anchorY),
                mirror?params.anchorX:params.anchorX+span,
                (std::min)(params.clipBottom,params.anchorY+static_cast<int>(params.spriteHeight))};
            auto& state=BenchState();
            bool intersects=false;
            {std::lock_guard<std::mutex> guard(state.mutex);intersects=state.fractal.Intersects(rect);++state.assemblyLookup;if(!found) ++state.assemblyUnavailable;}
            if(found || intersects) {
                NckSurfaceLayout layout={};
                const HRESULT result=t5c::render::DrawLockedNckRgb16(target,data,dataLen,palette,params,&layout);
                // No replay or suppression of historical drawing. Decode the
                // same actual palette and clipped packed runs only when needed.
                std::lock_guard<std::mutex> guard(state.mutex);
                if(!rect.valid()) return result;
                if(result!=DD_OK || !layout.width || !layout.height || (params.flags&~NckMirror)) {
                    state.fractal.Erase({rect.l-1,rect.t,rect.r+1,rect.b});return result;
                }
                try {
                    static thread_local std::vector<unsigned char> mask;
                    mask.resize(BatchCapture::MaxSprite*BatchCapture::MaxSprite*4);
                    NckGpuSprite meta={};
                    const int decoded=t5c_nck_mask_rgba(data,dataLen,palette,256*3,&layout,&params,
                        mask.data(),mask.size(),&meta);
                    if(decoded!=2 || meta.shadowWrites || !meta.width || !meta.height) {
                        state.fractal.Erase(rect);return result;
                    }
                    const t5c::terrain_bench::Rect clip={static_cast<int>(meta.x),static_cast<int>(meta.y),
                        static_cast<int>(meta.x+meta.width),static_cast<int>(meta.y+meta.height)};
                    state.fractal.Occlude(clip,[&](int xx,int yy) {
                        return mask[4*(static_cast<size_t>(yy-clip.t)*meta.width+xx-clip.l)+3]!=0;
                    });
                    if(found) {
                        const auto& v=asset.view;
                        const int origin=mirror?params.anchorX+params.clipStart-static_cast<int>(logicalW):params.anchorX-params.clipStart;
                        const unsigned mismatch=state.fractal.Record(name,logicalW,params.spriteHeight,origin,params.anchorY,mirror,clip,mask.data(),v.pixels,v.scale);
                        TerrainReport(name,logicalW,params.spriteHeight,true,true,mismatch,"NCK");
                    }
                } catch(...) {state.fractal.Erase(rect);}
                return result;
            }
        }
        const bool doorReference=t5c::sprite_reference::Enabled() && t5c::sprite_reference::Door(name,logicalW,params.spriteHeight);
        const bool armorReference=t5c::armor_reference::Enabled() && t5c::armor_reference::Index(name.c_str())>=0;
        if(doorReference || armorReference) {
            const LONG height=static_cast<LONG>(params.spriteHeight);
            const LONG top=params.clipTop>params.anchorY?params.clipTop:params.anchorY;
            const LONG bottom=params.clipBottom<params.anchorY+height?params.clipBottom:params.anchorY+height;
            const LONG span=params.clipEnd-params.clipStart;
            const RECT dest={mirror?params.anchorX-span:params.anchorX,top,mirror?params.anchorX:params.anchorX+span,bottom};
            const RECT src={params.clipStart,top-params.anchorY,params.clipEnd,bottom-params.anchorY};
            if(doorReference) ReferencePlacement(target,dest,src,mirror,params.flags);
            if(armorReference) ArmorPlacement(target,name,logicalW,params.spriteHeight,dest,src,mirror,"NCK",
                (params.flags&~NckMirror)==0 && !t5c::armor_reference::Draw().wrap);
        }
        const long long originX=mirror?static_cast<long long>(params.anchorX)+params.clipStart-logicalW:
            static_cast<long long>(params.anchorX)-params.clipStart;
        auto asset=[&](t5c::render::ResidentSpriteBatch& b,const NckGpuSprite& m) {
            if (!(params.flags&~NckMirror)) {
                b.SetLastAsset(name,logicalW,params.spriteHeight,
                    static_cast<long long>(m.x)-originX,static_cast<long long>(m.y)-params.anchorY,mirror);
                if(t5c::armor_reference::Enabled() && b.drawAssets[b.draws.size()-1].name==name)
                    t5c::armor_reference::Captured(name,logicalW,params.spriteHeight,"NCK",mirror);
            }
        };
        auto* current=Active();
        auto layer=t5c::render::ShadowLayerView{};
        if(current && target==current->preLight_ && t5c::render::ResidentFrame().sprites.commonShadows.Active()) {
            const long long span=static_cast<long long>(params.clipEnd)-params.clipStart,anchor=params.anchorX;
            const long long left=mirror?anchor-span-1:anchor,right=mirror?anchor:anchor+span;
            const long long top=(std::max)(static_cast<long long>(params.anchorY),static_cast<long long>(params.clipTop));
            const long long bottom=(std::min)(static_cast<long long>(params.anchorY)+params.spriteHeight,static_cast<long long>(params.clipBottom));
            // Same bounds as Rust's run traversal, plus the historical
            // extra mirrored outline pixel (may only invalidate a cell).
            layer=t5c::render::ResidentFrame().sprites.commonShadows.ViewRect(left,top,right,bottom);
        }
        const bool dynamic=CurrentActor().id!=0;
        if (current && current->resident_ && t5c::render::ResidentNckEnabled() && target && target==current->preLight_ &&
            data && dataLen && dataLen<=1024*1024 && palette &&
            params.spriteHeight<=BatchCapture::MaxSprite && (params.flags&~NckMirror)==0) {
            auto& batch=t5c::render::ResidentFrame().sprites;
            if (batch.BeginAttempt()) {
                // Capture and CPU reference share the same run traversal.
                // Keep the old independently decoded path available for A/B
                // tests and for conservative rectangle/capacity rejection.
                static const bool fusedEnabled=!t5c::render::EnvEquals("T5C_WORLD_GPU_NCK_FUSED","0");
                static thread_local std::vector<unsigned char> mask;
                t5c::render::NckFusedCapture capture;
                const auto actor=CurrentActor();
                capture.wantUnderlay=actor.id && batch.BackdropReady();
                static const bool alphaShadows=!t5c::render::EnvEquals("T5C_WORLD_GPU_SHADOWS","0");
                capture.wantAlphaShadows=alphaShadows;
                if (alphaShadows || capture.wantUnderlay) {
                    capture.initializedWidth=current->initializedWidth_;
                    capture.initializedHeight=current->initializedHeight_;
                }
                if (fusedEnabled) {
                    try {
                        // Keep the maximum already allocated. Alternating static and
                        // actor draws otherwise shrinks/regrows (zeroes) 512 KiB
                        // of scratch for every transition in the same frame.
                        const size_t needed=BatchCapture::MaxSprite*BatchCapture::MaxSprite*(capture.wantUnderlay?6:4);
                        if(mask.size()<needed) mask.resize(needed);
                        capture.output=mask.data();capture.capacity=needed;
                    } catch (...) {} // normal renderer remains available
                }
                NckSurfaceLayout layout={};
                const auto started=std::chrono::steady_clock::now();
                const HRESULT result=t5c::render::DrawLockedNckRgb16(target,data,dataLen,palette,params,&layout,&capture,layer,dynamic);
                if (capture.status>=0) {
                    if (result==DD_OK) {
                        ++batch.nckFused;
                        static thread_local bool reported=false;
                        if (!reported) {
                            reported=true;
                            t5c::render::TraceRenderLaunch("sprite","resident NCK fused CPU reference + GPU mask active; single run traversal");
                        }
                        const auto& meta=capture.meta;
                        if (capture.status==2 && (!meta.shadowWrites || capture.alphaShadows) && meta.width && meta.height) {
                            if (batch.Append(mask.data(),static_cast<size_t>(meta.width)*meta.height*4,
                                meta.x,meta.y,meta.width,meta.height,(params.flags&NckMirror)!=0,actor,
                                capture.underlay?mask.data()+static_cast<size_t>(meta.width)*meta.height*4:nullptr,
                                capture.underlay?static_cast<size_t>(meta.width)*meta.height*2:0)) {
                                asset(batch,meta);
                                if(meta.shadowWrites) {
                                ++batch.shadowDraws;
                                static thread_local bool reportedAlpha=false;
                                if (!reportedAlpha) {
                                    reportedAlpha=true;
                                    t5c::render::TraceRenderLaunch("sprite","resident NCK alpha shadow coverage captured; GPU 50% blend, CPU checker retained");
                                }
                                }
                            }
                        }
                    }
                    batch.fusedUs+=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now()-started).count());
                } else if (result==DD_OK && layout.width && layout.height) {
                    ++batch.nckFallback;
                    const auto decodedAt=std::chrono::steady_clock::now();
                    try {
                        const size_t needed=BatchCapture::MaxSprite*BatchCapture::MaxSprite*4;
                        if(mask.size()<needed) mask.resize(needed);
                        NckGpuSprite meta={};
                        const int decoded=t5c_nck_mask_rgba(data,dataLen,palette,256*3,&layout,&params,
                            mask.data(),needed,&meta);
                        if (decoded==2 && !meta.shadowWrites &&
                            batch.Append(mask.data(),static_cast<size_t>(meta.width)*meta.height*4,
                                meta.x,meta.y,meta.width,meta.height,(params.flags&NckMirror)!=0,CurrentActor())) asset(batch,meta);
                    } catch (...) {} // CPU result already exists
                    batch.decodeUs+=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now()-decodedAt).count());
                    batch.fallbackUs+=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now()-started).count());
                }
                return result;
            }
        }
        if (current && current->live_ && !current->handle_ && !current->liveDone_ &&
            target && target==current->preLight_ && !LiveCounters().disabled &&
            current->liveCandidates_<2) {
            ++current->liveCandidates_;
            auto& counters=LiveCounters();
            ++counters.attempts;
            const auto tick=std::chrono::steady_clock::now();
            HRESULT result=DD_OK;
            const LiveStatus status=current->LiveNck(target,data,dataLen,palette,params,result);
            const auto elapsed=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now()-tick).count());
            counters.totalUs+=elapsed;
            if (elapsed>counters.maxUs) counters.maxUs=elapsed;
            if (status==LiveApplied) {
                ++counters.applied;
                if (FAILED(result)) ++counters.lockErrors;
                if (params.flags&NckMirror) ++counters.mirror;else ++counters.normal;
                current->liveDone_=true;
                return result; // GPU bytes already written. DO NOT execute CPU draw.
            }
            if (status==LiveLockError) {++counters.lockErrors;current->liveDone_=true;return result;}
            if (status==LiveGpuFailed) {++counters.gpuFailed;counters.disabled=true;current->liveDone_=true;}
            else if (status==LiveBusy) {++counters.busy;current->liveDone_=true;}
            else if (status==LivePending) {++counters.pending;current->liveDone_=true;}
            else if (status==LiveConflict) {++counters.conflicts;current->liveDone_=true;}
            else if (status==LiveShadow) ++counters.shadows;
            else ++counters.rejected;
            ++counters.fallback;
        }
        if (!current || !current->handle_ || current->probeFailed_ || !target || target!=current->preLight_ ||
            !ProbeEnabled() || !data || !dataLen || !palette || dataLen>1024*1024 ||
            params.spriteHeight>BatchCapture::MaxSprite || !current->probe_.BeginAttempt())
            return t5c::render::DrawLockedNckRgb16(target,data,dataLen,palette,params,nullptr,nullptr,layer,dynamic);
        ++current->nckAttempts_;
        const RECT frame={0,0,static_cast<LONG>(current->probeWidth_),static_cast<LONG>(current->probeHeight_)};
        std::vector<unsigned char> before,after;
        const bool captured=CopyRegion(target,frame,before,BatchCapture::MaxSide);
        NckSurfaceLayout layout={};
        const HRESULT result=t5c::render::DrawLockedNckRgb16(target,data,dataLen,palette,params,&layout,nullptr,layer,dynamic);
        if (!captured || result!=DD_OK || !CopyRegion(target,frame,after,BatchCapture::MaxSide)) {
            ++current->nckRejected_;current->probe_.Reject();return result;
        }
        try {
            std::vector<unsigned char> mask(BatchCapture::MaxSprite*BatchCapture::MaxSprite*4);
            NckGpuSprite meta={};
            const int status=t5c_nck_mask_rgba(data,dataLen,palette,256*3,&layout,&params,
                mask.data(),mask.size(),&meta);
            if (status==1 && before==after) {++current->nckNoop_;return result;}
            if (status!=2) {++current->nckRejected_;current->probe_.Reject();return result;}
            mask.resize(static_cast<size_t>(meta.width)*meta.height*4);
            const t5c::render::WorldMixedProbeDraw draw={0,0,meta.width,meta.height,meta.x,meta.y,
                1,0,0,0,params.flags,meta.shadowWrites};
            if (current->probe_.Add(std::move(before),std::move(after),std::move(mask),draw))
                ++current->nckDecoded_;
            else ++current->nckRejected_;
        } catch (...) {current->probeFailed_=true;}
        return result;
    }

private:
    using PhaseClock=std::chrono::steady_clock;
    void RecordPhase() {
        const auto now=PhaseClock::now();
        if(referencePhase_<PhaseCount) phaseUs_[referencePhase_]=static_cast<unsigned long long>(
            std::chrono::duration_cast<std::chrono::microseconds>(now-phaseStart_).count());
        phaseStart_=now;
    }
    void ReportPhases() {
        struct Rolling {
            unsigned width=0,height=0,samples=0;
            std::array<unsigned long long,PhaseCount> totals={};
            unsigned long long maxTotal=0,shadowInit=0,shadowBackdrop=0;
        };
        static thread_local Rolling r;
        if(r.width!=phaseWidth_ || r.height!=phaseHeight_) {
            r=Rolling{};r.width=phaseWidth_;r.height=phaseHeight_;
        }
        unsigned long long total=0;
        for(unsigned i=0;i<PhaseCount;++i) {r.totals[i]+=phaseUs_[i];total+=phaseUs_[i];}
        if(total>r.maxTotal) r.maxTotal=total;
        r.shadowInit+=shadowInitUs_;r.shadowBackdrop+=shadowBackdropUs_;
        if(++r.samples<120) return;
        char msg[512]={};
        sprintf_s(msg,sizeof(msg),"logical=%ux%u samples=%u mean_us terrain=%llu water_sort=%llu animated=%llu selection=%llu shadow=%llu objects=%llu overlap=%llu weather=%llu lighting=%llu postlight=%llu max_total=%llu shadow_init=%llu shadow_backdrop=%llu shadow_draw=%llu",
            r.width,r.height,r.samples,r.totals[Terrain]/r.samples,r.totals[Water]/r.samples,
            r.totals[Animated]/r.samples,r.totals[Selection]/r.samples,r.totals[Shadow]/r.samples,
            r.totals[Objects]/r.samples,r.totals[Overlap]/r.samples,r.totals[Weather]/r.samples,
            r.totals[Lighting]/r.samples,r.totals[PostLight]/r.samples,r.maxTotal,
            r.shadowInit/r.samples,r.shadowBackdrop/r.samples,
            (r.totals[Shadow]>(r.shadowInit+r.shadowBackdrop)?r.totals[Shadow]-r.shadowInit-r.shadowBackdrop:0)/r.samples);
        t5c::render::TraceRenderLaunch("world-phases",msg);
        r=Rolling{};
    }
    enum LiveStatus { LiveRejected,LiveShadow,LiveGpuFailed,LiveBusy,LivePending,LiveConflict,LiveLockError,LiveApplied };
    struct LiveStats {
        unsigned long long frames=0,attempts=0,applied=0,normal=0,mirror=0,shadows=0,rejected=0,
            gpuFailed=0,busy=0,pending=0,conflicts=0,fallback=0,lockErrors=0,pixels=0,totalUs=0,maxUs=0,nextLog=0;
        bool disabled=false;
    };
    static LiveStats& LiveCounters() {static thread_local LiveStats stats;return stats;}
    static bool LiveEnabled() {
        static const bool enabled=[]() {
            const bool on=t5c::render::ReadLaunchOptions().world.live &&
                t5c::render::EnvEquals("T5C_WORLD_GPU_PATCH_LEGACY","1");
            t5c::render::TraceRenderLaunch("world-gpu-live", on ?
                "enabled: asynchronous cached NCK GPU patches; CPU fallback while pending; shadows excluded" :
                "disabled: resident lighting path takes over (legacy patch explicitly opt-in only)");
            return on;
        }();
        return enabled;
    }
    void FinishLive() {
        auto& s=LiveCounters();++s.frames;
        const auto now=GetTickCount64();
        if (now<s.nextLog) return;
        s.nextLog=now+5000;
        char msg[640]={};
        sprintf_s(msg,sizeof(msg),
            "frames=%llu attempts=%llu applied=%llu nck_normal=%llu nck_mirror=%llu committed_pixels=%llu "
            "fallback=%llu rejected=%llu shadows_deferred=%llu gpu_failed=%llu bridge_busy=%llu pending=%llu conflicts=%llu lock_errors=%llu "
            "total_ms=%llu max_ms=%llu total_us=%llu max_us=%llu disabled=%u mode=async-verified-cache",
            s.frames,s.attempts,s.applied,s.normal,s.mirror,s.pixels,s.fallback,s.rejected,s.shadows,s.gpuFailed,s.busy,s.pending,
            s.conflicts,s.lockErrors,s.totalUs/1000,(s.maxUs+999)/1000,s.totalUs,s.maxUs,s.disabled?1u:0u);
        t5c::render::TraceRenderLaunch("world-gpu-live",msg);
    }
    LiveStatus LiveNck(LPDIRECTDRAWSURFACE target,const BYTE* data,size_t dataLen,const BYTE* palette,
                       const NckDrawParams& params,HRESULT& status) {
        if (!data || !dataLen || dataLen>1024*1024 || !palette || params.spriteHeight>BatchCapture::MaxSprite)
            return LiveRejected;
        DDPIXELFORMAT format={};format.dwSize=sizeof(format);
        if (target->GetPixelFormat(&format)!=DD_OK || format.dwRGBBitCount!=16 ||
            format.dwRBitMask!=0xf800 || format.dwGBitMask!=0x07e0 || format.dwBBitMask!=31) return LiveRejected;
        // All buffers reserved before locks. No GPU work under a surface lock.
        // Reuse per-thread storage (only the draw thread owns these buffers).
        struct Scratch {std::vector<unsigned char> mask,before,after;};
        static thread_local Scratch scratch;
        try {
            scratch.mask.resize(BatchCapture::MaxSprite*BatchCapture::MaxSprite*4);
            scratch.before.resize(BatchCapture::MaxSprite*BatchCapture::MaxSprite*2);
            scratch.after.resize(BatchCapture::MaxSprite*BatchCapture::MaxSprite*2);
        } catch (...) {return LiveRejected;}
        NckGpuSprite meta={};NckSurfaceLayout layout={};
        t5c::render::SpriteSurfaceLock snapshot(target);
        if (FAILED(snapshot.Lock())) return LiveRejected;
        const auto& d=snapshot.Desc();
        unsigned char* base=nullptr;size_t span=0;
        int decoded=0;
        if (t5c::render::SpriteRegion(d,0,0,d.dwWidth,d.dwHeight,base,span)) {
            layout={d.dwWidth,d.dwHeight,static_cast<uint32_t>(d.lPitch),static_cast<uint32_t>(reinterpret_cast<uintptr_t>(base)&3)};
            decoded=t5c_nck_mask_rgba(data,dataLen,palette,256*3,&layout,&params,
                scratch.mask.data(),scratch.mask.size(),&meta);
        }
        const bool valid=decoded==2 && meta.width && meta.height &&
            meta.width<=BatchCapture::MaxSprite && meta.height<=BatchCapture::MaxSprite &&
            meta.x<=probeWidth_ && meta.width<=probeWidth_-meta.x &&
            meta.y<=probeHeight_ && meta.height<=probeHeight_-meta.y;
        const auto row=static_cast<size_t>(meta.width)*2;
        const auto bytes=row*meta.height;
        unsigned char* region=nullptr;
        const bool copied=valid && !meta.shadowWrites &&
            t5c::render::SpriteRegion(d,static_cast<LONG>(meta.x),static_cast<LONG>(meta.y),meta.width,meta.height,region,span);
        if (copied) for (unsigned y=0;y<meta.height;++y)
            memcpy(scratch.before.data()+static_cast<size_t>(y)*row,region+static_cast<size_t>(y)*d.lPitch,row);
        status=snapshot.Unlock();
        if (FAILED(status)) return LiveLockError;
        if (valid && meta.shadowWrites) return LiveShadow; // not yet sampled in real Vulkan gameplay
        if (!copied) return LiveRejected;

        const int gpu=t5c::render::ComposeWorldNckPatchRgb565(scratch.before.data(),bytes,scratch.mask.data(),bytes*2,
            scratch.after.data(),bytes,meta.width,meta.height);
        if (gpu<0) return LiveBusy;
        if (gpu==2) return LivePending;
        if (gpu!=1) return LiveGpuFailed;

        t5c::render::SpriteSurfaceLock publish(target);
        if (FAILED(publish.Lock())) return LiveConflict;
        const auto& p=publish.Desc();
        const bool sameLayout=p.dwWidth==layout.width && p.dwHeight==layout.height && p.lPitch==static_cast<LONG>(layout.pitch) &&
            (reinterpret_cast<uintptr_t>(p.lpSurface)&3)==layout.baseMod4;
        region=nullptr;
        const bool applied=sameLayout &&
            t5c::render::SpriteRegion(p,static_cast<LONG>(meta.x),static_cast<LONG>(meta.y),meta.width,meta.height,region,span) &&
            TryPublishPatch(region,span,p.lPitch,meta.width,meta.height,scratch.before.data(),scratch.after.data(),bytes);
        status=publish.Unlock();
        if (applied) {
            LiveCounters().pixels+=static_cast<unsigned long long>(meta.width)*meta.height;
            return LiveApplied; // preserve even a FAILED Unlock HRESULT; no CPU replay after writing.
        }
        if (FAILED(status)) return LiveLockError;
        return LiveConflict; // never partially write before checking ALL original rows
    }

    static FrameScope*& Active() {
        static thread_local FrameScope* current=nullptr;
        return current;
    }
    static bool Enabled() {
        static const bool enabled=[]() {
            const bool on=t5c::render::ReadLaunchOptions().world.capture;
            t5c::render::TraceRenderLaunch("world-capture",on ?
                "enabled: ordered CPU-reference diagnostic samples every 5 s" :
                "disabled by launch mode (use diagnostic launcher to sample)");
            return on;
        }();
        return enabled;
    }
    static bool ProbeEnabled() {
        // Reuse the already opt-in world diagnostic; 0 keeps metadata alone.
        static const bool enabled=!t5c::render::EnvEquals("T5C_WORLD_GPU_PROBE","0");
        return enabled;
    }
    struct TerrainBenchState {
        std::mutex mutex;
        t5c::terrain_bench::Cache fractal,smooth;
        unsigned long long transitionCalls=0,transitionSelected=0,transitionRetained=0,transitionAlpha=0,
            transitionCapacity=0,transitionMissing=0,transitionUs=0,copyCapacity=0,assemblyLookup=0,assemblyUnavailable=0;
    };
    static TerrainBenchState& BenchState() {static TerrainBenchState state;return state;}
    static t5c::terrain_bench::Rect BenchRect(const RECT& r) {
        return {static_cast<int>(r.left),static_cast<int>(r.top),static_cast<int>(r.right),static_cast<int>(r.bottom)};
    }
    static bool CopyRegion(LPDIRECTDRAWSURFACE surface,const RECT& r,std::vector<unsigned char>& output,unsigned maxSide) {
        DDPIXELFORMAT format={};
        format.dwSize=sizeof(format);
        if (!surface || r.left<0 || r.top<0 || r.right<=r.left || r.bottom<=r.top ||
            surface->GetPixelFormat(&format)!=DD_OK || format.dwRGBBitCount!=16 ||
            format.dwRBitMask!=0xf800 || format.dwGBitMask!=0x07e0 || format.dwBBitMask!=31) return false;
        const unsigned width=static_cast<unsigned>(r.right-r.left);
        const unsigned height=static_cast<unsigned>(r.bottom-r.top);
        if (width>maxSide || height>maxSide) return false;
        // Allocate before locking. No allocation or GPU operation under lock.
        try { output.resize(static_cast<size_t>(width)*height*2); }
        catch (...) { return false; }
        DDSURFACEDESC d={};
        d.dwSize=sizeof(d);
        if (surface->Lock(NULL,&d,DDLOCK_WAIT|DDLOCK_READONLY,NULL)!=DD_OK) return false;
        const bool ok=d.lpSurface && d.lPitch>0 && d.dwWidth<=8192 && d.dwHeight<=8192 &&
            static_cast<unsigned>(r.right)<=d.dwWidth && static_cast<unsigned>(r.bottom)<=d.dwHeight &&
            static_cast<unsigned>(d.lPitch)>=d.dwWidth*2;
        if (ok) {
            const auto* base=static_cast<const unsigned char*>(d.lpSurface);
            if(r.left==0 && static_cast<size_t>(d.lPitch)==static_cast<size_t>(width)*2)
                memcpy(output.data(),base+static_cast<size_t>(r.top)*d.lPitch,static_cast<size_t>(width)*height*2);
            else for (unsigned y=0;y<height;++y) {
                memcpy(output.data()+static_cast<size_t>(y)*width*2,
                       base+(static_cast<size_t>(r.top)+y)*static_cast<size_t>(d.lPitch)+static_cast<size_t>(r.left)*2,
                       static_cast<size_t>(width)*2);
            }
        }
        const HRESULT unlocked=surface->Unlock(d.lpSurface);
        return ok && unlocked==DD_OK;
    }
    void FinishProbe() {
        if (!ProbeEnabled()) return;
        char msg[1024]={};
        const auto& batch=probe_.Best();
        if (!complete_ || probeFailed_ || batch.draws.empty()) {
            sprintf_s(msg,sizeof(msg),"sample=%llu skipped=%s candidates=%u captured=%u barriers=%u rejected=%u; CPU world unchanged",frame_,
                !complete_ ? "incomplete-frame" : (probeFailed_ ? "allocation-rejected" :
                (!probe_.ValidSize() ? "unsupported-frame-size" : (probe_.Attempts() ? "snapshot-or-blit-rejected" : "no-eligible-RAW-or-NCK-draw"))),
                probe_.Attempts(),probe_.Captured(),probe_.Barriers(),probe_.Rejected());
        } else {
            t5c::render::WorldProbeResult result={};
            const auto tick=GetTickCount64();
            const auto count=static_cast<unsigned>(batch.draws.size());
            unsigned nck=0,mirror=0,shadows=0,spritePixels=0;
            for (const auto& d:batch.draws) {
                spritePixels+=d.width*d.height;
                if(d.format==1) {++nck;if(d.flags&NckMirror) ++mirror;shadows+=d.shadowWrites;}
            }
            const bool ok=t5c::render::ProbeWorldMixedRgb565(batch.before.data(),batch.after.data(),batch.before.size(),
                batch.pixels.data(),batch.pixels.size(),batch.draws.data(),count,probeWidth_,probeHeight_,result);
            if (ok) {
                sprintf_s(msg,sizeof(msg),
                    "sample=%llu mode=offscreen-prelight-mixed-batch logical=%ux%u sprites=%u raw=%u nck=%u nck_normal=%u nck_mirror=%u nck_shadow_writes=%u overlaps=%u candidates=%u captured=%u barriers=%u rejected=%u pixels=%u sprite_pixels=%u cpu_changed=%u transparent=%u mismatches=%u parity=%s elapsed_ms=%llu; CPU world unchanged",
                    frame_,probeWidth_,probeHeight_,count,count-nck,nck,nck-mirror,mirror,shadows,batch.OverlapPairs(),probe_.Attempts(),probe_.Captured(),probe_.Barriers(),probe_.Rejected(),
                    probeWidth_*probeHeight_,spritePixels,result.cpuChanged,result.transparent,
                    result.mismatches,result.mismatches?"FAIL":"PASS",static_cast<unsigned long long>(GetTickCount64()-tick));
            } else {
                sprintf_s(msg,sizeof(msg),"sample=%llu sprites=%u candidates=%u captured=%u barriers=%u GPU unavailable/rejected; CPU world unchanged",
                    frame_,count,probe_.Attempts(),probe_.Captured(),probe_.Barriers());
            }
        }
        t5c::render::TraceRenderLaunch("world-gpu-probe",msg);
        sprintf_s(msg,sizeof(msg),"sample=%llu raw_attempts=%u nck_attempts=%u nck_decoded=%u nck_noop=%u nck_rejected=%u",
            frame_,rawAttempts_,nckAttempts_,nckDecoded_,nckNoop_,nckRejected_);
        t5c::render::TraceRenderLaunch("world-nck-probe",msg);
    }
    static void CopyRectValue(std::int32_t (&out)[4],const RECT& r) {
        out[0]=r.left;out[1]=r.top;out[2]=r.right;out[3]=r.bottom;
    }
    FrameScope* previous_=nullptr;
    void* handle_=nullptr;
    bool motion_=false;
    LPDIRECTDRAWSURFACE preLight_=nullptr,backBuffer_=nullptr;
    unsigned long long frame_=0,start_=0;
    bool complete_=false;
    bool probeFailed_=false;
    bool live_=false,liveDone_=false,resident_=false;
    unsigned liveCandidates_=0;
    Phase referencePhase_=Terrain;
    bool phaseTiming_=false;
    unsigned phaseWidth_=0,phaseHeight_=0;
    unsigned long long shadowInitUs_=0,shadowBackdropUs_=0;
    PhaseClock::time_point phaseStart_{};
    std::array<unsigned long long,PhaseCount> phaseUs_={};
    unsigned referenceWorld_=0; int referenceX_=0,referenceY_=0;
    unsigned initializedWidth_=0,initializedHeight_=0;
    bool inShadowPass_=false;
    unsigned probeWidth_=0,probeHeight_=0;
    unsigned rawAttempts_=0,nckAttempts_=0,nckDecoded_=0,nckNoop_=0,nckRejected_=0;
    BatchCapture probe_;
};
}}
#endif
