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
        const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,const unsigned char*,size_t,
        const t5c::render::ResidentSpriteDraw*,unsigned,const unsigned char*,size_t,unsigned);
    typedef int (__cdecl *CommonShadowsFn)(void*,const unsigned char*,size_t);
    typedef int (__cdecl *WorldHdFn)(void*,unsigned,const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);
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
    CommonShadowsFn commonShadows_=nullptr;
    unsigned long long commonShadowFrames_=0;
    bool residentWorldFailed_=false;
    unsigned long long residentStaged_=0,residentSpritesStaged_=0,layerActorTotal_=0,layerShadowTotal_=0;
    bool residentSpritesMissingLogged_=false;
    HWND hwnd_;
    bool borderless_;
    LONG_PTR oldStyle_;
    RECT oldRect_;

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
        residentSprites_ = reinterpret_cast<ResidentSpritesFn>(GetProcAddress(dll_, "t5c_wgpu_resident_world_mixed"));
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
        refreshReady_=false;
        debugOverlay_.Stop();
        Log(reason);
        InterlockedExchange(&active_, 0);
        if (presenter_) {
            destroy_(presenter_);
            presenter_ = NULL;
        }
    }

    void TryBorderless(HWND hwnd, int srcWidth, int srcHeight, bool requested) {
        if (!requested) return;
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info = {};
        info.cbSize = sizeof(info);
        if (!monitor || !GetMonitorInfoW(monitor, &info)) {
            Log("borderless skipped: monitor unavailable");
            return;
        }
        RECT r = info.rcMonitor;
        int w = r.right - r.left, h = r.bottom - r.top;
        // The current mouse mapping uses the whole client area. Only cover a
        // monitor with a matching aspect ratio until native layout/input is ported.
        if (!t5c::render::SameAspect(srcWidth, srcHeight, w, h)) {
            char message[128] = {};
            sprintf_s(message, sizeof(message), "borderless skipped: logical frame %dx%d and monitor %dx%d have different aspect ratios",
                srcWidth, srcHeight, w, h);
            Log(message);
            return;
        }
        char message[128] = {};
        sprintf_s(message, sizeof(message), "entering borderless %dx%d at (%ld,%ld), logical frame %dx%d",
            w, h, r.left, r.top, srcWidth, srcHeight);
        Log(message);
        if (!GetWindowRect(hwnd, &oldRect_)) return;
        oldStyle_ = GetWindowLongPtrW(hwnd, GWL_STYLE);
        LONG_PTR style = (oldStyle_ & ~(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MINIMIZEBOX)) | WS_POPUP;
        SetLastError(0);
        if (!SetWindowLongPtrW(hwnd, GWL_STYLE, style) && GetLastError()) {
            Log("borderless skipped: window style change failed");
            return;
        }
        if (!SetWindowPos(hwnd, HWND_TOP, r.left, r.top, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW)) {
            SetWindowLongPtrW(hwnd, GWL_STYLE, oldStyle_);
            SetWindowPos(hwnd, NULL, oldRect_.left, oldRect_.top,
                oldRect_.right - oldRect_.left, oldRect_.bottom - oldRect_.top,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            Log("borderless skipped: window resize failed");
            return;
        }
        borderless_ = true;
        Log("borderless monitor coverage enabled; legacy logical frame is scaled by GPU");
    }

public:
    WgpuBridge() : active_(0), dll_(NULL), presenter_(NULL), create_(NULL), upload_(NULL),
        present_(NULL), uploadSprite_(NULL), queueSprite_(NULL), queueRgba_(NULL), nativeSpriteEnabled_(false), spriteEnabled_(true), destroy_(NULL), worldProbe_(NULL), worldBatchProbe_(NULL), worldProbeFailed_(false), hwnd_(NULL), borderless_(false), oldStyle_(0) {
        InitializeCriticalSection(&lock_);
    }

    ~WgpuBridge() {
        // Normal shutdown uses Stop() before the native surfaces and the HWND are released.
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
        TryBorderless(hwnd, srcWidth, srcHeight, options.borderless);
        host.DrainEvents(); // observe any initial borderless resize before the game loop
        InterlockedExchange(&active_, 1);
        t5c::diagnostics::StartWatchdog(hwnd);
    }

    bool TryPresent(HWND hwnd, LPDIRECTDRAWSURFACE surface,
                    const t5c::render::StaticSpriteBatch* sprites = nullptr,bool retainCursor=false,int cursorX=0,int cursorY=0) {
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
        // A stage is single-use and follows the exact CPU frame upload.
        // Old DLLs or unsupported zoom/geometry retain the complete CPU base.
        auto& world=t5c::render::ResidentFrame();
        if (world.ready) {
            world.ready=false;
            if (residentWorld_ && !residentWorldFailed_ &&
                world.width==desc.dwWidth && world.height==desc.dwHeight && (!world.Zoomed() || worldCrop_)) {
                const auto& nck=world.sprites;
                // The pre-light upload contains holes only for validated owned
                // pixels. Never send that source to an old/non-sprite ABI.
                if (nck.owned && !residentSprites_) {
                    if (!residentSpritesMissingLogged_) {
                        residentSpritesMissingLogged_=true;
                        Log("resident mixed export missing; full CPU frame preserved");
                    }
                } else {
                    const bool staged=nck.owned ?
                        residentSprites_(presenter_,world.source.data(),world.source.size(),world.light.data(),world.light.size(),
                            world.reference.data(),world.reference.size(),world.width,world.height,world.mode,world.mask,world.shift,
                            nck.owners.data(),nck.owners.size(),nck.draws.data(),static_cast<unsigned>(nck.draws.size()),
                            nck.pixels.data(),nck.pixels.size(),nck.owned)!=0 :
                        residentWorld_(presenter_,world.source.data(),world.source.size(),world.light.data(),world.light.size(),
                            world.reference.data(),world.reference.size(),world.width,world.height,world.mode,world.mask,world.shift)!=0;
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
                        if(commonShadows_ && shadow.visible && !shadow.packed.empty() &&
                            commonShadows_(presenter_,shadow.packed.data(),shadow.packed.size())) {
                            ++commonShadowFrames_;
                            if(commonShadowFrames_==1 || commonShadowFrames_%150==0) {
                                char msg[256]={};sprintf_s(msg,sizeof(msg),"common-shadows: frames=%llu visible=%u soft_samples=%u nck_pixels=%u overlaps=%u rejected=%u; max opacity, single GPU composition",
                                    commonShadowFrames_,shadow.visible,shadow.softPixels,shadow.nckPixels,shadow.overlaps,shadow.conflicts);Log(msg);
                            }
                        }
                        if (nck.owned && worldHd_ && (t5c::render::EnvEquals("T5C_WORLD_HD","1") ||
                            t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1"))) {
                            unsigned accepted=0;
                            for(unsigned i=0;i<nck.draws.size();++i) {
                                const auto& a=nck.drawAssets[i]; if(a.name.empty()) continue;
                                const T5CWorldRgbaLease asset(reinterpret_cast<const unsigned char*>(a.name.data()),a.name.size(),a.width,a.height);
                                const auto& v=asset.view;
                                const bool found=static_cast<bool>(asset);
                                const bool uploaded=found && worldHd_(presenter_,i,v.pixels,v.len,v.width,v.height,v.scale,a.cropX,a.cropY,a.mirror,v.id)!=0;
                                if(uploaded) ++accepted;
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
                        const auto& motion=t5c::render::WorldMotion();
                        // Stage only complete, unzoomed resident world updates
                        // eligible for retained-cursor high-frequency presents.
                        if (retainCursor && !world.Zoomed() && !nck.hdEffects && !nck.hdOccluded && motion_ && motion.ready) {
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
        Guard guard(lock_);
        refreshReady_=false;
        debugOverlay_.Stop();
        InterlockedExchange(&active_, 0);
        if (presenter_) {
            destroy_(presenter_);
            presenter_ = NULL;
        }
        // Only change the Win32 window from its owner thread. Failure during
        // rendering leaves the same playable, windowed GDI fallback.
        if (borderless_ && IsWindow(hwnd_) && GetWindowThreadProcessId(hwnd_, NULL) == GetCurrentThreadId()) {
            SetWindowLongPtrW(hwnd_, GWL_STYLE, oldStyle_);
            SetWindowPos(hwnd_, NULL, oldRect_.left, oldRect_.top,
                oldRect_.right - oldRect_.left, oldRect_.bottom - oldRect_.top,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        borderless_ = false;
        hwnd_ = NULL;
    }
};
#endif
