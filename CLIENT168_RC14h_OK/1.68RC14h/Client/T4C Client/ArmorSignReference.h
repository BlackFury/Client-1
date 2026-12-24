#ifndef T5C_ARMOR_SIGN_REFERENCE_H
#define T5C_ARMOR_SIGN_REFERENCE_H
#include "SpriteReferenceDiagnostic.h"
#include <mutex>
#include <set>
#include <string>
#include <cstring>
#include <utility>

extern "C" int __cdecl t5c_armor_reference_source(const unsigned char*,size_t,unsigned,
    const unsigned char*,size_t,const unsigned char*,unsigned,unsigned,unsigned,unsigned,int);
extern "C" int __cdecl t5c_armor_reference_runtime(const unsigned char*,size_t,unsigned,
    const unsigned char*,size_t,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);

namespace t5c { namespace armor_reference {
inline bool Enabled() {
    static const bool enabled=t5c::render::EnvEquals("T5C_REFERENCE_ARMORSHOPSIGN","1");
    return enabled;
}
inline int Index(const char* name) {
    constexpr char prefix[]="64kArmorShopSign-";
    const size_t n=sizeof(prefix)-1;
    return name && strlen(name)==n+1 && memcmp(name,prefix,n)==0 && name[n]>='a' && name[n]<='q' ? name[n]-'a' : -1;
}
inline unsigned Height(int i) {
    static const unsigned heights[]={51,50,48,47,47,47,48,50,53,53,53,52,51,50,50,50,51};
    return i>=0 && i<17?heights[i]:0;
}
inline bool Geometry(int i,unsigned w,unsigned h) {return Height(i) && w==60 && h==Height(i);}
inline std::string Name(int i) {return std::string("64kArmorShopSign-")+static_cast<char>('a'+i);}
inline std::string Stem(int i) {
    char text[96]={};
    sprintf_s(text,sizeof(text),"s-36346b41726d6f7253686f705369676e2d%02x-60x%u",static_cast<unsigned>('a'+i),Height(i));
    return text;
}
inline std::string SafeField(const char* field) {
    std::string s=field?field:"";
    for(auto& c:s) if(c=='\t' || c=='\r' || c=='\n') c=' ';
    if(s.size()>96) s.resize(96);
    return s;
}
struct Session {
    std::string id,dir;
    ULONGLONG start=GetTickCount64();
    Session() {
        char token[65]={};
        const DWORD n=GetEnvironmentVariableA("T5C_ARMOR_REFERENCE_SESSION",token,sizeof(token));
        if(!n) sprintf_s(token,sizeof(token),"%lu-%llu",GetCurrentProcessId(),static_cast<unsigned long long>(start));
        else if(n>=sizeof(token)) return;
        auto alpha=[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');};
        if(!alpha(token[0])) return;
        for(const char* p=token;*p;++p) if(!alpha(*p) && *p!='-') return;
        if(!CreateDirectoryA("T5C-reference-armurerie",nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return;
        std::string candidate=std::string("T5C-reference-armurerie/session-")+token;
        // The launcher intentionally pre-creates its random unique folder.
        // Manual diagnostics without a token must create a new directory.
        if(!CreateDirectoryA(candidate.c_str(),nullptr) && (!n || GetLastError()!=ERROR_ALREADY_EXISTS)) return;
        id=token;dir=std::move(candidate);
    }
};
inline Session& CurrentSession() {static Session session;return session;}
inline unsigned long long Tick() {return static_cast<unsigned long long>(GetTickCount64()-CurrentSession().start);}
inline std::mutex& Mutex() {static std::mutex mutex;return mutex;}
inline bool Append(const char* filename,const char* header,const char* line) {
    const auto& session=CurrentSession();
    if(session.dir.empty()) return false;
    const auto path=session.dir+"/"+filename;
    FILE* f=nullptr;
    if(fopen_s(&f,path.c_str(),"a+")!=0 || !f) return false;
    bool ok=fseek(f,0,SEEK_END)==0;
    if(ok && ftell(f)==0) ok=fprintf(f,"%s\n",header)>=0;
    if(ok) ok=fprintf(f,"%s\n",line)>=0;
    return fclose(f)==0 && ok;
}
struct State {
    unsigned sourceHash[17]={},runtimeHash[17]={};
    bool sourceWritten[17]={},runtimeWritten[17]={};
    std::set<std::string> resolution,sourceAttempts,runtimeAttempts,submissions,placements,captures;
};
inline State& Data() {static State state;return state;}
inline bool Unique(std::set<std::string>& set,const std::string& key,size_t limit) {
    return set.size()<limit && set.insert(key).second;
}
inline int& Resolved() {static thread_local int index=-1;return index;}
// Database lookup can be case-insensitive. Only an exact actual archive
// name is allowed to supply a reference. A Black Tile fallback is never an
// acceptable source, and we record the lookup even before a cache hit.
class ResolutionScope {
public:
    ResolutionScope(const char* wanted,const char* actual):old_(Resolved()) {
        Resolved()=-1;
        if(!Enabled()) return;
        const int i=Index(wanted);
        if(i<0) return;
        const bool exact=actual && strcmp(wanted,actual)==0;
        if(exact) Resolved()=i;
        char line[384]={};
        sprintf_s(line,sizeof(line),"%d\t%s\t%s\t%s",i,wanted,SafeField(actual).c_str(),exact?"exact":actual&&*actual?"name-mismatch":"missing");
        std::lock_guard<std::mutex> lock(Mutex());
        if(Unique(Data().resolution,line,64))
            Append("resolution.tsv","index\trequested\tarchive_name\tstatus",line);
    }
    ~ResolutionScope(){Resolved()=old_;}
    ResolutionScope(const ResolutionScope&)=delete;
    ResolutionScope& operator=(const ResolutionScope&)=delete;
private:int old_;
};
inline bool WantsSource(const char* name) {return Enabled() && Index(name)>=0 && Index(name)==Resolved();}
inline void Source(const char* name,const V2SPRITEINFO& s,const BYTE* data,size_t len,const BYTE* pal,unsigned mode,unsigned stride) {
    if(!WantsSource(name)) return;
    const int i=Index(name);const auto& h=s.Header;
    const unsigned hash=t5c::sprite_reference::PaletteHash(pal);
    std::lock_guard<std::mutex> lock(Mutex());
    auto& d=Data();const auto& session=CurrentSession();
    if(session.dir.empty()) return;
    char key[96]={};
    sprintf_s(key,sizeof(key),"%d:%u:%u:%u:%08x",i,h.dwWidth,h.dwHeight,mode,hash);
    if(!Unique(d.sourceAttempts,key,136)) return;
    const char* status="decode-or-write-failed";
    if(!Geometry(i,h.dwWidth,h.dwHeight)) status="dimension-mismatch";
    else if(d.sourceWritten[i]) status=d.sourceHash[i]==hash?"already-exported":"palette-variant-not-exported";
    else if(!pal) status="palette-unavailable";
    else {
        const int transparent=h.ushTransparency && h.ushTransColor<=255?static_cast<int>(h.ushTransColor):-1;
        const int ok=t5c_armor_reference_source(reinterpret_cast<const unsigned char*>(session.id.data()),session.id.size(),i,
            data,len,pal,mode,h.dwWidth,h.dwHeight,stride,transparent);
        if(ok) {status="OK";d.sourceWritten[i]=true;d.sourceHash[i]=hash;}
    }
    char line[768]={};
    sprintf_s(line,sizeof(line),"%d\t%s\t%s\t%u\t%u\t%s\t%d\t%d\t%d\t%d\t%u\t%u\t%s\t%08x\t%s\t%s",
        i,name,Stem(i).c_str(),h.dwWidth,h.dwHeight,t5c::sprite_reference::Mode(mode),
        h.shOffX1,h.shOffY1,h.shOffX2,h.shOffY2,h.ushTransparency,h.ushTransColor,
        SafeField(t5c::sprite_reference::PaletteLabel(pal)).c_str(),hash,status,
        d.sourceWritten[i] && d.sourceHash[i]==hash?(Stem(i)+"-source.png").c_str():"");
    Append("source.tsv","index\tname\tstem\twidth\theight\tsource_mode\toff_x1\toff_y1\toff_x2\toff_y2\ttransparency\ttransparent_index\tpalette\tpalette_fnv\tstatus\tfile",line);
}
inline void Loaded(const char* wanted,const CV2Sprite& sprite) {
    if(!Enabled()) return;
    const int i=Index(wanted);if(i<0) return;
    const auto* info=sprite.m_lpV2SpriteInfo;
    const unsigned hash=t5c::sprite_reference::PaletteHash(sprite.m_pRefDataPal);
    std::lock_guard<std::mutex> lock(Mutex());
    auto& d=Data();const auto& session=CurrentSession();
    if(session.dir.empty()) return;
    const bool match=sprite.m_strName==wanted;
    const unsigned w=info?info->Header.dwWidth:0,h=info?info->Header.dwHeight:0,mode=info?info->Header.dwCompType:0;
    const unsigned tr=info?info->Header.ushTransparency:0;
    char key[192]={};
    sprintf_s(key,sizeof(key),"%d:%s:%u:%u:%u:%08x",i,SafeField(sprite.m_strName.c_str()).c_str(),w,h,mode,hash);
    if(!Unique(d.runtimeAttempts,key,136)) return;
    const char* status="missing-or-fallback";
    if(match && info) {
        if(!Geometry(i,w,h)) status="dimension-mismatch";
        else if(mode!=COMP_DD) status="not-RAW-source-coverage-only";
        else if(tr>3) status="special-transparency";
        else if(d.runtimeWritten[i]) status=d.runtimeHash[i]==hash?"already-exported":"palette-variant-not-exported";
        else if(!d.sourceWritten[i]) status="source-not-verified";
        else if(!info->Data.lpDDSurface) status="surface-unavailable";
        else {
            auto* surface=info->Data.lpDDSurface;DDCOLORKEY k={};
            if(tr && FAILED(surface->GetColorKey(DDCKEY_SRCBLT,&k))) status="key-unavailable";
            else {
                DDSURFACEDESC sd={};sd.dwSize=sizeof(sd);
                if(FAILED(surface->Lock(NULL,&sd,DDLOCK_WAIT|DDLOCK_SURFACEMEMORYPTR,NULL))) status="lock-failed";
                else {
                    status="not-RGB565-or-write-failed";
                    if(sd.lpSurface && sd.lPitch>=static_cast<LONG>(w*2) && sd.lPitch<=8192 && sd.dwWidth>=w && sd.dwHeight>=h &&
                        sd.ddpfPixelFormat.dwRGBBitCount==16 && sd.ddpfPixelFormat.dwRBitMask==0xf800 &&
                        sd.ddpfPixelFormat.dwGBitMask==0x07e0 && sd.ddpfPixelFormat.dwBBitMask==0x001f) {
                        if(t5c_armor_reference_runtime(reinterpret_cast<const unsigned char*>(session.id.data()),session.id.size(),i,
                            static_cast<const BYTE*>(sd.lpSurface),(h-1)*static_cast<size_t>(sd.lPitch)+w*2,
                            w,h,static_cast<unsigned>(sd.lPitch),tr?1u:0u,k.dwColorSpaceLowValue,k.dwColorSpaceHighValue)) {
                            status="OK";d.runtimeWritten[i]=true;d.runtimeHash[i]=hash;
                        }
                    }
                    surface->Unlock(sd.lpSurface);
                }
            }
        }
    }
    char line[512]={};
    sprintf_s(line,sizeof(line),"%d\t%s\t%s\t%s\t%u\t%u\t%d\t%d\t%d\t%d\t%u\t%08x\t%s",
        i,wanted,SafeField(sprite.m_strName.c_str()).c_str(),t5c::sprite_reference::Mode(mode),w,h,
        info?info->Header.shOffX1:0,info?info->Header.shOffY1:0,info?info->Header.shOffX2:0,info?info->Header.shOffY2:0,tr,hash,status);
    Append("runtime.tsv","index\trequested\truntime_name\truntime_mode\twidth\theight\toff_x1\toff_y1\toff_x2\toff_y2\ttransparency\tnative_palette_pointer_fnv\tmask_status",line);
}

struct DrawContext {
    int index=-1;LONG x=0,y=0;unsigned world=0;int cameraX=0,cameraY=0;
    unsigned width=0,height=0,flags=0,mirror=0,wrap=0;
    const char* phase="outside-world";bool pre=false,semi=false;
};
inline DrawContext& Draw() {static thread_local DrawContext draw;return draw;}
inline void Observe(const CV2Sprite& sprite,LONG x,LONG y,const V2SPRITEFX* fx,bool semi,
    bool pre,const char* phase,unsigned world,int cx,int cy,unsigned width,unsigned height) {
    if(!Enabled() || !fx || !sprite.m_lpV2SpriteInfo) return;
    const int i=Index(sprite.m_strName.c_str());if(i<0) return;
    const auto& h=sprite.m_lpV2SpriteInfo->Header;
    DrawContext d;d.index=i;d.x=x;d.y=y;d.world=world;d.cameraX=cx;d.cameraY=cy;d.width=width;d.height=height;
    d.flags=fx->dwFX;d.mirror=(fx->dwFX&FX_LEFTRIGHTMIRROR)?1u:0u;d.wrap=fx->lpWrapRect?1u:0u;
    d.phase=phase;d.pre=pre;d.semi=semi;Draw()=d;
    char key[160]={};
    sprintf_s(key,sizeof(key),"%d:%u:%u:%u:%s:%u:%u:%u",i,h.dwCompType,d.flags,d.wrap,d.phase,pre?1u:0u,semi?1u:0u,Geometry(i,h.dwWidth,h.dwHeight)?1u:0u);
    std::lock_guard<std::mutex> lock(Mutex());
    if(!Unique(Data().submissions,key,256)) return;
    char line[384]={};sprintf_s(line,sizeof(line),"%d\t%s\t%s\t%u\t%u\t%u\t%u\t%s\t%s\t%u\t%u\t%u\t%llu",
        i,sprite.m_strName.c_str(),t5c::sprite_reference::Mode(h.dwCompType),h.dwWidth,h.dwHeight,d.mirror,d.wrap,d.phase,
        pre?"prelight":"other",d.flags,semi?1u:0u,Geometry(i,h.dwWidth,h.dwHeight)?1u:0u,Tick());
    Append("submissions.tsv","index\tname\tmode\twidth\theight\tmirror\twrap\tphase\tsurface\tflags\tsemi\texact_geometry\tms",line);
}
struct Tracker {
    unsigned segment=0,count=0,world=0,mirror=0;int cx=0,cy=0,index=-1;
    LONG x=0,y=0;const char* phase="";unsigned long long since=0,last=0,heartbeat=0;
};
inline Tracker& Track() {static thread_local Tracker t;return t;}
inline void Timing(const DrawContext& d,unsigned long long now) {
    auto& t=Track();if(t.count>=2048) return;
    const bool sameCamera=t.segment && t.world==d.world && t.cx==d.cameraX && t.cy==d.cameraY;
    const bool same=sameCamera && t.x==d.x && t.y==d.y && t.mirror==d.mirror && strcmp(t.phase,d.phase)==0;
    // Do not mix multiple signs or phases. A new camera or observation gap
    // starts a new sample segment; never infer animation across that gap.
    const bool begin=!sameCamera || now-t.last>1000;
    if(!begin && !same) return;
    const int prev=t.index;const auto duration=begin?0:now-t.since;
    const char* event=nullptr;
    if(begin) {
        ++t.segment;t.world=d.world;t.cx=d.cameraX;t.cy=d.cameraY;t.x=d.x;t.y=d.y;t.phase=d.phase;t.mirror=d.mirror;
        t.index=d.index;t.since=now;t.heartbeat=now;event="start";
    } else if(t.index!=d.index) {event="change";t.index=d.index;t.since=now;t.heartbeat=now;}
    else if(now-t.heartbeat>=2000) {event="hold";t.heartbeat=now;}
    t.last=now;if(!event) return;
    char line[384]={};
    sprintf_s(line,sizeof(line),"%u\t%llu\t%s\t%d\t%d\t%llu\t%u\t%d\t%d\t%ld\t%ld\t%u\t%s",
        t.segment,now,event,t.index,begin?-1:prev,duration,t.world,t.cx,t.cy,t.x,t.y,t.mirror,t.phase);
    if(Append("animation.tsv","segment\tms\tevent\tindex\tprevious\tobserved_duration_ms\tworld\tcamera_x\tcamera_y\tanchor_x\tanchor_y\tmirror\tphase",line)) ++t.count;
}
inline void Placement(const std::string& name,unsigned w,unsigned h,const RECT& dest,const RECT& src,bool mirror,const char* mode,const char* eligibility) {
    if(!Enabled()) return;
    const int i=Index(name.c_str());if(!Geometry(i,w,h) || dest.left>=dest.right || dest.top>=dest.bottom) return;
    const auto& d=Draw();if(d.index!=i) return;
    std::lock_guard<std::mutex> lock(Mutex());
    const auto now=Tick();
    char key[496]={};
    sprintf_s(key,sizeof(key),"%d\t%s\t%s\t%u\t%u\t%d\t%d\t%ld\t%ld\t%u\t%s\t%s\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%ld\t%u\t%s",
        i,name.c_str(),mode,mirror?1u:0u,d.world,d.cameraX,d.cameraY,d.x,d.y,d.wrap,d.phase,d.pre?"prelight":"other",
        dest.left,dest.top,dest.right,dest.bottom,src.left,src.top,src.right,src.bottom,d.flags,eligibility);
    if(Unique(Data().placements,key,512)) {
        char line[560]={};sprintf_s(line,sizeof(line),"%llu\t%s",now,key);
        Append("placements.tsv","ms\tindex\tname\tmode\tmirror\tworld\tcamera_x\tcamera_y\tanchor_x\tanchor_y\twrap\tphase\tsurface\tdest_l\tdest_t\tdest_r\tdest_b\tcrop_l\tcrop_t\tcrop_r\tcrop_b\tflags\thd_path",line);
    }
    if(d.pre && !d.wrap && !(d.flags&FX_NODRAW) && dest.right>0 && dest.bottom>0 &&
       dest.left<static_cast<LONG>(d.width) && dest.top<static_cast<LONG>(d.height)) Timing(d,now);
}
inline void Captured(const std::string& name,unsigned w,unsigned h,const char* mode,bool mirror) {
    if(!Enabled()) return;
    const int i=Index(name.c_str());if(!Geometry(i,w,h)) return;
    std::lock_guard<std::mutex> lock(Mutex());
    char key[128]={};sprintf_s(key,sizeof(key),"%d\t%s\t%s\t%u",i,name.c_str(),mode,mirror?1u:0u);
    if(Unique(Data().captures,key,68)) {
        char line[192]={};sprintf_s(line,sizeof(line),"%s\t%llu",key,Tick());
        Append("capture.tsv","index\tname\tmode\tmirror\tfirst_ms",line);
    }
}
}}
#endif
