#ifndef T5C_SPRITE_REFERENCE_DIAGNOSTIC_H
#define T5C_SPRITE_REFERENCE_DIAGNOSTIC_H
#include "V2Sprite.h"
#include "RenderLaunch.h"
#include "V2PalManager.h"
#include "ReferenceLogBudget.h"
#include <cstdio>
#include <cstring>

extern "C" int __cdecl t5c_reference_export_source(const unsigned char*,size_t,const unsigned char*,unsigned,unsigned,unsigned,unsigned,int);
extern "C" int __cdecl t5c_reference_export_runtime_mask(const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);

namespace t5c { namespace sprite_reference {
inline bool Enabled() {
    static const bool enabled=t5c::render::EnvEquals("T5C_REFERENCE_ROCKDOOR1","1");
    return enabled;
}
inline bool Door(const std::string& n,unsigned w,unsigned h) {return n=="RockDoor1" && w==40 && h==99;}
inline bool Bench(const std::string& n) {return n=="Chairs 1";}
inline const char* Stem() {return "s-526f636b446f6f7231-40x99";}
inline const char* Mode(unsigned mode) {return mode==COMP_DD?"RAW":mode==COMP_NCK?"NCK":mode==COMP_ZIP?"ZIP":"other";}
inline unsigned PaletteHash(const BYTE* p) {
    unsigned v=2166136261u;
    if(!p) return 0;
    for(unsigned i=0;i<768;++i) v=(v^p[i])*16777619u;
    return v;
}
// Throttle repeated identical trace lines, not distinct doors or bank positions.
inline void Trace(const char* line) {
    if(!Enabled()) return;
    unsigned hash=2166136261u;
    for(const char* p=line;*p;++p) hash=(hash^static_cast<unsigned char>(*p))*16777619u;
    struct Seen {unsigned hash=0;ULONGLONG time=0;};
    static thread_local Seen seen[128];
    auto& e=seen[hash%128];
    const auto now=GetTickCount64();
    if(e.time && e.hash==hash && now-e.time<1000) return;
    e.hash=hash;e.time=now;
    t5c::render::TraceRenderLaunch("sprite-reference",line);
}
inline const char* PaletteLabel(const BYTE* pal) {
    auto* mgr=CV2PalManager::GetInstance();
    if(!pal) return "unavailable";
    if(pal==mgr->m_plRefPal.lpSpritePal) return "reference/Bright1";
    for(unsigned i=0;mgr->m_pV2Palette && i<mgr->m_dwNbrPalette;++i)
        if(pal==reinterpret_cast<const BYTE*>(mgr->m_pV2Palette[i].lpSpritePal)) return mgr->m_pV2Palette[i].lpszID;
    return "external-palette";
}
// Called only while database owns the original decoded bytes and their palette.
inline void Source(const char* name,const V2SPRITEINFO& s,const BYTE* data,size_t len,const BYTE* pal,unsigned mode,unsigned stride) {
    if(!Enabled() || !name || strcmp(name,"RockDoor1")!=0) return;
    const auto& h=s.Header;
    if(h.dwWidth!=40 || h.dwHeight!=99) {
        char msg[128]={};sprintf_s(msg,sizeof(msg),"RockDoor1 source dimensions %ux%u: rejected, expected 40x99",h.dwWidth,h.dwHeight);Trace(msg);return;
    }
    static bool written=false; // database loader is serialized by csThreadLock
    if(written) return;
    const int transparent=h.ushTransparency && h.ushTransColor<=255?static_cast<int>(h.ushTransColor):-1;
    const int ok=t5c_reference_export_source(data,len,pal,mode,40,99,stride,transparent);
    char msg[512]={};
    sprintf_s(msg,sizeof(msg),"name=RockDoor1 stem=%s source_mode=%s dimensions=40x99 offsets=%d,%d,%d,%d transparency=%u transparent_index=%u palette=%.64s palette_fnv=%08x orientation=source export=%s",
        Stem(),Mode(mode),h.shOffX1,h.shOffY1,h.shOffX2,h.shOffY2,h.ushTransparency,h.ushTransColor,PaletteLabel(pal),PaletteHash(pal),ok?"OK":"FAILED");
    Trace(msg);
    if(ok) {
        FILE* f=nullptr;
        if(fopen_s(&f,"T5C-reference/RockDoor1-metadata.txt","w")==0 && f) {
            fprintf(f,"%s\nPalette: original 768 RGB bytes in companion .rgb file.\nSource coverage: binary color + NCK shadow run coverage; RGBA alpha excludes NCK shadow runs.\nRAW/ZIP source: color-index transparency; already baked shadows cannot be identified.\nRuntime coverage: separate RAW RGB565 color-key mask when available.\nDraw mirror, phase, clipped destination and camera: sprite-reference messages in T5C-render.log.\n",msg);
            fclose(f);written=true;
        } else Trace("RockDoor1 source exported but metadata write failed");
    }
}
inline void Loaded(const char* requested,const CV2Sprite& s) {
    if(!Enabled() || !requested || (strcmp(requested,"RockDoor1") && strcmp(requested,"Chairs 1"))) return;
    if(!s.m_lpV2SpriteInfo) {Trace("requested pilot sprite missing decoded header");return;}
    const auto& h=s.m_lpV2SpriteInfo->Header;
    char msg[320]={};sprintf_s(msg,sizeof(msg),"loaded requested=%s actual=%s runtime_mode=%s dimensions=%ux%u offsets=%d,%d,%d,%d palette_fnv=%08x",
        requested,s.m_strName.c_str(),Mode(h.dwCompType),h.dwWidth,h.dwHeight,h.shOffX1,h.shOffY1,h.shOffX2,h.shOffY2,PaletteHash(s.m_pRefDataPal));
    Trace(msg);
    if(!Door(s.m_strName,h.dwWidth,h.dwHeight) || h.dwCompType!=COMP_DD || h.ushTransparency>3) return;
    static bool written=false;
    if(written || !s.m_lpV2SpriteInfo->Data.lpDDSurface) return;
    auto* surface=s.m_lpV2SpriteInfo->Data.lpDDSurface;
    DDCOLORKEY k={};
    if(h.ushTransparency && FAILED(surface->GetColorKey(DDCKEY_SRCBLT,&k))) {
        Trace("RockDoor1 runtime coverage unavailable: no color key");return;
    }
    DDSURFACEDESC d={};d.dwSize=sizeof(d);
    if(FAILED(surface->Lock(NULL,&d,DDLOCK_WAIT|DDLOCK_SURFACEMEMORYPTR,NULL))) {
        Trace("RockDoor1 runtime coverage unavailable: surface lock failed");return;
    }
    int ok=0;
    if(d.lpSurface && d.lPitch>=80 && d.lPitch<=8192 && d.dwWidth>=40 && d.dwHeight>=99 &&
        d.ddpfPixelFormat.dwRGBBitCount==16 && d.ddpfPixelFormat.dwRBitMask==0xf800 &&
        d.ddpfPixelFormat.dwGBitMask==0x07e0 && d.ddpfPixelFormat.dwBBitMask==0x001f)
        ok=t5c_reference_export_runtime_mask(static_cast<const BYTE*>(d.lpSurface),98*static_cast<size_t>(d.lPitch)+80,40,99,
            static_cast<unsigned>(d.lPitch),h.ushTransparency?1u:0u,k.dwColorSpaceLowValue,k.dwColorSpaceHighValue);
    surface->Unlock(d.lpSurface);
    written=ok!=0;
    sprintf_s(msg,sizeof(msg),"RockDoor1 runtime RGB565 coverage=%s keyed=%u key=%08x..%08x",ok?"OK":"FAILED",h.ushTransparency?1u:0u,
        static_cast<unsigned>(k.dwColorSpaceLowValue),static_cast<unsigned>(k.dwColorSpaceHighValue));
    Trace(msg);
}
inline void Placement(const char* name,const char* surface,const char* pass,const RECT& dest,const RECT& src,bool mirror,
    unsigned world,int cx,int cy,unsigned w,unsigned h,unsigned flags) {
    if(!Enabled()) return;
    // At most eight distinct placement samples per five seconds. The
    // old per-hash slot was displaced by successive door positions.
    static thread_local t5c::reference_log::WindowBudget<8> samples;
    auto hash=t5c::reference_log::Text(2166136261u,surface);
    hash=t5c::reference_log::Text(hash,pass);
    for(const auto v:{static_cast<unsigned>(world),static_cast<unsigned>(cx),static_cast<unsigned>(cy),w,h,flags,mirror?1u:0u,
        static_cast<unsigned>(dest.left),static_cast<unsigned>(dest.top),static_cast<unsigned>(dest.right),static_cast<unsigned>(dest.bottom),
        static_cast<unsigned>(src.left),static_cast<unsigned>(src.top),static_cast<unsigned>(src.right),static_cast<unsigned>(src.bottom)})
        hash=t5c::reference_log::Mix(hash,v);
    if(!samples.Accept(GetTickCount64(),hash)) return;
    char msg[480]={};sprintf_s(msg,sizeof(msg),
        "placement name=%s target=%s pass=%s world=%u camera=(%d,%d) logical_view=%ux%u dest=[%ld,%ld,%ld,%ld] crop=[%ld,%ld,%ld,%ld] mirror=%u flags=%08x",
        name,surface,pass,world,cx,cy,w,h,dest.left,dest.top,dest.right,dest.bottom,src.left,src.top,src.right,src.bottom,mirror?1u:0u,flags);
    t5c::render::TraceRenderLaunch("sprite-reference",msg);
}
inline void BenchTile(const CV2Sprite& s,const char* target,int x,int y,bool mirror,bool wrap) {
    if(!Enabled()) return;
    // The eligibility result does not change just because the camera or
    // map-assembly origin moves. Log the first actual combination only.
    static thread_local t5c::reference_log::UniqueBudget<32> samples;
    auto hash=t5c::reference_log::Text(2166136261u,target);
    hash=t5c::reference_log::Text(hash,s.m_strName.c_str());
    hash=t5c::reference_log::Mix(hash,mirror?1u:0u);
    hash=t5c::reference_log::Mix(hash,wrap?1u:0u);
    if(s.m_lpV2SpriteInfo) {
        hash=t5c::reference_log::Mix(hash,s.m_lpV2SpriteInfo->Header.dwWidth);
        hash=t5c::reference_log::Mix(hash,s.m_lpV2SpriteInfo->Header.dwHeight);
    }
    if(!samples.Accept(hash)) return;
    char msg[360]={};sprintf_s(msg,sizeof(msg),
        "terrain-inventory requested=Chairs 1 actual=%s dimensions=%ux%u surface=%s pass=map-assembly anchor=(%d,%d) mirror=%u wrap=%u hd_eligible=%s",
        s.m_strName.c_str(),s.m_lpV2SpriteInfo?s.m_lpV2SpriteInfo->Header.dwWidth:0,s.m_lpV2SpriteInfo?s.m_lpV2SpriteInfo->Header.dwHeight:0,
        target,x,y,mirror?1u:0u,wrap?1u:0u,strcmp(target,"lpPreLightSurface")==0?"not-proven":"no:target-not-prelight");
    t5c::render::TraceRenderLaunch("sprite-reference",msg);
}
}}
#endif
