#ifndef T5C_WGPU_BRIDGE_H
#define T5C_WGPU_BRIDGE_H

#include <windows.h>
#include "SurfaceCompat.h"
#include "RenderBackend.h"
#include "RenderLaunch.h"
#include "SdlWindowBridge.h"
#include "ZoneDiagnostics.h"
#include "StaticSpriteOverlay.h"
#include "WorldProbeAbi.h"
#include "ResidentWorldFrame.h"
#include "RustAssetPacks.h"
#include "DebugOverlay.h"
#include "ReferenceLogBudget.h"
#include "AsyncWorldMailbox.h"
#include <thread>
#include <atomic>
#include <array>
#include <algorithm>
#include <utility>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <cstddef>

// Upload the native RGB565 CPU game frame to the Rust/wgpu presenter.
// The DLL is optional and is loaded from the executable directory, never PATH.
class WgpuBridge {
    typedef void* (__cdecl *CreateFn)(void*, void*, unsigned, unsigned);
    typedef int (__cdecl *UploadFn)(void*, const unsigned char*, size_t, unsigned, unsigned,
                                    size_t, unsigned, unsigned, unsigned, unsigned);
    typedef int (__cdecl *PresentFn)(void*, unsigned, unsigned);
    typedef int (__cdecl *PresentCaptureFn)(void*,unsigned,unsigned,const wchar_t*,size_t);
    typedef int (__cdecl *WorldCropFn)(void*,unsigned,unsigned,unsigned,unsigned);
    typedef unsigned long long (__cdecl *PresentedCountFn)(void*);
    typedef int (__cdecl *RefreshFn)(void*,unsigned,unsigned,int,int);
    typedef int (__cdecl *RefreshStaticFn)(void*,unsigned,unsigned);
    typedef int (__cdecl *MotionFn)(void*,unsigned,unsigned,int,int,unsigned long long,
        const t5c::render::MotionActor*,unsigned);
    typedef int (__cdecl *MotionTaggedFn)(void*,unsigned,unsigned,int,int,unsigned long long,
        const t5c::render::MotionActor*,unsigned,const t5c::render::SpriteActorKey*,unsigned);
    typedef int (__cdecl *DebugBitmapFn)(void*,const unsigned char*,size_t,unsigned,unsigned);
    typedef int (__cdecl *UploadSpriteFn)(void*, const unsigned char*, size_t, unsigned, unsigned, size_t,
        int, int, int, int, int, int, unsigned, unsigned, unsigned);
    typedef int (__cdecl *QueueSpriteFn)(void*, const unsigned char*, size_t, unsigned, unsigned, size_t,
        int, int, int, int, int, int, unsigned, unsigned, unsigned, unsigned);
    typedef int (__cdecl *QueueRgbaFn)(void*, const unsigned char*, size_t, unsigned, unsigned, size_t,
        int, int, int, int, int, int, unsigned);
    typedef int (__cdecl *WorldProbeFn)(void*,const unsigned char*,const unsigned char*,const unsigned char*,
        size_t,unsigned,unsigned,unsigned,unsigned,unsigned,void*);
    typedef int (__cdecl *WorldBatchProbeFn)(void*,const unsigned char*,const unsigned char*,size_t,
        const unsigned char*,size_t,const t5c::render::WorldProbeDraw*,unsigned,unsigned,unsigned,t5c::render::WorldProbeResult*);
    typedef int (__cdecl *WorldMixedProbeFn)(void*,const unsigned char*,const unsigned char*,size_t,
        const unsigned char*,size_t,const t5c::render::WorldMixedProbeDraw*,unsigned,unsigned,unsigned,t5c::render::WorldProbeResult*);
    typedef int (__cdecl *WorldNckPatchFn)(void*,const unsigned char*,size_t,
        const unsigned char*,size_t,unsigned char*,size_t,unsigned,unsigned);
    typedef int (__cdecl *ResidentWorldFn)(void*,const unsigned char*,size_t,const unsigned char*,size_t,
        const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned);
    typedef int (__cdecl *ResidentSpritesFn)(void*,const unsigned char*,size_t,const unsigned char*,size_t,
        const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,const std::uint16_t*,size_t,
        const t5c::render::ResidentSpriteDraw*,unsigned,const unsigned char*,size_t,unsigned);
    typedef int (__cdecl *CommonShadowsFn)(void*,const unsigned char*,size_t);
    typedef int (__cdecl *WorldHdFn)(void*,unsigned,const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);
    typedef int (__cdecl *WorldHdActorFn)(void*,unsigned,const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);
    typedef void (__cdecl *DestroyFn)(void*);

    struct Guard {
        CRITICAL_SECTION& cs;
        explicit Guard(CRITICAL_SECTION& c) : cs(c) { EnterCriticalSection(&cs); }
        ~Guard() { LeaveCriticalSection(&cs); }
    };

    CRITICAL_SECTION lock_;
    volatile LONG active_;
    HMODULE dll_;
    void* presenter_;
    CreateFn create_;
    UploadFn upload_;
    PresentFn present_;
    PresentCaptureFn presentCapture_=nullptr;
    WorldCropFn worldCrop_=nullptr;
    PresentedCountFn presentedCount_=nullptr;
    RefreshFn refresh_=nullptr;
    RefreshStaticFn refreshStatic_=nullptr;
    MotionFn motion_=nullptr;
    MotionTaggedFn motionTagged_=nullptr;
    bool refreshReady_=false,refreshLogged_=false;
    int cursorX_=0,cursorY_=0;
    unsigned refreshW_=0,refreshH_=0;
    DebugBitmapFn debugBitmap_=nullptr;
    t5c::debug::Overlay debugOverlay_;
    UploadSpriteFn uploadSprite_;
    QueueSpriteFn queueSprite_;
    QueueRgbaFn queueRgba_;
    bool nativeSpriteEnabled_;
    bool spriteEnabled_;
    DestroyFn destroy_;
    WorldProbeFn worldProbe_;
    WorldBatchProbeFn worldBatchProbe_;
    WorldMixedProbeFn worldMixedProbe_=nullptr;
    bool worldProbeFailed_;
    WorldNckPatchFn worldNckPatch_=nullptr;
    bool worldNckPatchFailed_=false;
    ResidentWorldFn residentWorld_=nullptr;
    ResidentSpritesFn residentSprites_=nullptr;
    WorldHdFn worldHd_=nullptr;
    WorldHdActorFn worldHdActor_=nullptr;
    CommonShadowsFn commonShadows_=nullptr;
    unsigned long long commonShadowFrames_=0;
    bool residentWorldFailed_=false;
    unsigned long long residentStaged_=0,residentSpritesStaged_=0,layerActorTotal_=0,layerShadowTotal_=0;
    bool residentSpritesMissingLogged_=false;
    HWND hwnd_;

    struct PixelSnapshot {
        std::vector<unsigned char> bytes;
        unsigned width=0,height=0,bits=0,red=0,green=0,blue=0;
        size_t pitch=0;
    };
    struct OverlaySnapshot {
        PixelSnapshot legacy;
        t5c::render::OverlayGeometry geometry={},nativeGeometry={};
        std::vector<unsigned char> rgba;
        unsigned rgbaW=0,rgbaH=0,low=0,high=0;
        bool keyed=false,interfaceSprite=false;
    };
    struct AsyncFrame {
        PixelSnapshot frame;
        std::array<OverlaySnapshot,8> overlays;
        size_t overlayCount=0;
        t5c::render::ResidentWorldFrame world;
        t5c::render::MotionFrame motion;
        unsigned outputW=0,outputH=0;
        int cursorX=0,cursorY=0;
        bool cursor=false;
        std::uint64_t submittedUs=0;
    };
    using Mailbox=t5c::render::AsyncWorldMailbox<AsyncFrame>;
    Mailbox mailbox_;
    std::thread renderWorker_;
    std::atomic<bool> asyncEnabled_{false};
    static std::uint64_t ClockUs() {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            Mailbox::Clock::now().time_since_epoch()).count());
    }

    static void Log(const char* message) {
        t5c::render::TraceRenderLaunch("bridge", message);
    }

    bool Load() {
        if (dll_) return create_ && upload_ && present_ && destroy_;
        wchar_t path[MAX_PATH] = {};
        DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
        if (!length || length >= MAX_PATH) return false;
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash) return false;
        const wchar_t fileName[] = L"t5c_wgpu_presenter.dll";
        size_t directoryLength = static_cast<size_t>(slash + 1 - path);
        if (directoryLength + sizeof(fileName) / sizeof(fileName[0]) > MAX_PATH) return false;
        memcpy(path + directoryLength, fileName, sizeof(fileName));
        dll_ = LoadLibraryW(path);
        if (!dll_) return false;
        create_ = reinterpret_cast<CreateFn>(GetProcAddress(dll_, "t5c_wgpu_create"));
        upload_ = reinterpret_cast<UploadFn>(GetProcAddress(dll_, "t5c_wgpu_upload"));
        present_ = reinterpret_cast<PresentFn>(GetProcAddress(dll_, "t5c_wgpu_present"));
        presentCapture_=reinterpret_cast<PresentCaptureFn>(GetProcAddress(dll_,"t5c_wgpu_present_capture"));
        worldCrop_=reinterpret_cast<WorldCropFn>(GetProcAddress(dll_,"t5c_wgpu_world_crop"));
        presentedCount_=reinterpret_cast<PresentedCountFn>(GetProcAddress(dll_,"t5c_wgpu_presented_count"));
        refresh_=reinterpret_cast<RefreshFn>(GetProcAddress(dll_,"t5c_wgpu_refresh_world"));
        refreshStatic_=reinterpret_cast<RefreshStaticFn>(GetProcAddress(dll_,"t5c_wgpu_refresh_world_static"));
        motion_=reinterpret_cast<MotionFn>(GetProcAddress(dll_,"t5c_wgpu_world_motion"));
        motionTagged_=reinterpret_cast<MotionTaggedFn>(GetProcAddress(dll_,"t5c_wgpu_world_motion_tagged"));
        debugBitmap_=reinterpret_cast<DebugBitmapFn>(GetProcAddress(dll_,"t5c_wgpu_debug_bitmap"));
        // Optional additive ABI; older presenter DLLs remain supported.
        uploadSprite_ = reinterpret_cast<UploadSpriteFn>(GetProcAddress(dll_, "t5c_wgpu_upload_sprite"));
        queueSprite_ = reinterpret_cast<QueueSpriteFn>(GetProcAddress(dll_, "t5c_wgpu_queue_sprite"));
        queueRgba_ = reinterpret_cast<QueueRgbaFn>(GetProcAddress(dll_, "t5c_wgpu_queue_rgba_sprite"));
        worldProbe_ = reinterpret_cast<WorldProbeFn>(GetProcAddress(dll_, "t5c_wgpu_world_probe"));
        worldBatchProbe_ = reinterpret_cast<WorldBatchProbeFn>(GetProcAddress(dll_, "t5c_wgpu_world_batch_probe"));
        worldMixedProbe_ = reinterpret_cast<WorldMixedProbeFn>(GetProcAddress(dll_, "t5c_wgpu_world_mixed_probe"));
        worldNckPatch_ = reinterpret_cast<WorldNckPatchFn>(GetProcAddress(dll_, "t5c_wgpu_world_nck_patch_async"));
        residentWorld_ = reinterpret_cast<ResidentWorldFn>(GetProcAddress(dll_, "t5c_wgpu_resident_world"));
        commonShadows_ = reinterpret_cast<CommonShadowsFn>(GetProcAddress(dll_, "t5c_wgpu_world_common_shadows"));
        worldHd_ = reinterpret_cast<WorldHdFn>(GetProcAddress(dll_, "t5c_wgpu_world_hd_sprite_v2"));
        worldHdActor_ = reinterpret_cast<WorldHdActorFn>(GetProcAddress(dll_, "t5c_wgpu_world_hd_actor_v1"));
        residentSprites_ = reinterpret_cast<ResidentSpritesFn>(GetProcAddress(dll_, "t5c_wgpu_resident_world_mixed_v2"));
        destroy_ = reinterpret_cast<DestroyFn>(GetProcAddress(dll_, "t5c_wgpu_destroy"));
        if (!create_ || !upload_ || !present_ || !destroy_) {
            FreeLibrary(dll_);
            dll_ = NULL;
            return false;
        }
        // Keep the module resident until process exit, avoiding unload while
        // a native graphics driver's worker thread may still reference it.
        return true;
    }

    void Disable(const char* reason) {
        asyncEnabled_.store(false);
        mailbox_.Pause();
        refreshReady_=false;
        debugOverlay_.Stop();
        Log(reason);
        InterlockedExchange(&active_, 0);
        if (presenter_) {
            destroy_(presenter_);
            presenter_ = NULL;
        }
    }

    bool StageResident(t5c::render::ResidentWorldFrame& world,unsigned width,unsigned height,
                       const t5c::render::MotionFrame& motion,bool retainCursor) {
        // A stage is single-use and follows the exact CPU frame upload.
        // Old DLLs or unsupported zoom/geometry retain the complete CPU base.
        if (world.ready) {
            world.ready=false;
            try {world.PrepareForGpu();} catch(...) {Log("resident preparation failed; complete CPU frame retained");return true;}
            if (residentWorld_ && !residentWorldFailed_ &&
                world.width==width && world.height==height && (!world.Zoomed() || worldCrop_)) {
                const auto& nck=world.sprites;
                // The pre-light upload contains holes only for validated owned
                // pixels. Never send that source to an old/non-sprite ABI.
                if (nck.owned && !residentSprites_) {
                    if (!residentSpritesMissingLogged_) {
                        residentSpritesMissingLogged_=true;
                        Log("resident mixed export missing; full CPU frame preserved");
                    }
                } else {
                    const auto mixedStart=ClockUs();
                    const bool staged=nck.owned ?
                        residentSprites_(presenter_,world.source.data(),world.source.size(),world.light.data(),world.light.size(),
                            world.reference.data(),world.reference.size(),world.width,world.height,world.mode,world.mask,world.shift,
                            nck.owners.data(),nck.owners.size(),nck.draws.data(),static_cast<unsigned>(nck.draws.size()),
                            nck.pixels.data(),nck.pixels.size(),nck.owned)!=0 :
                        residentWorld_(presenter_,world.source.data(),world.source.size(),world.light.data(),world.light.size(),
                            world.reference.data(),world.reference.size(),world.width,world.height,world.mode,world.mask,world.shift)!=0;
                    const auto mixedUs=ClockUs()-mixedStart;
                    if (staged) {
                        if (world.Zoomed() && !worldCrop_(presenter_,world.cropX,world.cropY,world.cropW,world.cropH)) {
                            // Re-upload on the normal CPU fallback path instead
                            // of presenting a resident stage with wrong geometry.
                            Log("world crop rejected; replaying complete CPU frame");
                            return false;
                        }
                        static thread_local unsigned previousCrop[4]={};
                        if (previousCrop[0]!=world.cropX || previousCrop[1]!=world.cropY ||
                            previousCrop[2]!=world.cropW || previousCrop[3]!=world.cropH) {
                            previousCrop[0]=world.cropX;previousCrop[1]=world.cropY;
                            previousCrop[2]=world.cropW;previousCrop[3]=world.cropH;
                            char msg[160]={};sprintf_s(msg,sizeof(msg),"world-crop: x=%u y=%u w=%u h=%u; GPU composition staged",
                                world.cropX,world.cropY,world.cropW,world.cropH);Log(msg);
                        }
                        const auto& shadow=nck.commonShadows;
                        if(shadow.visible && !shadow.packed.empty()) {
                            if(!commonShadows_ || !commonShadows_(presenter_,shadow.packed.data(),shadow.packed.size())) {
                                Log("common shadow upload rejected; full CPU frame preserved");return false;
                            }
                            ++commonShadowFrames_;
                            if(commonShadowFrames_==1 || commonShadowFrames_%150==0) {
                                char msg[256]={};sprintf_s(msg,sizeof(msg),"common-shadows: frames=%llu visible=%u soft_samples=%u nck_pixels=%u overlaps=%u rejected=%u; max opacity, single GPU composition",
                                    commonShadowFrames_,shadow.visible,shadow.softPixels,shadow.nckPixels,shadow.overlaps,shadow.conflicts);Log(msg);
                            }
                        }
                        bool actorContoursStaged=false;
                        if (nck.owned && worldHd_ && (t5c::render::EnvEquals("T5C_WORLD_HD","1") ||
                            t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1"))) {
                            unsigned accepted=0;
                            // Existing V10 diagnostics and new exact V11 provider.
                            static const bool diagnostics=t5c::render::EnvEquals("T5C_WORLD_HD_V10_DIAGNOSTICS","1") ||
                                t5c::render::EnvEquals("T5C_WORLD_HD_V11_DIAGNOSTICS","1");
                            static const bool contours=t5c::render::EnvEquals("T5C_WORLD_HD_V11_CONTOURS","1");
                            using Batch=t5c::render::ResidentSpriteBatch;
                            const bool saturated=nck.draws.size()>=Batch::MaxDraws ||
                                nck.normal+nck.mirror>=Batch::MaxPerKind || nck.raw>=Batch::MaxPerKind ||
                                nck.attempts>=Batch::MaxAttempts || nck.rawAttempts>=Batch::MaxAttempts;
                            // On a possibly truncated batch, do not claim new background or multilayer cells.
                            const bool actorPilot=contours && worldHdActor_ && !nck.hdEffects && !nck.hdOccluded;
                            struct PackStats {unsigned found=0,staged=0,grouped=0,owned=0,clean=0,chain=0,
                                partialCertified=0,partialFallback=0,expandCells=0,shadowCells=0;};
                            std::array<PackStats,2> pack={};
                            static thread_local unsigned long long next=0;
                            static thread_local unsigned frames=0,withPack[2]={},peakFound[2]={},peakStaged[2]={};
                            static thread_local bool seen[2]={};
                            const auto now=GetTickCount64();
                            const bool scheduledSample=diagnostics && now>=next;
                            // Per-frame group identities are deliberately distinct even
                            // when actors share the same texture, palette or pose.
                            std::array<t5c::render::SpriteActorKey,Batch::MaxDynamicDraws> groups={};
                            unsigned groupCount=0;
                            unsigned terrainCount=0,terrainFound=0,terrainStaged=0,terrainNoOwner=0,terrainMissing=0,
                                terrainStageRejected=0,terrainScale[3]={};
                            unsigned terrainExamples=0;
                            static thread_local unsigned long long nextTerrain=0;
                            const bool terrainReport=now>=nextTerrain;
                            const auto hdLoopStart=ClockUs();
                            unsigned long long acquireUs=0,hdStageUs=0,diagnosticUs=0;
                            while(terrainCount<nck.draws.size() && nck.draws[terrainCount].format==Batch::Terrain) ++terrainCount;
                            for(unsigned order=0;order<nck.draws.size();++order) {
                                const unsigned i=(order+terrainCount)%nck.draws.size();
                                const auto& a=nck.drawAssets[i];const auto& d=nck.draws[i];
                                const auto terrainReason=[&](const char* reason) {
                                    if(i>=terrainCount || !terrainReport || terrainExamples>=6) return;
                                    ++terrainExamples;
                                    char msg[256]={};sprintf_s(msg,sizeof(msg),"terrain-stage-refused: name=%.96s dest=%u,%u,%u,%u crop=%u,%u mirror=%u reason=%s owned=%u",
                                        a.name.c_str(),d.x,d.y,d.width,d.height,a.cropX,a.cropY,a.mirror,reason,nck.ownedByDraw[i]);Log(msg);
                                };
                                if(i<terrainCount && !nck.ownedByDraw[i]) {
                                    ++terrainNoOwner;terrainReason("no-owned-pixels");continue;
                                }
                                if(a.name.empty()) {if(i<terrainCount) {++terrainMissing;terrainReason("metadata");}continue;}
                                const auto acquireStart=ClockUs();
                                const T5CWorldRgbaLease asset(reinterpret_cast<const unsigned char*>(a.name.data()),a.name.size(),a.width,a.height,i<terrainCount);
                                const auto& v=asset.view;
                                const bool found=static_cast<bool>(asset);
                                const unsigned provider=found?t5c_world_sprite_character_provider(v.lease):0;
                                acquireUs+=ClockUs()-acquireStart;
                                const auto hdStageStart=ClockUs();
                                unsigned group=0;
                                const auto actor=nck.drawActors[i];
                                if(actorPilot && provider==11 && actor.id && v.scale==4 && d.format!=Batch::HdRaw) {
                                    unsigned k=0;
                                    for(;k<groupCount;++k) if(groups[k].id==actor.id && groups[k].kind==actor.kind) break;
                                    if(k==groupCount && groupCount<groups.size()) groups[groupCount++]=actor;
                                    if(k<groupCount) group=(k+1)|(saturated?256u:0u);
                                }
                                const bool grouped=group && worldHdActor_(presenter_,i,v.pixels,v.len,v.width,v.height,v.scale,
                                    a.cropX,a.cropY,a.mirror,v.id,group)!=0;
                                if(grouped) actorContoursStaged=true;
                                const bool uploaded=grouped || (found && worldHd_(presenter_,i,v.pixels,v.len,v.width,v.height,v.scale,a.cropX,a.cropY,a.mirror,v.id)!=0);
                                hdStageUs+=ClockUs()-hdStageStart;
                                if(uploaded) ++accepted;
                                if(i<terrainCount) {
                                    terrainFound+=found?1:0;terrainStaged+=uploaded?1:0;
                                    if(!found) {++terrainMissing;terrainReason("asset-unavailable");}
                                    else if(!uploaded) {++terrainStageRejected;terrainReason("gpu-stage-rejected");}
                                    else if(v.scale==1 || v.scale==2 || v.scale==4) ++terrainScale[v.scale==1?0:v.scale==2?1:2];
                                }
                                const auto diagnosticStart=ClockUs();
                                if(diagnostics && provider>=10 && provider<=11) {
                                    auto& stats=pack[provider-10];
                                    ++stats.found;if(uploaded) ++stats.staged;if(grouped) ++stats.grouped;
                                    // The CPU sample counts candidates, not a GPU readback.
                                    // Count partial texels only on a bounded diagnostic sample.
                                    if((scheduledSample || !seen[provider-10]) && uploaded) for(unsigned yy=0;yy<d.height;++yy) for(unsigned xx=0;xx<d.width;++xx) {
                                        const size_t at=static_cast<size_t>(d.y+yy)*world.width+d.x+xx;
                                        const auto o=nck.owners[at];
                                        if(o==Batch::Conflict) continue;
                                        const bool owns=(o&Batch::DrawMask)==i+1;
                                        const bool bare=o==Batch::CleanLayer;
                                        if(!owns && !(bare && grouped && !saturated)) continue;
                                        const bool shadowed=shadow.visible && shadow.packed.size()>at*4+2 && shadow.packed[at*4+2]!=0;
                                        const bool clean=!shadowed && (o&Batch::CleanLayer)!=0;
                                        const bool chain=!shadowed && (o&Batch::ActorLayer)!=0;
                                        if(owns) {++stats.owned;if(clean) ++stats.clean;if(chain) ++stats.chain;if(shadowed) ++stats.shadowCells;}
                                        unsigned translucent=0,ink=0;
                                        for(unsigned sy=0;sy<v.scale;++sy) for(unsigned sx=0;sx<v.scale;++sx) {
                                            const auto tx=(a.cropX+xx)*v.scale+sx,ty=(a.cropY+yy)*v.scale+sy;
                                            if(tx>=v.width || ty>=v.height) continue;
                                            const auto alpha=v.pixels[(static_cast<size_t>(ty)*v.width+(a.mirror?v.width-1-tx:tx))*4+3];
                                            if(alpha) ++ink;if(alpha<255) ++translucent;
                                        }
                                        if(bare && ink && !shadowed) ++stats.expandCells;
                                        if(owns && translucent) {
                                            const bool explicitBackdrop=d.format==Batch::HdRaw &&
                                                (nck.pixels[4u*d.offsetWords+8u*(static_cast<size_t>(yy)*d.width+xx)+4]&3u)==Batch::HdInk;
                                            if(!shadowed && (clean || explicitBackdrop || (chain && grouped && !saturated))) stats.partialCertified+=translucent;
                                            else stats.partialFallback+=translucent;
                                        }
                                    }
                                }
                                if(a.name=="Chairs 1" && a.width==84 && a.height==60) {
                                    const auto& d=nck.draws[i];
                                    static thread_local t5c::reference_log::WindowBudget<8> benchSamples;
                                    auto key=t5c::reference_log::Mix(2166136261u,uploaded?1u:0u);
                                    for(const auto q:{d.x,d.y,d.width,d.height,a.cropX,a.cropY,a.mirror})
                                        key=t5c::reference_log::Mix(key,q);
                                    if(benchSamples.Accept(GetTickCount64(),key)) {
                                        unsigned owners=0;
                                        for(unsigned yy=0;yy<d.height;++yy) for(unsigned xx=0;xx<d.width;++xx) {
                                            const auto o=nck.owners[static_cast<size_t>(d.y+yy)*world.width+d.x+xx];
                                            if(o!=t5c::render::ResidentSpriteBatch::Conflict && (o&t5c::render::ResidentSpriteBatch::DrawMask)==i+1) ++owners;
                                        }
                                        char msg[256]={};sprintf_s(msg,sizeof(msg),"bench-terrain: stem=s-4368616972732031-84x60 found=%u gpu_staged=%u owned_pixels=%u dest=(%u,%u,%u,%u) crop=(%u,%u) mirror=%u presented=unverified",
                                            found?1u:0u,uploaded?1u:0u,owners,d.x,d.y,d.width,d.height,a.cropX,a.cropY,a.mirror);Log(msg);
                                    }
                                }
                                if(a.name=="RockDoor1" && a.width==40 && a.height==99 && t5c::render::EnvEquals("T5C_REFERENCE_ROCKDOOR1","1")) {
                                    // Sample before scanning ownership. The normal renderer and HD
                                    // staging still run every frame; only diagnostics are budgeted.
                                    const auto& d=nck.draws[i];
                                    static thread_local t5c::reference_log::WindowBudget<4> samples;
                                    auto hash=t5c::reference_log::Mix(2166136261u,found?1u:0u);
                                    hash=t5c::reference_log::Mix(hash,uploaded?1u:0u);
                                    for(const auto v:{d.x,d.y,d.width,d.height,a.cropX,a.cropY,a.mirror})
                                        hash=t5c::reference_log::Mix(hash,v);
                                    if(samples.Accept(GetTickCount64(),hash)) {
                                        // Ownership is not proof of actual presentation.
                                        unsigned owners=0;
                                        for(unsigned yy=0;yy<d.height;++yy) for(unsigned xx=0;xx<d.width;++xx) {
                                            const auto o=nck.owners[static_cast<size_t>(d.y+yy)*world.width+d.x+xx];
                                            if(o!=t5c::render::ResidentSpriteBatch::Conflict && (o&t5c::render::ResidentSpriteBatch::DrawMask)==i+1) ++owners;
                                        }
                                        char msg[256]={};sprintf_s(msg,sizeof(msg),"sprite-reference: RockDoor1 stem=s-526f636b446f6f7231-40x99 found=%u gpu_staged=%u owned_pixels=%u dest=(%u,%u,%u,%u) crop=(%u,%u) mirror=%u presented=unverified",
                                            found?1u:0u,uploaded?1u:0u,owners,d.x,d.y,d.width,d.height,a.cropX,a.cropY,a.mirror);Log(msg);
                                    }
                                }
                                diagnosticUs+=ClockUs()-diagnosticStart;
                            }
                            const auto hdLoopUs=ClockUs()-hdLoopStart;
                            static thread_local unsigned perfFrames=0;
                            static thread_local unsigned long long perfPrepare=0,perfMixed=0,perfAcquire=0,perfStage=0,perfDiagnostic=0,perfLoop=0,
                                perfTerrainFound=0,perfTerrainStaged=0,perfTerrainMissing=0,perfTerrainRejected=0,perfTerrainNoOwner=0;
                            ++perfFrames;perfPrepare+=nck.prepareUs;perfMixed+=mixedUs;perfAcquire+=acquireUs;
                            perfStage+=hdStageUs;perfDiagnostic+=diagnosticUs;perfLoop+=hdLoopUs;
                            perfTerrainFound+=terrainFound;perfTerrainStaged+=terrainStaged;perfTerrainMissing+=terrainMissing;
                            perfTerrainRejected+=terrainStageRejected;perfTerrainNoOwner+=terrainNoOwner;
                            if(terrainReport) {
                                char msg[768]={};sprintf_s(msg,sizeof(msg),
                                    "terrain-hd: frame_records=%u found=%u gpu_staged=%u fallback=%u no_owned_pixels=%u asset_unavailable=%u stage_rejected=%u scale1=%u scale2=%u scale4=%u owned_pixels=%u conflicts=%u overlaps=%u pre_submit_refused=%u presented=unverified",
                                    terrainCount,terrainFound,terrainStaged,terrainCount-terrainStaged,terrainNoOwner,terrainMissing,terrainStageRejected,
                                    terrainScale[0],terrainScale[1],terrainScale[2],nck.terrainOwned,nck.terrainConflicts,nck.terrainOverlaps,
                                    nck.terrainSelection.eligible-nck.terrainSelection.retained);
                                Log(msg);
                                sprintf_s(msg,sizeof(msg),"terrain-stage-total: frames=%u found=%llu staged=%llu unavailable=%llu stage_rejected=%llu no_owned=%llu",
                                    perfFrames,perfTerrainFound,perfTerrainStaged,perfTerrainMissing,perfTerrainRejected,perfTerrainNoOwner);Log(msg);
                                sprintf_s(msg,sizeof(msg),
                                    "resident-perf: frames=%u prepare_mean_us=%llu mixed_stage_mean_us=%llu asset_acquire_mean_us=%llu hd_stage_mean_us=%llu diagnostic_mean_us=%llu hd_loop_mean_us=%llu inventory=%u v11_diagnostic=%u",
                                    perfFrames,perfPrepare/perfFrames,perfMixed/perfFrames,perfAcquire/perfFrames,perfStage/perfFrames,
                                    perfDiagnostic/perfFrames,perfLoop/perfFrames,t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1")?1u:0u,diagnostics?1u:0u);
                                Log(msg);nextTerrain=now+5000;perfFrames=0;
                                perfPrepare=perfMixed=perfAcquire=perfStage=perfDiagnostic=perfLoop=0;
                                perfTerrainFound=perfTerrainStaged=perfTerrainMissing=perfTerrainRejected=perfTerrainNoOwner=0;
                            }
                            if(diagnostics) {
                                ++frames;
                                bool report=now>=next;
                                for(unsigned p=0;p<2;++p) {
                                    const auto& a=pack[p];if(a.found) ++withPack[p];
                                    peakFound[p]=(std::max)(peakFound[p],a.found);peakStaged[p]=(std::max)(peakStaged[p],a.staged);
                                    if(a.found && !seen[p]) report=true;
                                }
                                if(report) {
                                    char line[768]={};
                                    for(unsigned p=0;p<2;++p) {
                                        const auto& a=pack[p];
                                        sprintf_s(line,sizeof(line),"world-hd-v%u: provider=t5c-personnages-v%u frames=%u frames_with_pack=%u peak_found=%u peak_staged=%u sample_found=%u sample_staged=%u stage_rejected=%u owned_pixels=%u clean_pixels=%u chain_pixels=%u partial_certified_texels=%u partial_legacy_fallback_texels=%u expansion_candidate_cells=%u shadow_cells=%u grouped_draws=%u actor_groups=%u saturated=%u total_draws=%u capacity=%u logical=%ux%u presented=unverified",
                                            p+10,p+10,frames,withPack[p],peakFound[p],peakStaged[p],a.found,a.staged,a.found-a.staged,a.owned,a.clean,a.chain,a.partialCertified,a.partialFallback,a.expandCells,a.shadowCells,a.grouped,groupCount,saturated?1u:0u,
                                            static_cast<unsigned>(nck.draws.size()),static_cast<unsigned>(Batch::MaxDraws),world.width,world.height);
                                        Log(line);
                                        T5CWorldV10CacheStats stats={};
                                        if(t5c_world_character_cache_stats(p+10,&stats)) {
                                            sprintf_s(line,sizeof(line),"world-hd-v%u-cache: hits=%llu loads=%llu rejected=%llu evictions=%llu bytes=%llu entries=%llu load_total_us=%llu load_max_us=%llu cache_total_bytes=%llu cache_total_entries=%llu",
                                                p+10,stats.hits,stats.loads,stats.rejected,stats.evictions,stats.bytes,stats.entries,
                                                stats.load_us,stats.load_max_us,stats.total_bytes,stats.total_entries);Log(line);
                                        }
                                        if(a.found) seen[p]=true;
                                        withPack[p]=peakFound[p]=peakStaged[p]=0;
                                    }
                                    next=now+5000;frames=0;
                                }
                            }
                            if(accepted && (residentStaged_==0 || residentStaged_%150==0)) {
                                char msg[128]={};sprintf_s(msg,sizeof(msg),"world-hd: %u native RGBA8 draw replacements staged",accepted);Log(msg);
                            }
                        }
                        if(nck.hdEffects || nck.hdOccluded) {
                            static thread_local t5c::reference_log::WindowBudget<4> hdSamples;
                            auto key=t5c::reference_log::Mix(2166136261u,nck.hdEffects);
                            key=t5c::reference_log::Mix(key,nck.hdOccluded?1u:0u);
                            if(hdSamples.Accept(GetTickCount64(),key)) {
                                char msg[128]={};sprintf_s(msg,sizeof(msg),"world-hd-effects: outline_or_alpha=%u actor_reveal_pixels=%u",
                                    nck.hdEffects,nck.hdOccluded);Log(msg);
                            }
                        }
                        // Stage only complete, unzoomed resident world updates.
                        // Async replay can interpolate even without a movable cursor.
                        // V11 pilot keeps independent GPU refresh but does not interpolate
                        // its changed silhouettes through the old motion masks.
                        if (retainCursor && !actorContoursStaged && !world.Zoomed() && !nck.hdEffects && !nck.hdOccluded && motion_ && motion.ready) {
                            static const bool actorIds=!t5c::render::EnvEquals("T5C_WORLD_GPU_ACTOR_IDS","0");
                            const bool tagged=actorIds && motionTagged_ && nck.owned &&
                                motionTagged_(presenter_,motion.sequence,motion.world,motion.cameraX,motion.cameraY,
                                    motion.time,motion.actors.data(),motion.count,nck.drawActors.data(),static_cast<unsigned>(nck.draws.size()))!=0;
                            if (!tagged) motion_(presenter_,motion.sequence,motion.world,motion.cameraX,motion.cameraY,
                                motion.time,motion.actors.data(),motion.count);
                        }
                        if (++residentStaged_==1) Log("resident world lighting staged; no synchronous GPU readback");
                        if (nck.owned) ++residentSpritesStaged_;
                        const bool firstShadowLayer=nck.layerShadows && !layerShadowTotal_;
                        layerActorTotal_+=nck.layerActors;layerShadowTotal_+=nck.layerShadows;
                        if (firstShadowLayer || (nck.owned && (residentSpritesStaged_==1 || residentSpritesStaged_%150==0))) {
                            char layers[256]={};
                            sprintf_s(layers,sizeof(layers),"scene-layers: actor_pixels=%u shadow_pixels=%u actor_total=%llu shadow_total=%llu backdrop=%u",
                                nck.layerActors,nck.layerShadows,layerActorTotal_,layerShadowTotal_,nck.BackdropReady()?1u:0u);
                            Log(layers);
                        }
                        if ((nck.owned && (residentSpritesStaged_==1 || residentSpritesStaged_%150==0)) ||
                            (!nck.owned && t5c::render::ResidentSpritesEnabled() && residentStaged_%150==0)) {
                            char msg[640]={};
                            sprintf_s(msg,sizeof(msg),"mixed staged frames=%llu draws=%u raw=%u raw_keyed=%u normal=%u mirror=%u owned_pixels=%u raw_owned=%u nck_owned=%u CPU_overrides=%u overlaps=%u nck_attempts=%u raw_attempts=%u bytes=%u raw_bytes=%u nck_decode_us=%llu raw_copy_us=%llu prepare_us=%llu nck_fused=%u nck_fallback=%u nck_fused_us=%llu nck_fallback_us=%llu shadow_draws=%u shadow_owned=%u",
                                residentSpritesStaged_,static_cast<unsigned>(nck.draws.size()),nck.raw,nck.rawKeyed,nck.normal,nck.mirror,
                                nck.owned,nck.rawOwned,nck.nckOwned,nck.conflicts,nck.overlaps,nck.attempts,nck.rawAttempts,
                                static_cast<unsigned>(nck.pixels.size()),nck.rawBytes,nck.decodeUs,nck.rawCopyUs,nck.prepareUs,nck.nckFused,nck.nckFallback,nck.fusedUs,nck.fallbackUs,nck.shadowDraws,nck.shadowOwned);
                            Log(msg);
                        }
                    } else {
                        residentWorldFailed_=true;
                        Log("resident world stage failed; keeping full CPU lighting/frame");
                    }
                }
            }
        }
        return true;
    }


    static bool CopySurface(LPDIRECTDRAWSURFACE surface,PixelSnapshot& out,unsigned wantedW=0,unsigned wantedH=0) {
        DDPIXELFORMAT format={};format.dwSize=sizeof(format);
        if(!surface || surface->GetPixelFormat(&format)!=DD_OK || !(format.dwFlags&DDPF_RGB) ||
            (format.dwRGBBitCount!=16 && format.dwRGBBitCount!=32)) return false;
        DDSURFACEDESC d={};d.dwSize=sizeof(d);
        if(surface->Lock(NULL,&d,DDLOCK_WAIT|DDLOCK_READONLY,NULL)!=DD_OK) return false;
        bool ok=false;
        try {
            const unsigned w=wantedW?wantedW:d.dwWidth,h=wantedH?wantedH:d.dwHeight;
            const size_t row=static_cast<size_t>(w)*(format.dwRGBBitCount/8);
            if(d.lpSurface && w && h && w<=2048 && h<=2048 && w<=d.dwWidth && h<=d.dwHeight &&
                d.lPitch>0 && static_cast<size_t>(d.lPitch)>=row && (!wantedW || format.dwRGBBitCount==16)) {
                out.bytes.resize(row*h);
                const auto* src=static_cast<const unsigned char*>(d.lpSurface);
                if(static_cast<size_t>(d.lPitch)==row) std::memcpy(out.bytes.data(),src,row*h);
                else for(unsigned y=0;y<h;++y) std::memcpy(out.bytes.data()+y*row,src+y*static_cast<size_t>(d.lPitch),row);
                out.width=w;out.height=h;out.pitch=row;out.bits=format.dwRGBBitCount;
                out.red=format.dwRBitMask;out.green=format.dwGBitMask;out.blue=format.dwBBitMask;
                ok=true;
            }
        } catch(...) {ok=false;}
        return surface->Unlock(d.lpSurface)==DD_OK && ok;
    }

    bool UploadFrame(const PixelSnapshot& f) {
        return upload_(presenter_,f.bytes.data(),f.bytes.size(),f.width,f.height,f.pitch,
            f.bits,f.red,f.green,f.blue)!=0;
    }
    bool UploadPacketOverlays(const AsyncFrame& packet) {
        if(packet.overlayCount && (!spriteEnabled_ || !queueSprite_)) return false;
        for(size_t i=0;i<packet.overlayCount;++i) {
            const auto& o=packet.overlays[i];
            if(nativeSpriteEnabled_ && !o.rgba.empty()) {
                const auto& g=o.nativeGeometry;
                if(queueRgba_(presenter_,o.rgba.data(),o.rgba.size(),o.rgbaW,o.rgbaH,
                    static_cast<size_t>(o.rgbaW)*4,g.originX,g.originY,g.destination.left,g.destination.top,
                    g.destination.right,g.destination.bottom,0u)) continue;
                nativeSpriteEnabled_=false;
                return false; // discard an incomplete sprite tail; next frame uses the sync replay
            }
            const auto& f=o.legacy;const auto& g=o.geometry;
            if(!queueSprite_(presenter_,f.bytes.data(),f.bytes.size(),f.width,f.height,f.pitch,
                g.originX,g.originY,g.destination.left,g.destination.top,g.destination.right,g.destination.bottom,
                o.keyed?1u:0u,o.low,o.high,o.interfaceSprite?1u:0u)) {
                spriteEnabled_=false;return false;
            }
        }
        return true;
    }
    void UpdateDebug(unsigned w,unsigned h) {
        if(debugOverlay_.Active() && !debugOverlay_.Update(w,h,[&](const unsigned char* pixels,size_t len,unsigned bw,unsigned bh) {
            return debugBitmap_(presenter_,pixels,len,bw,bh)!=0;
        })) {
            debugOverlay_.Stop();Log("debug bitmap rejected; overlay disabled, gameplay unchanged");
        }
    }
    bool CurrentDrawable(unsigned w,unsigned h) const {
        RECT r={};
        return hwnd_ && !IsIconic(hwnd_) && GetClientRect(hwnd_,&r) && r.right>0 && r.bottom>0 &&
            static_cast<unsigned>(r.right)==w && static_cast<unsigned>(r.bottom)==h;
    }
    void AsyncFailure(const char* reason) {
        asyncEnabled_.store(false);
        mailbox_.Pause();
        refreshReady_=false;
        Log(reason);
    }
    void WorkerLoop() {
        const auto period=std::chrono::microseconds(16667);
        auto deadline=Mailbox::Clock::now();
        std::uint64_t replayEpoch=0,replaySourceUs=0,full=0,extra=0,skipped=0,fullUs=0,refreshUs=0,ageUs=0;
        std::uint64_t fullMaxUs=0,refreshMaxUs=0,queueMaxUs=0;
        std::uint64_t baseUploadUs=0,residentUs=0,overlayUs=0,presentCallUs=0;
        // A stalled legacy thread must not look healthy merely because the
        // presenter can keep replaying an old image. Normal 30 Hz updates
        // renew this lease every ~30 ms; allow short hitch/loading margins.
        constexpr std::uint64_t maxReplayAgeUs=500000;
        unsigned replayW=0,replayH=0;int lastX=0,lastY=0;
        bool replay=false,moveCursor=false;
        std::uint64_t lastReport=ClockUs();
        Log("async-render: dedicated GPU presenter running, 60 Hz target, one pending latest snapshot");
        try {
            for(;;) {
                auto work=mailbox_.Wait(deadline);
                if(work.stopped) break;
                {
                    Guard guard(lock_); // only presenter access is serialized, not world snapshots
                    if(!asyncEnabled_.load() || !presenter_ || !mailbox_.Current(work.epoch)) {
                        replay=false;
                    } else if(work.frame) {
                        auto& f=*work.frame;
                        replay=false;
                        if(!CurrentDrawable(f.outputW,f.outputH) || ClockUs()-f.submittedUs>maxReplayAgeUs) {
                            ++skipped;
                        } else {
                            const auto begin=ClockUs();
                            const auto before=presentedCount_(presenter_);
                            const auto baseStart=ClockUs();
                            const bool baseUploaded=UploadFrame(f.frame);
                            const auto baseElapsed=ClockUs()-baseStart;
                            if(!baseUploaded) {
                                AsyncFailure("async-render: frame upload failed, synchronous fallback");
                            } else {
                                // A rejected resident/crop stage restarts from the complete CPU base.
                                // Never submit an incomplete resident or overlay packet.
                                const auto residentStart=ClockUs();
                                bool staged=StageResident(f.world,f.frame.width,f.frame.height,f.motion,true);
                                if(!staged) staged=UploadFrame(f.frame);
                                const auto residentElapsed=ClockUs()-residentStart;
                                const auto overlayStart=ClockUs();
                                const bool overlays=staged && UploadPacketOverlays(f);
                                const auto overlayElapsed=ClockUs()-overlayStart;
                                if(!overlays) {
                                    AsyncFailure("async-render: stage rejected, synchronous fallback");
                                } else {
                                    UpdateDebug(f.frame.width,f.frame.height);
                                    // A capture, logical resize or transition may have invalidated
                                    // this generation during the GPU uploads. Recheck before present.
                                    if(mailbox_.Current(work.epoch) && CurrentDrawable(f.outputW,f.outputH)) {
                                        const auto presentStart=ClockUs();
                                        const bool presented=present_(presenter_,f.outputW,f.outputH)!=0;
                                        const auto presentElapsed=ClockUs()-presentStart;
                                        if(!presented) {
                                            AsyncFailure("async-render: presentation failed, synchronous fallback");
                                        } else if(presentedCount_(presenter_)!=before) {
                                            replay=true;replayEpoch=work.epoch;replaySourceUs=f.submittedUs;replayW=f.outputW;replayH=f.outputH;
                                            lastX=f.cursorX;lastY=f.cursorY;moveCursor=f.cursor && !f.world.Zoomed();
                                            const auto fullElapsed=ClockUs()-begin,queueElapsed=begin-f.submittedUs;
                                            ++full;fullUs+=fullElapsed;ageUs+=queueElapsed;
                                            baseUploadUs+=baseElapsed;residentUs+=residentElapsed;overlayUs+=overlayElapsed;presentCallUs+=presentElapsed;
                                            fullMaxUs=(std::max)(fullMaxUs,fullElapsed);
                                            queueMaxUs=(std::max)(queueMaxUs,queueElapsed);
                                            if(debugOverlay_.Active()) debugOverlay_.Presented(static_cast<std::uint32_t>(presentedCount_(presenter_)));
                                            t5c::diagnostics::FramePresented();
                                        } else ++skipped;
                                    } else ++skipped;
                                }
                            }
                        }
                    } else if(replay && replayEpoch==work.epoch && ClockUs()-replaySourceUs<=maxReplayAgeUs && CurrentDrawable(replayW,replayH)) {
                        const auto start=ClockUs();
                        const bool ok=moveCursor && refresh_ ?
                            refresh_(presenter_,replayW,replayH,work.cursorX-lastX,work.cursorY-lastY)!=0 :
                            refreshStatic_(presenter_,replayW,replayH)!=0;
                        if(ok) {
                            if(moveCursor) {lastX=work.cursorX;lastY=work.cursorY;}
                            const auto refreshElapsed=ClockUs()-start;
                            ++extra;refreshUs+=refreshElapsed;refreshMaxUs=(std::max)(refreshMaxUs,refreshElapsed);
                            t5c::debug::CountExtraPresent();
                            if(debugOverlay_.Active()) debugOverlay_.Presented(static_cast<std::uint32_t>(presentedCount_(presenter_)));
                            t5c::diagnostics::FramePresented();
                        } else {replay=false;++skipped;}
                    } else replay=false;
                }
                mailbox_.Recycle(std::move(work.frame));
                const auto now=ClockUs();
                if(now-lastReport>=5000000 && (full||extra||skipped)) {
                    const auto stats=mailbox_.GetStats();
                    const auto elapsed=now-lastReport;
                    char msg[480]={};
                    sprintf_s(msg,sizeof(msg),"async-render: worker full=%llu cached=%llu dropped=%llu skipped=%llu submitted=%llu elapsed_us=%llu full_mean_us=%llu refresh_mean_us=%llu queue_mean_us=%llu full_max_us=%llu refresh_max_us=%llu queue_max_us=%llu",
                        static_cast<unsigned long long>(full),static_cast<unsigned long long>(extra),
                        static_cast<unsigned long long>(stats.replaced),static_cast<unsigned long long>(skipped),
                        static_cast<unsigned long long>(stats.published),static_cast<unsigned long long>(elapsed),
                        static_cast<unsigned long long>(full?fullUs/full:0),static_cast<unsigned long long>(extra?refreshUs/extra:0),
                        static_cast<unsigned long long>(full?ageUs/full:0),static_cast<unsigned long long>(fullMaxUs),
                        static_cast<unsigned long long>(refreshMaxUs),static_cast<unsigned long long>(queueMaxUs));
                    Log(msg);
                    if(full) {
                        sprintf_s(msg,sizeof(msg),"async-render-stages: frames=%llu base_upload_mean_us=%llu resident_mean_us=%llu overlay_mean_us=%llu present_call_mean_us=%llu",
                            static_cast<unsigned long long>(full),static_cast<unsigned long long>(baseUploadUs/full),
                            static_cast<unsigned long long>(residentUs/full),static_cast<unsigned long long>(overlayUs/full),
                            static_cast<unsigned long long>(presentCallUs/full));Log(msg);
                    }
                    lastReport=now;full=extra=skipped=fullUs=refreshUs=ageUs=fullMaxUs=refreshMaxUs=queueMaxUs=0;
                    baseUploadUs=residentUs=overlayUs=presentCallUs=0;
                }
                deadline+=period;
                const auto clock=Mailbox::Clock::now();
                if(deadline<clock) deadline=clock; // no accumulating catch-up frames
            }
        } catch(...) {
            Guard guard(lock_);
            AsyncFailure("async-render: worker exception, synchronous fallback");
        }
        Log("async-render: GPU presenter worker stopped");
    }

    void StartWorker(const t5c::render::LaunchOptions& options) {
        // Keep diagnostic GPU probes and the legacy live patch path synchronous.
        if(!options.world.live || options.world.capture || !refreshStatic_ || !refresh_ || !queueSprite_ ||
            !presentedCount_ || t5c::render::EnvEquals("T5C_ASYNC_GPU","0") ||
            t5c::render::EnvEquals("T5C_HIGH_REFRESH","0") ||
            t5c::render::EnvEquals("T5C_WORLD_GPU_PATCH_LEGACY","1")) return;
        mailbox_.Reset();
        try {
            asyncEnabled_.store(true);
            renderWorker_=std::thread([this]{WorkerLoop();});
        } catch(...) {asyncEnabled_.store(false);Log("async-render: worker creation failed, synchronous fallback");}
    }
    void StopWorker() {
        asyncEnabled_.store(false);
        mailbox_.Stop();
        // Never join while holding the GPU lock.
        if(renderWorker_.joinable()) renderWorker_.join();
        mailbox_.Reset();
    }

public:
    WgpuBridge() : active_(0), dll_(NULL), presenter_(NULL), create_(NULL), upload_(NULL),
        present_(NULL), uploadSprite_(NULL), queueSprite_(NULL), queueRgba_(NULL), nativeSpriteEnabled_(false), spriteEnabled_(true), destroy_(NULL), worldProbe_(NULL), worldBatchProbe_(NULL), worldProbeFailed_(false), hwnd_(NULL) {
        InitializeCriticalSection(&lock_);
    }

    ~WgpuBridge() {
        // Normal shutdown uses Stop() before the native surfaces and the HWND are released.
        StopWorker();
        if (presenter_) destroy_(presenter_);
        DeleteCriticalSection(&lock_);
    }

    void Start(HWND hwnd, bool windowed, int srcWidth, int srcHeight) {
        const t5c::render::LaunchOptions options = t5c::render::ReadLaunchOptions();
        if (!options.wgpu) {
            Log("wgpu disabled; using native GDI fallback");
            return;
        }
        Guard guard(lock_);
        Log("experimental renderer requested");
        if (!windowed) {
            Log("wgpu start rejected: unexpected exclusive surface mode");
            return;
        }
        // raw-window-handle requires a valid HWND on its owner thread during
        // creation. All later calls are serialized through this bridge.
        if (!hwnd || GetWindowThreadProcessId(hwnd, NULL) != GetCurrentThreadId()) {
            Log("using native GDI fallback: window is not on initialization thread");
            return;
        }
        int drawableW = 0, drawableH = 0;
        auto& host = t5c::platform::WindowHost();
        // The game initializes the SDL3 input host independently of the
        // choice of presenter. Failure to create wgpu never disables input.
        if (!host.DrawableSize(hwnd, drawableW, drawableH)) {
            Log("using native GDI fallback: window drawable unavailable");
            return;
        }
        if (!Load()) {
            Log("using native GDI fallback: presenter DLL unavailable");
            return;
        }
        char spriteOption[8] = {};
        spriteEnabled_ = !(GetEnvironmentVariableA("T5C_GPU_SPRITES", spriteOption, sizeof(spriteOption)) == 1 &&
            spriteOption[0] == '0') && (queueSprite_ || uploadSprite_);
        Log(spriteEnabled_ ? "static GPU sprite layer available" : "static GPU sprite layer disabled or unavailable");
        nativeSpriteEnabled_ = spriteEnabled_ && queueRgba_;
        Log(nativeSpriteEnabled_ ? "native RGBA8 sprite ABI available" :
            "native RGBA8 sprite ABI disabled or unavailable; historical cursor preserved");
        residentWorldFailed_=false;residentStaged_=0;residentSpritesStaged_=0;residentSpritesMissingLogged_=false;
        if (t5c::render::ResidentWorldEnabled())
            Log(residentWorld_ ? "resident world lighting ABI available" : "resident world ABI missing; CPU frame fallback");
        if (t5c::render::ResidentSpritesEnabled())
            Log(residentSprites_ ? "resident mixed RAW/NCK sprite ownership ABI available" :
                "resident mixed ABI missing; full CPU fallback for sprite frames");
        Log("initial wgpu drawable size supplied by SDL3");
        hwnd_ = hwnd;
        presenter_ = create_(hwnd, reinterpret_cast<void*>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE)),
            static_cast<unsigned>(drawableW), static_cast<unsigned>(drawableH));
        if (!presenter_) {
            Log("using native GDI fallback: wgpu initialization failed");
            return;
        }
        if (options.debugOverlay) {
            if (presentedCount_ && debugBitmap_ && debugOverlay_.Start())
                Log("debug overlay enabled; isolated persistent GPU texture, asynchronous 1 Hz telemetry");
            else Log("debug overlay unavailable; gameplay unchanged");
        }
        if (options.borderless && !host.Borderless()) host.ToggleBorderless();
        host.DrainEvents(); // observe any initial borderless resize before the game loop
        InterlockedExchange(&active_, 1);
        t5c::diagnostics::StartWatchdog(hwnd);
        StartWorker(options);
    }


    bool AsyncWorldEnabled() const {return asyncEnabled_.load();}
    void SuspendAsyncWorld() {mailbox_.Pause();}
    void AsyncWorldBarrier() {mailbox_.Pause();Guard guard(lock_);}
    void UpdateAsyncCursor(int x,int y) {if(AsyncWorldEnabled()) mailbox_.SetCursor(x,y);}
    // The historical thread snapshots complete immutable pixels; it never
    // calls wgpu or waits for the swap chain in this normal world path.
    bool TrySubmitWorld(HWND hwnd,LPDIRECTDRAWSURFACE surface,
                        const t5c::render::StaticSpriteBatch& sprites,bool cursor,int x,int y) {
        if(!AsyncWorldEnabled() || !InterlockedCompareExchange(&active_,0,0)) return false;
        RECT rect={};
        if(!hwnd || IsIconic(hwnd) || !GetClientRect(hwnd,&rect) || rect.right<=0 || rect.bottom<=0) {
            SuspendAsyncWorld();return true;
        }
        try {
            auto ticket=mailbox_.Acquire();
            if(!ticket.frame) return false;
            auto& f=*ticket.frame;
            if(!CopySurface(surface,f.frame) || sprites.Size()>f.overlays.size()) return false;
            f.outputW=static_cast<unsigned>(rect.right);f.outputH=static_cast<unsigned>(rect.bottom);
            f.overlayCount=sprites.Size();f.cursor=cursor && f.overlayCount!=0;f.cursorX=x;f.cursorY=y;
            for(size_t i=0;i<f.overlayCount;++i) {
                const auto& sprite=sprites.At(i);auto& o=f.overlays[i];
                if(!CopySurface(sprite.Surface(),o.legacy,sprite.Width(),sprite.Height())) return false;
                o.geometry=sprite.Geometry();o.keyed=sprite.Keyed();o.interfaceSprite=sprite.InterfaceSprite();
                const auto key=sprite.Key();o.low=key.dwColorSpaceLowValue;o.high=key.dwColorSpaceHighValue;
                o.rgba.clear();const auto& png=sprite.Native();
                if(png.pixels && png.width && png.height && png.width<=512 && png.height<=512 &&
                    png.len==static_cast<size_t>(png.width)*png.height*4) {
                    o.rgba.assign(png.pixels,png.pixels+png.len);o.rgbaW=png.width;o.rgbaH=png.height;
                    o.nativeGeometry=sprite.NativeGeometry();
                }
            }
            // Transfer large vectors rather than clone them. The recycled
            // packet's allocations become the next legacy capture buffers.
            auto& world=t5c::render::ResidentFrame();
            if(world.ready) {
                std::swap(f.world,world);
                f.world.sprites.commonShadows.ReturnScratchTo(world.sprites.commonShadows);
                world.ready=false;
            } else f.world.ready=false;
            f.motion=t5c::render::WorldMotion();f.submittedUs=ClockUs();
            if(!AsyncWorldEnabled()) return false;
            return mailbox_.Publish(std::move(ticket),x,y);
        } catch(...) {return false;}
    }

    bool TryPresent(HWND hwnd, LPDIRECTDRAWSURFACE surface,
                    const t5c::render::StaticSpriteBatch* sprites = nullptr,bool retainCursor=false,int cursorX=0,int cursorY=0) {
        SuspendAsyncWorld(); // synchronous screen/capture is a generation barrier
        if (!InterlockedCompareExchange(&active_, 0, 0)) return false;
        Guard guard(lock_);
        refreshReady_=false;
        if (!presenter_ || hwnd != hwnd_) return false;
        if (sprites && (!spriteEnabled_ || !sprites->Size() ||
            (!queueSprite_ && (!uploadSprite_ || sprites->Size() != 1)))) return false;
        RECT rect = {};
        if (IsIconic(hwnd) || !GetClientRect(hwnd, &rect) || rect.right <= 0 || rect.bottom <= 0)
            return true; // do not present into a minimized/zero-sized surface

        DDPIXELFORMAT format = {};
        format.dwSize = sizeof(format);
        if (!surface || surface->GetPixelFormat(&format) != DD_OK ||
            !(format.dwFlags & DDPF_RGB) || (format.dwRGBBitCount != 16 && format.dwRGBBitCount != 32)) {
            Disable("falling back to native GDI: unsupported frame format");
            return false;
        }
        DDSURFACEDESC desc = {};
        desc.dwSize = sizeof(desc);
        if (surface->Lock(NULL, &desc, DDLOCK_WAIT | DDLOCK_READONLY, NULL) != DD_OK) {
            Disable("falling back to native GDI: cannot read completed frame");
            return false;
        }
        bool uploaded = false;
        // Restrict geometry and calculate only the accessible visible rows.
        // Rust copies the pixels before returning, while the lock is held.
        const unsigned bytesPerPixel = format.dwRGBBitCount / 8;
        if (desc.lpSurface && desc.dwWidth > 0 && desc.dwHeight > 0 &&
            desc.dwWidth <= 8192 && desc.dwHeight <= 8192 && desc.lPitch > 0 &&
            static_cast<unsigned>(desc.lPitch) >= desc.dwWidth * bytesPerPixel) {
            const unsigned __int64 needed = static_cast<unsigned __int64>(desc.dwHeight - 1) *
                static_cast<unsigned>(desc.lPitch) + desc.dwWidth * bytesPerPixel;
            if (needed <= static_cast<size_t>(-1) / 2) {
                uploaded = upload_(presenter_, static_cast<const unsigned char*>(desc.lpSurface),
                    static_cast<size_t>(needed), desc.dwWidth, desc.dwHeight, static_cast<size_t>(desc.lPitch),
                    format.dwRGBBitCount, format.dwRBitMask, format.dwGBitMask, format.dwBBitMask) != 0;
            }
        }
        // Never hold the surface lock during swap-chain acquisition/present.
        HRESULT unlockResult = surface->Unlock(desc.lpSurface);
        if (!uploaded || unlockResult != DD_OK) {
            Disable("falling back to native GDI: upload or presentation failed");
            return false;
        }
        auto& world=t5c::render::ResidentFrame();
        if (!StageResident(world,desc.dwWidth,desc.dwHeight,t5c::render::WorldMotion(),retainCursor)) return false;
        for (std::size_t i = 0; sprites && i < sprites->Size(); ++i) {
            const auto* sprite = &sprites->At(i);
            const auto& png = sprite->Native();
            if (nativeSpriteEnabled_ && png.pixels) {
                const auto& g = sprite->NativeGeometry();
                if (queueRgba_(presenter_,png.pixels,png.len,png.width,png.height,
                    static_cast<size_t>(png.width)*4,g.originX,g.originY,g.destination.left,g.destination.top,
                    g.destination.right,g.destination.bottom,0u)) continue;
                // Rust rejected the staged tail, so retry this frame via exact
                // historical cursor replay and disable only the PNG path.
                nativeSpriteEnabled_ = false;
                Log("native RGBA8 sprite staging failed; replaying historical cursor, PNG disabled");
                return false;
            }
            // Stage each sprite after the base upload, using the logical
            // width (the historical RGB565 source may have padded columns).
            DDSURFACEDESC sd = {};
            sd.dwSize = sizeof(sd);
            auto* src = sprite->Surface();
            if (src->Lock(NULL, &sd, DDLOCK_WAIT | DDLOCK_READONLY, NULL) != DD_OK) {
                spriteEnabled_ = false;
                Log("static sprite source unavailable; replaying CPU layer");
                return false;
            }
            bool staged = false;
            const auto& g = sprite->Geometry();
            const auto key = sprite->Key();
            if (sd.lpSurface && sd.lPitch > 0 && sd.dwWidth >= sprite->Width() && sd.dwHeight >= sprite->Height() &&
                static_cast<unsigned>(sd.lPitch) >= sprite->Width() * 2) {
                const unsigned __int64 needed = static_cast<unsigned __int64>(sprite->Height()-1) *
                    static_cast<unsigned>(sd.lPitch) + sprite->Width()*2;
                if (needed <= static_cast<size_t>(-1)/2) {
                    const auto* bytes = static_cast<const unsigned char*>(sd.lpSurface);
                    const auto len = static_cast<size_t>(needed);
                    const auto pitch = static_cast<size_t>(sd.lPitch);
                    if (queueSprite_) {
                        staged = queueSprite_(presenter_, bytes, len, sprite->Width(), sprite->Height(), pitch,
                            g.originX, g.originY, g.destination.left, g.destination.top,
                            g.destination.right, g.destination.bottom, sprite->Keyed() ? 1u : 0u,
                            key.dwColorSpaceLowValue, key.dwColorSpaceHighValue, sprite->InterfaceSprite() ? 1u : 0u) != 0;
                    } else {
                        staged = uploadSprite_(presenter_, bytes, len, sprite->Width(), sprite->Height(), pitch,
                            g.originX, g.originY, g.destination.left, g.destination.top,
                            g.destination.right, g.destination.bottom, sprite->Keyed() ? 1u : 0u,
                            key.dwColorSpaceLowValue, key.dwColorSpaceHighValue) != 0;
                    }
                }
            }
            if (src->Unlock(sd.lpSurface) != DD_OK || !staged) {
                spriteEnabled_ = false;
                Log("static sprite upload failed; replaying CPU layer");
                return false;
            }
        }
        if (debugOverlay_.Active()) {
            if (!debugOverlay_.Update(desc.dwWidth,desc.dwHeight,
                [&](const unsigned char* pixels,size_t len,unsigned w,unsigned h) {
                    return debugBitmap_(presenter_,pixels,len,w,h)!=0;
                })) {
                debugOverlay_.Stop();
                Log("debug bitmap rejected; overlay disabled, gameplay unchanged");
            }
        }
        const auto before=presentedCount_?presentedCount_(presenter_):0;
        auto& screenshot=t5c::render::FrameScreenshot();
        int presentResult=0;
        if (!screenshot.directory.empty() && !screenshot.saved && presentCapture_) {
            presentResult=presentCapture_(presenter_,static_cast<unsigned>(rect.right),static_cast<unsigned>(rect.bottom),
                screenshot.directory.data(),screenshot.directory.size());
            screenshot.saved=presentResult==2;
        } else presentResult=present_(presenter_, static_cast<unsigned>(rect.right), static_cast<unsigned>(rect.bottom));
        if (!presentResult) {
            Disable("falling back to native GDI: presentation failed");
            return false;
        }
        if (debugOverlay_.Active())
            debugOverlay_.Presented(static_cast<std::uint32_t>(presentedCount_(presenter_)));
        if (retainCursor && !world.Zoomed() && refresh_ && presentedCount_ && presentedCount_(presenter_)!=before) {
            refreshReady_=true;cursorX_=cursorX;cursorY_=cursorY;
            refreshW_=static_cast<unsigned>(rect.right);refreshH_=static_cast<unsigned>(rect.bottom);
        }
        t5c::diagnostics::FramePresented();
        return true;
    }

    bool CanRefresh() {
        Guard guard(lock_);
        return refreshReady_ && InterlockedCompareExchange(&active_,0,0)!=0;
    }
    bool TryRefresh(HWND hwnd,int cursorX,int cursorY) {
        if (!InterlockedCompareExchange(&active_,0,0)) return false;
        struct TryGuard {
            CRITICAL_SECTION& cs;bool acquired;
            explicit TryGuard(CRITICAL_SECTION& c):cs(c),acquired(TryEnterCriticalSection(&c)!=FALSE) {}
            ~TryGuard() {if (acquired) LeaveCriticalSection(&cs);}
        } guard(lock_);
        if (!guard.acquired) return false;
        if (!refreshReady_ || !presenter_ || !refresh_ || hwnd!=hwnd_) return false;
        RECT rect={};
        if (IsIconic(hwnd) || !GetClientRect(hwnd,&rect) ||
            rect.right<=0 || rect.bottom<=0 || static_cast<unsigned>(rect.right)!=refreshW_ ||
            static_cast<unsigned>(rect.bottom)!=refreshH_) {refreshReady_=false;return false;}
        if (!refresh_(presenter_,refreshW_,refreshH_,cursorX-cursorX_,cursorY-cursorY_)) {
            // Retry only after a complete new world frame, never use a stale
            // cursor/scene after a skipped or rejected swap-chain acquisition.
            refreshReady_=false;return false;
        }
        cursorX_=cursorX;cursorY_=cursorY;
        t5c::debug::CountExtraPresent();
        if (debugOverlay_.Active())
            debugOverlay_.Presented(static_cast<std::uint32_t>(presentedCount_(presenter_)));
        if (!refreshLogged_) {
            refreshLogged_=true;
            Log("first independent GPU refresh presented; retained lighting and sprite textures, fresh cursor placement, no legacy world tick");
        }
        return true;
    }

    bool ProbeWorld(const unsigned char* before,const unsigned char* sprite,const unsigned char* after,
                    size_t len,unsigned w,unsigned h,bool keyed,unsigned low,unsigned high,void* result) {
        if (!InterlockedCompareExchange(&active_,0,0)) return false;
        Guard guard(lock_);
        if (!presenter_ || !worldProbe_ || worldProbeFailed_) return false;
        if (!worldProbe_(presenter_,before,sprite,after,len,w,h,keyed?1u:0u,low,high,result)) {
            worldProbeFailed_=true;
            Log("world offscreen probe disabled after failure; normal presenter remains active");
            return false;
        }
        return true;
    }

    bool ProbeWorldBatch(const unsigned char* before,const unsigned char* after,size_t frameLen,
                    const unsigned char* pixels,size_t pixelLen,const t5c::render::WorldProbeDraw* draws,
                    unsigned count,unsigned w,unsigned h,t5c::render::WorldProbeResult& result) {
        if (!InterlockedCompareExchange(&active_,0,0)) return false;
        Guard guard(lock_);
        if (!presenter_ || !worldBatchProbe_ || worldProbeFailed_) return false;
        if (!worldBatchProbe_(presenter_,before,after,frameLen,pixels,pixelLen,draws,count,w,h,&result)) {
            worldProbeFailed_=true;
            Log("world batch probe disabled after failure; normal presenter remains active");
            return false;
        }
        return true;
    }

    bool ProbeWorldMixed(const unsigned char* before,const unsigned char* after,size_t frameLen,
                    const unsigned char* pixels,size_t pixelLen,const t5c::render::WorldMixedProbeDraw* draws,
                    unsigned count,unsigned w,unsigned h,t5c::render::WorldProbeResult& result) {
        if (!InterlockedCompareExchange(&active_,0,0)) return false;
        Guard guard(lock_);
        if (!presenter_ || !worldMixedProbe_ || worldProbeFailed_) return false;
        if (!worldMixedProbe_(presenter_,before,after,frameLen,pixels,pixelLen,draws,count,w,h,&result)) {
            worldProbeFailed_=true;
            Log("world mixed probe disabled after failure; normal presenter remains active");
            return false;
        }
        return true;
    }

    // -1: bridge busy, 0: unavailable/failed, 1: GPU patch returned, 2: pending.
    int ComposeWorldNckPatch(const unsigned char* before,size_t frameLen,
        const unsigned char* mask,size_t maskLen,unsigned char* output,size_t outputLen,unsigned w,unsigned h) {
        if (!InterlockedCompareExchange(&active_,0,0)) return 0;
        struct TryGuard {
            CRITICAL_SECTION& cs;bool acquired;
            explicit TryGuard(CRITICAL_SECTION& c):cs(c),acquired(TryEnterCriticalSection(&c)!=FALSE) {}
            ~TryGuard() {if (acquired) LeaveCriticalSection(&cs);}
        } guard(lock_);
        if (!guard.acquired) return -1;
        if (!presenter_ || !worldNckPatch_ || worldNckPatchFailed_) return 0;
        const int result=worldNckPatch_(presenter_,before,frameLen,mask,maskLen,output,outputLen,w,h);
        if (result!=1 && result!=2) {
            worldNckPatchFailed_=true;
            Log("live NCK GPU patch disabled after failure; CPU rendering remains active");
            return 0;
        }
        return result;
    }

    void Stop() {
        StopWorker();
        Guard guard(lock_);
        refreshReady_=false;
        debugOverlay_.Stop();
        InterlockedExchange(&active_, 0);
        if (presenter_) {
            destroy_(presenter_);
            presenter_ = NULL;
        }
        // Window state belongs to the SDL owner thread, not the renderer
        // worker (the main pump hides/destroys the HWND during shutdown).
        hwnd_ = NULL;
    }
};
#endif
