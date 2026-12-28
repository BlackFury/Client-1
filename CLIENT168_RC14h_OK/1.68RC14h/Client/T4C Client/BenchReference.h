#ifndef T5C_BENCH_REFERENCE_H
#define T5C_BENCH_REFERENCE_H
// Optional, read-only capture of the exact Chairs 1 archive record and the
// actual marble-bench terrain draw path. No replacement artwork or GPU change.
#include "V2Sprite.h"
#include "RenderLaunch.h"
#include "V2PalManager.h"
#include <mutex>
#include <vector>
#include <set>
#include <string>
#include <cstring>
#include <utility>

extern "C" int __cdecl t5c_bench_reference_source(const unsigned char*,size_t,unsigned,
    const unsigned char*,size_t,const unsigned char*,unsigned,unsigned,unsigned,unsigned,int);
extern "C" int __cdecl t5c_bench_reference_runtime(const unsigned char*,size_t,unsigned,
    const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);

namespace t5c { namespace bench_reference {
inline bool Enabled() {
    static const bool enabled=t5c::render::EnvEquals("T5C_REFERENCE_BANCS","1");
    return enabled;
}
inline bool Target(const char* name) {return name && strcmp(name,"Chairs 1")==0;}
inline bool Geometry(unsigned w,unsigned h) {return w==84 && h==60;}
inline unsigned Hash(const BYTE* p) {
    unsigned v=2166136261u;if(!p)return 0;
    for(unsigned i=0;i<768;++i)v=(v^p[i])*16777619u;return v;
}
inline const char* Mode(unsigned mode) {return mode==COMP_DD?"RAW":mode==COMP_NCK?"NCK":mode==COMP_ZIP?"ZIP":"other";}
inline std::string Field(const char* s) {
    std::string out=s?s:""; for(auto& c:out) if(c=='\t'||c=='\r'||c=='\n')c=' ';
    if(out.size()>128) out.resize(128);return out;
}
inline const char* PaletteLabel(const BYTE* pal) {
    if(!pal)return "unavailable";auto* mgr=CV2PalManager::GetInstance();
    if(pal==mgr->m_plRefPal.lpSpritePal)return "reference/Bright1";
    for(unsigned i=0;mgr->m_pV2Palette && i<mgr->m_dwNbrPalette;++i)
        if(pal==reinterpret_cast<const BYTE*>(mgr->m_pV2Palette[i].lpSpritePal))return mgr->m_pV2Palette[i].lpszID;
    return "external-palette";
}
struct Session {
    std::string id,dir;
    ULONGLONG start=GetTickCount64();
    Session() {
        char token[65]={};DWORD n=GetEnvironmentVariableA("T5C_BENCH_SESSION",token,sizeof(token));
        if(!n || n>=sizeof(token))return;
        auto alpha=[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');};
        if(!alpha(token[0]))return;
        for(const char* p=token;*p;++p)if(!alpha(*p)&&*p!='-')return;
        if(!CreateDirectoryA("T5C-reference-bancs",nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return;
        std::string relative=std::string("T5C-reference-bancs/session-")+token;
        if(!CreateDirectoryA(relative.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)return;
        char absolute[1024]={};const DWORD count=GetFullPathNameA(relative.c_str(),sizeof(absolute),absolute,nullptr);
        if(!count||count>=sizeof(absolute))return;
        id=token;dir=absolute;
    }
};
inline Session& Current(){static Session s;return s;}
inline std::mutex& Mutex(){static std::mutex m;return m;}
inline unsigned long long Tick(){return GetTickCount64()-Current().start;}
inline bool Append(const std::string& path,const char* header,const std::string& row) {
    FILE* f=nullptr;
    if(path.empty()||fopen_s(&f,path.c_str(),"a+")!=0||!f)return false;
    bool ok=fseek(f,0,SEEK_END)==0;
    if(ok&&ftell(f)==0)ok=fprintf(f,"%s\n",header)>=0;
    if(ok)ok=fprintf(f,"%s\n",row.c_str())>=0;
    return fclose(f)==0&&ok;
}
inline std::string File(const char* name) {return Current().dir.empty()?std::string():Current().dir+"/"+name;}
inline void Startup() {
    if(!Enabled())return;
    std::lock_guard<std::mutex> lock(Mutex());const auto& s=Current();
    char build[65]={};GetEnvironmentVariableA("T5C_BENCH_BUILD",build,sizeof(build));
    char row[1536]={};sprintf_s(row,sizeof(row),"bancs-v1\t%lu\t%s\t%s\t%d\t%s",
        GetCurrentProcessId(),s.id.c_str(),Field(build).c_str(),t5c::render::EnvEquals("T5C_WORLD_HD_INVENTORY","1")?1:0,s.dir.c_str());
    Append(File("startup.tsv"),"protocol\tpid\tsession\tbuild\tinventory\toutput",row);
    t5c::render::TraceRenderLaunch("bancs-reference",row);
}
struct Variant {
    unsigned id=0,mode=0,w=0,h=0,stride=0,tr=0,key=0;
    std::vector<BYTE> palette,data;
};
struct Piece {
    std::string name,variant,surface,mode;
    unsigned generation=0,world=0,mirror=0,wrap=0,palette=0,tile=0,flags=0;
    LONG x=0,y=0;int mx=0,my=0;bool mapKnown=false;
    RECT dest={},source={};
};
struct State {
    bool exact=false,recordWritten=false,baseKnown=false,building=false,stable=false,viewValid=false;
    unsigned generation=0,world=0,shot=0;
    int baseX=0,baseY=0,centerX=0,centerY=0,viewW=0,viewH=0,tileW=0,tileH=0;
    RECT smoothSource={},screenDest={};
    unsigned cameraWorld=0;int cameraX=0,cameraY=0;
    std::vector<Variant> variants;
    std::set<std::string> resolution,runtime,placements;
    std::vector<Piece> current;
};
inline State& Data(){static State d;return d;}
inline bool Unique(std::set<std::string>& s,const std::string& key,size_t cap) {return s.size()<cap&&s.insert(key).second;}
inline bool& Resolved(){static thread_local bool r=false;return r;}
class ResolutionScope {
public:
    ResolutionScope(const char* requested,const char* actual,unsigned file,unsigned offset):old_(Resolved()) {
        Resolved()=false;
        if(!Enabled()||!Target(requested))return;
        Resolved()=actual&&strcmp(actual,requested)==0;
        std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();d.exact=d.exact||Resolved();
        char row[384]={};sprintf_s(row,sizeof(row),"%s\t%s\t%s\t%u\t%u",
            requested,Field(actual).c_str(),Resolved()?"exact":actual&&*actual?"name-mismatch":"missing",file,offset);
        if(Unique(d.resolution,row,32))Append(File("resolution.tsv"),"requested\tarchive_name\tstatus\tarchive_file_index\tarchive_offset",row);
    }
    ~ResolutionScope(){Resolved()=old_;}
private:bool old_;
};
inline bool WantsSource(const char* name){return Enabled()&&Target(name)&&Resolved();}
inline void Record(const BYTE* header,size_t headLen,const BYTE* payload,size_t len) {
    if(!Enabled()||!Resolved()||!header||headLen!=28||!payload||!len||len>1024*1024)return;
    std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();if(d.recordWritten||Current().dir.empty())return;
    FILE* f=nullptr;const auto path=File("Chairs-1-archive-record.bin");
    if(fopen_s(&f,path.c_str(),"wb")!=0||!f)return;
    const bool ok=fwrite(header,1,headLen,f)==headLen&&fwrite(payload,1,len,f)==len;
    d.recordWritten=fclose(f)==0&&ok;
    if(!d.recordWritten)DeleteFileA(path.c_str());
}
inline void Source(const char* name,const V2SPRITEINFO& s,const BYTE* bytes,size_t len,const BYTE* pal,unsigned mode,unsigned stride,bool exact) {
    if(!Enabled()||!Target(name)||!exact||Current().dir.empty())return;
    const auto& h=s.Header;std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();
    if(d.variants.size()>=32)return;
    const bool valid=Geometry(h.dwWidth,h.dwHeight)&&bytes&&len&&len<=1024*1024&&pal;
    unsigned id=static_cast<unsigned>(d.variants.size()+1);
    if(valid) {
        for(const auto& v:d.variants)
            if(v.mode==mode&&v.w==h.dwWidth&&v.h==h.dwHeight&&v.stride==stride&&v.tr==h.ushTransparency&&v.key==h.ushTransColor&&
                v.data.size()==len&&v.palette.size()==768&&!memcmp(v.data.data(),bytes,len)&&!memcmp(v.palette.data(),pal,768))return;
    } else {
        for(const auto& v:d.variants)if(v.mode==mode&&v.w==h.dwWidth&&v.h==h.dwHeight&&v.data.empty())return;
    }
    Variant v;v.id=id;v.mode=mode;v.w=h.dwWidth;v.h=h.dwHeight;v.stride=stride;v.tr=h.ushTransparency;v.key=h.ushTransColor;
    if(valid){v.palette.assign(pal,pal+768);v.data.assign(bytes,bytes+len);}
    d.variants.push_back(std::move(v));
    const int transparent=h.ushTransparency&&h.ushTransColor<=255?static_cast<int>(h.ushTransColor):-1;
    const bool ok=valid&&t5c_bench_reference_source(reinterpret_cast<const BYTE*>(Current().id.data()),Current().id.size(),id,
        bytes,len,pal,mode,h.dwWidth,h.dwHeight,stride,transparent)!=0;
    char row[896]={};sprintf_s(row,sizeof(row),"%u\t%s\t%u\t%u\t%s\t%u\t%d\t%d\t%d\t%d\t%u\t%u\t%s\t%08x\t%s\t%s",
        id,name,h.dwWidth,h.dwHeight,Mode(mode),stride,h.shOffX1,h.shOffY1,h.shOffX2,h.shOffY2,
        h.ushTransparency,h.ushTransColor,Field(PaletteLabel(pal)).c_str(),Hash(pal),ok?"OK":valid?"decode-or-write-failed":"invalid-data-or-geometry",
        mode==COMP_NCK?"separate-NCK-shadow-coverage":"baked-shadow-not-separable");
    Append(File("sources.tsv"),"source_id\tname\twidth\theight\tsource_mode\tstride\tshOffX1\tshOffY1\tshOffX2\tshOffY2\ttransparency\ttransparent_index\tpalette\tpalette_fnv\tstatus\tshadow_limit",row);
}
inline void Source(const char* n,const V2SPRITEINFO& s,const BYTE* b,size_t l,const BYTE* p,unsigned m,unsigned stride) {
    Source(n,s,b,l,p,m,stride,Resolved());
}
inline void Loaded(const char* wanted,const CV2Sprite& sprite) {
    if(!Enabled()||!Target(wanted)||Current().dir.empty())return;
    auto* info=sprite.m_lpV2SpriteInfo;const bool match=Target(sprite.m_strName.c_str());
    bool exact=false;{std::lock_guard<std::mutex> lock(Mutex());exact=Data().exact;}
    if(exact&&match&&info&&info->Header.dwCompType==COMP_NCK)
        Source(wanted,*info,info->Data.lpbChunck,info->Header.dwDataUnpack,sprite.m_pRefDataPal,COMP_NCK,0,true);
    const auto hash=Hash(sprite.m_pRefDataPal);
    std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();
    const unsigned w=info?info->Header.dwWidth:0,h=info?info->Header.dwHeight:0,mode=info?info->Header.dwCompType:0,tr=info?info->Header.ushTransparency:0;
    char sig[256]={};sprintf_s(sig,sizeof(sig),"%s:%u:%u:%u:%08x",sprite.m_strName.c_str(),w,h,mode,hash);
    if(!Unique(d.runtime,sig,32))return;
    const unsigned id=static_cast<unsigned>(d.runtime.size());
    const char* status="missing-or-fallback";DDCOLORKEY key={};unsigned bits=0,red=0,green=0,blue=0;
    if(exact&&match&&info&&Geometry(w,h)) {
        if(mode==COMP_NCK) status="NCK-source-coverage-and-shadow";
        else if(mode!=COMP_DD||!info->Data.lpDDSurface||tr>3)status="unsupported-runtime-coverage";
        else {
            auto* surface=info->Data.lpDDSurface;
            if(tr&&FAILED(surface->GetColorKey(DDCKEY_SRCBLT,&key)))status="key-unavailable";
            else {
                DDSURFACEDESC sd={};sd.dwSize=sizeof(sd);
                if(FAILED(surface->Lock(NULL,&sd,DDLOCK_WAIT|DDLOCK_SURFACEMEMORYPTR,NULL)))status="lock-failed";
                else {
                    bits=sd.ddpfPixelFormat.dwRGBBitCount;red=sd.ddpfPixelFormat.dwRBitMask;green=sd.ddpfPixelFormat.dwGBitMask;blue=sd.ddpfPixelFormat.dwBBitMask;
                    status="not-RGB565-or-write-failed";
                    if(sd.lpSurface&&sd.lPitch>=static_cast<LONG>(w*2)&&sd.lPitch<=8192&&sd.dwWidth>=w&&sd.dwHeight>=h&&bits==16&&red==0xf800&&green==0x07e0&&blue==0x001f)
                        if(t5c_bench_reference_runtime(reinterpret_cast<const BYTE*>(Current().id.data()),Current().id.size(),id,
                            static_cast<const BYTE*>(sd.lpSurface),(h-1)*static_cast<size_t>(sd.lPitch)+w*2,w,h,sd.lPitch,tr?1u:0u,key.dwColorSpaceLowValue,key.dwColorSpaceHighValue))status="OK";
                    surface->Unlock(sd.lpSurface);
                }
            }
        }
    }
    char row[640]={};sprintf_s(row,sizeof(row),"%u\t%s\t%s\t%u\t%u\t%d\t%d\t%d\t%d\t%u\t%08x\t%08x\t%08x\t%u\t%08x\t%08x\t%08x\t%s",
        id,Field(sprite.m_strName.c_str()).c_str(),Mode(mode),w,h,info?info->Header.shOffX1:0,info?info->Header.shOffY1:0,
        info?info->Header.shOffX2:0,info?info->Header.shOffY2:0,tr,hash,key.dwColorSpaceLowValue,key.dwColorSpaceHighValue,bits,red,green,blue,status);
    Append(File("runtime.tsv"),"runtime_id\tname\tmemory_mode\twidth\theight\tshOffX1\tshOffY1\tshOffX2\tshOffY2\ttransparency\truntime_palette_fnv\tkey_low\tkey_high\tbits\tred_mask\tgreen_mask\tblue_mask\tstatus",row);
}
inline void Base(int world,int x,int y) {
    if(!Enabled())return;std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();
    d.baseKnown=x>=0&&y>=0;d.baseX=x;d.baseY=y;d.world=world;d.stable=false;d.viewValid=false;
}
inline void BeginMap(int world,int localX,int localY,int vw,int vh,int tw,int th) {
    if(!Enabled())return;std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();
    ++d.generation;d.building=true;d.stable=false;d.viewValid=false;d.current.clear();d.world=world;
    d.centerX=d.baseX+localX;d.centerY=d.baseY+localY;d.viewW=vw;d.viewH=vh;d.tileW=tw;d.tileH=th;
}
inline void FinishMap(HRESULT result,const RECT& src,const RECT& dest) {
    if(!Enabled())return;std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();
    d.building=false;d.stable=result==DD_OK&&src.left==dest.left&&src.top==dest.top&&src.right==dest.right&&src.bottom==dest.bottom;
}
inline void Scroll() {
    if(!Enabled())return;std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();d.stable=false;d.building=false;d.viewValid=false;
}
inline void View(HRESULT result,const RECT& src,const RECT& dest,unsigned world,int x,int y) {
    if(!Enabled())return;std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();
    d.smoothSource=src;d.screenDest=dest;d.cameraWorld=world;d.cameraX=x;d.cameraY=y;
    d.viewValid=d.stable&&result==DD_OK&&world==d.world&&
        src.right-src.left==dest.right-dest.left&&src.bottom-src.top==dest.bottom-dest.top;
}
inline bool Nonempty(const RECT& r){return r.left<r.right&&r.top<r.bottom;}
inline RECT Intersect(const RECT& a,const RECT& b) {
    RECT r={a.left>b.left?a.left:b.left,a.top>b.top?a.top:b.top,a.right<b.right?a.right:b.right,a.bottom<b.bottom?a.bottom:b.bottom};return r;
}
struct TileContext{bool active=false;Piece p;};
inline TileContext& Active(){static thread_local TileContext c;return c;}
class TileScope {
public:
    TileScope(const CV2Sprite& s,const char* variant,unsigned tile,const char* surface,int x,int y,bool mirror,bool wrap,bool chk)
        :old_(Active()) {
        if(!Enabled()||!Target(s.m_strName.c_str())||!s.m_lpV2SpriteInfo)return;
        auto& c=Active();c.active=true;c.p={};auto& p=c.p;
        p.name=s.m_strName;p.variant=variant;p.surface=surface;p.mode=Mode(s.m_lpV2SpriteInfo->Header.dwCompType);
        p.mirror=mirror;p.wrap=wrap;p.palette=Hash(s.m_pRefDataPal);p.tile=tile;p.x=x;p.y=y;
        std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();p.generation=d.generation;p.world=d.world;
        const int ax=x+(mirror?0:1),ay=y+(mirror?0:13);
        p.mapKnown=d.building&&d.baseKnown&&!chk&&p.surface=="lpFractalSurface"&&d.tileW>0&&d.tileH>0&&ax%d.tileW==0&&ay%d.tileH==0;
        if(p.mapKnown){p.mx=d.centerX-1-(d.viewW>>1)+ax/d.tileW;p.my=d.centerY-2-(d.viewH>>1)+ay/d.tileH;}
    }
    ~TileScope(){Active()=std::move(old_);}
private:TileContext old_;
};
inline const char* PlacementHeader() {
    return "generation\tworld\tmap_x\tmap_y\tname\tvariant\ttile_code\tmode\tpalette_fnv\tsurface\tanchor_x\tanchor_y\tmirror\twrap\tflags\tdest_l\tdest_t\tdest_r\tdest_b\tcrop_l\tcrop_t\tcrop_r\tcrop_b";
}
inline std::string PlacementRow(const Piece& p) {
    char row[768]={};char mx[32]={},my[32]={};if(p.mapKnown){sprintf_s(mx,sizeof(mx),"%d",p.mx);sprintf_s(my,sizeof(my),"%d",p.my);}
    sprintf_s(row,sizeof(row),"%u\t%u\t%s\t%s\t%s\t%s\t%u\t%s\t%08x\t%s\t%ld\t%ld\t%u\t%u\t%u\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld",
      p.generation,p.world,mx,my,p.name.c_str(),p.variant.c_str(),p.tile,p.mode.c_str(),p.palette,p.surface.c_str(),p.x,p.y,p.mirror,p.wrap,p.flags,
      p.dest.left,p.dest.top,p.dest.right,p.dest.bottom,p.source.left,p.source.top,p.source.right,p.source.bottom);return row;
}
// Actual legacy clip/wrap rectangles in draw order, not a reconstruction
// from a screenshot or from the sprite's nominal dimensions.
inline void Placement(const std::string& name,const RECT& dest,const RECT& src,unsigned flags) {
    if(!Enabled()||!Active().active||!Target(name.c_str())||!Nonempty(dest)||!Nonempty(src)||(flags&FX_NODRAW))return;
    auto p=Active().p;p.dest=dest;p.source=src;p.flags=flags;
    std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();const auto row=PlacementRow(p);
    if(!Unique(d.placements,row,4096))return;
    Append(File("terrain-placements.tsv"),PlacementHeader(),row);
    if(d.building&&p.generation==d.generation&&p.surface=="lpFractalSurface"&&d.current.size()<256)d.current.push_back(std::move(p));
}
// On screenshot take a snapshot of the exact full-rebuild terrain projection.
// Incremental scroll deliberately invalidates it: resize while stationary to
// rebuild instead of treating old circular-buffer locations as visible.
inline std::string Capture(int logicalW,int logicalH,int windowW,int windowH,int zoom) {
    if(!Enabled()||Current().dir.empty())return {};
    std::lock_guard<std::mutex> lock(Mutex());auto& d=Data();
    char id[32]={};sprintf_s(id,sizeof(id),"capture-%03u",++d.shot);
    const auto dir=File(id);if(!CreateDirectoryA(dir.c_str(),nullptr))return {};
    char row[384]={};sprintf_s(row,sizeof(row),"%u\t%u\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%u\t%ld\t%ld\t%ld\t%ld",
        d.generation,d.cameraWorld,d.cameraX,d.cameraY,logicalW,logicalH,windowW,windowH,zoom,d.viewValid?1u:0u,
        d.smoothSource.left,d.smoothSource.top,d.smoothSource.right,d.smoothSource.bottom);
    Append(dir+"/view.tsv","generation\tworld\tcamera_x\tcamera_y\tlogical_w\tlogical_h\twindow_w\twindow_h\tzoom\tstable_projection\tsmooth_l\tsmooth_t\tsmooth_r\tsmooth_b",row);
    if(d.viewValid&&zoom==0)for(const auto& p:d.current) {
        RECT r=Intersect(p.dest,d.smoothSource);if(!Nonempty(r))continue;
        r.left+=d.screenDest.left-d.smoothSource.left;r.right+=d.screenDest.left-d.smoothSource.left;
        r.top+=d.screenDest.top-d.smoothSource.top;r.bottom+=d.screenDest.top-d.smoothSource.top;
        char visible[160]={};sprintf_s(visible,sizeof(visible),"\t%ld\t%ld\t%ld\t%ld",r.left,r.top,r.right,r.bottom);
        Append(dir+"/visible.tsv",(std::string(PlacementHeader())+"\tview_l\tview_t\tview_r\tview_b").c_str(),PlacementRow(p)+visible);
    }
    return dir;
}
}}
#endif
