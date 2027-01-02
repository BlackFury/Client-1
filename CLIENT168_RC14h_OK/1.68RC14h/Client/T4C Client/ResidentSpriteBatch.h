#ifndef T5C_RESIDENT_SPRITE_BATCH_H
#define T5C_RESIDENT_SPRITE_BATCH_H
#include <cstddef>
#include <cstdint>
#include <vector>
#include <array>
#include <algorithm>
#include <utility>
#include <string>
#include "CommonShadowLayer.h"

// Portable ordered mixed sprite records. RAW data remains RGB565 (two pixels
// per u32, last word padded when odd); NCK uses original-run RGBA8 masks.
namespace t5c { namespace render {
struct ResidentSpriteDraw {
    std::uint32_t offsetWords,x,y,width,height,format,keyed,low,high;
};
static_assert(sizeof(ResidentSpriteDraw)==36,"resident mixed sprite ABI");
// Parallel metadata, never reinterprets the existing mixed draw record.
struct SpriteActorKey {std::uint32_t id=0,kind=0;};
static_assert(sizeof(SpriteActorKey)==8,"resident draw actor ABI");

struct WorldAssetMeta {std::string name; unsigned width=0,height=0,cropX=0,cropY=0,mirror=0;};
class ResidentSpriteBatch {
public:
    enum : unsigned { Nck=0, Raw=1, HdRaw=2, Terrain=3, MaxPerKind=16, MaxDynamicDraws=2*MaxPerKind, MaxTerrainDraws=1024,
                      MaxDraws=MaxDynamicDraws+MaxTerrainDraws, MaxAttempts=24,
                      MaxSide=2048, MaxSprite=512, MaxNckBytes=4*1024*1024,
                      MaxRawBytes=1024*1024, MaxTerrainBytes=16*1024*1024,
                      MaxBytes=MaxNckBytes+MaxRawBytes+MaxTerrainBytes, Conflict=65535, CleanLayer=16384, ActorLayer=32768, DrawMask=16383, ShadowGap=128, ShadowPainted=129 };
    static_assert(MaxDraws<DrawMask,"draw indices must fit ownership bits");
    enum class TerrainReject { None, Limit, Bytes, Invalid, Allocation };
    struct TerrainSelectionStats {
        unsigned eligible=0,retained=0,limit=0,bytes=0,invalid=0,allocation=0,metadata=0;
        unsigned pixels=0,maskBytes=0,limitUsed=0;
        unsigned long long buildUs=0;
    };
    void Reset(unsigned w=0,unsigned h=0) {
        width_=w;height_=h;draws.clear();pixels.clear();owners.clear();commonShadows.Reset();
        for(auto& a:drawAssets) a.name.clear();
        attempts=normal=mirror=rawAttempts=raw=rawKeyed=rawBytes=nckBytes=owned=nckOwned=rawOwned=conflicts=overlaps=0;
        backdropReady_=false;backdropStart_=0;terrainRecords_=terrainBytes_=0;for(auto& u:underlays_) u.clear();
        layerActors=layerShadows=actorChainPixels=0;
        terrainSelection={};terrainOwned=terrainConflicts=terrainOverlaps=0;
        hdEffects=hdOccluded=0;sealed_=false;nckFused=nckFallback=shadowDraws=shadowOwned=0;decodeUs=rawCopyUs=prepareUs=fusedUs=fallbackUs=0;
    }
    bool BackdropReady() const {return backdropReady_ && width_ && height_ && backdrop.size()==static_cast<std::size_t>(width_)*height_*2;}
    void MarkBackdrop() {backdropReady_=true;backdropStart_=draws.size();}
    bool BeginAttempt() {
        if (!CanCapture() || normal+mirror>=MaxPerKind || attempts>=MaxAttempts || nckBytes>=MaxNckBytes) return false;
        ++attempts;return true;
    }
    bool BeginRawAttempt() {
        if (!CanCapture() || raw>=MaxPerKind || rawAttempts>=MaxAttempts || rawBytes>=MaxRawBytes) return false;
        ++rawAttempts;return true;
    }
    bool Append(const unsigned char* mask,std::size_t len,unsigned x,unsigned y,unsigned w,unsigned h,bool mirrored,SpriteActorKey actor={},const unsigned char* underlay=nullptr,size_t underlayLen=0) {
        if (!ValidRect(mask,x,y,w,h) || normal+mirror>=MaxPerKind ||
            len!=static_cast<std::size_t>(w)*h*4 || len>MaxNckBytes-nckBytes) return false;
        if (!AppendBytes(mask,len,len,x,y,w,h,Nck,0,0,0,actor,underlay,underlayLen)) return false;
        nckBytes+=static_cast<unsigned>(len);
        if (mirrored) ++mirror;else ++normal;
        return true;
    }
    // Terrain has a separate, bounded reservation in the same ordered batch.
    // Dynamic RAW/NCK slots and byte quotas are not borrowed or reduced.
    TerrainReject AppendTerrainDetailed(const unsigned char* mask,size_t len,unsigned x,unsigned y,unsigned w,unsigned h,
                                         unsigned limit=MaxTerrainDraws) {
        if(terrainRecords_>=(std::min)(limit,static_cast<unsigned>(MaxTerrainDraws))) return TerrainReject::Limit;
        if(draws.size()!=terrainRecords_ || !ValidRect(mask,x,y,w,h) ||
           len!=static_cast<size_t>(w)*h*4) return TerrainReject::Invalid;
        if(len>MaxTerrainBytes-terrainBytes_ || len>MaxBytes-pixels.size()) return TerrainReject::Bytes;
        if(!AppendBytes(mask,len,len,x,y,w,h,Terrain,0,0,0,{},nullptr,0)) return TerrainReject::Allocation;
        terrainBytes_+=len;++terrainRecords_;return TerrainReject::None;
    }
    bool AppendTerrain(const unsigned char* mask,size_t len,unsigned x,unsigned y,unsigned w,unsigned h) {
        return AppendTerrainDetailed(mask,len,x,y,w,h)==TerrainReject::None;
    }
    bool AppendRaw(const unsigned char* packed,std::size_t len,unsigned x,unsigned y,unsigned w,unsigned h,
                   bool keyed,unsigned low,unsigned high,SpriteActorKey actor={},const unsigned char* underlay=nullptr,size_t underlayLen=0) {
        if (!ValidRect(packed,x,y,w,h) || raw>=MaxPerKind ||
            len!=static_cast<std::size_t>(w)*h*2 || (keyed && low>high)) return false;
        const auto padded=(len+3)&~static_cast<std::size_t>(3);
        if (padded>MaxRawBytes-rawBytes ||
            !AppendBytes(packed,len,padded,x,y,w,h,Raw,keyed?1u:0u,keyed?low:0u,keyed?high:0u,actor,underlay,underlayLen)) return false;
        rawBytes+=static_cast<unsigned>(padded);++raw;if(keyed) ++rawKeyed;
        return true;
    }

    // HD RAW records contain the exact legacy result and the actual
    // pre-draw RGB565 backdrop, plus explicit coverage/opacity. No native
    // alpha or actor fade can expose a guessed or cleared background.
    enum : unsigned { HdInk=1, HdContour=2, HdPending=256, HdOpacityShift=16 };
    bool AppendHdRaw(const unsigned char* ink,const unsigned char* before,const unsigned char* after,
                     size_t len,unsigned x,unsigned y,unsigned w,unsigned h,bool keyed,
                     unsigned low,unsigned high,bool outline,unsigned opacity,SpriteActorKey actor={}) {
        if (!ValidRect(ink,x,y,w,h) || !before || !after || raw>=MaxPerKind ||
            len!=static_cast<size_t>(w)*h*2 || (keyed && low>high) || opacity>255) return false;
        const size_t bytes=static_cast<size_t>(w)*h*8;
        if(bytes>MaxRawBytes-rawBytes || bytes>MaxBytes-pixels.size()) return false;
        std::vector<unsigned char> records;
        try {records.assign(bytes,0);} catch (...) {return false;}
        // Preserve the legacy horizontal contour (including internal
        // boundaries). A trailing outline pixel outside the rectangle
        // remains an ordinary CPU write and is never claimed by HD.
        for(unsigned yy=0;yy<h;++yy) {
            bool inside=false;
            for(unsigned xx=0;xx<w;++xx) {
                const size_t i=static_cast<size_t>(yy)*w+xx;
                const auto color=Read16(ink+i*2);
                const auto background=Read16(before+i*2);
                const auto actual=Read16(after+i*2);
                const bool solid=!keyed || color<low || color>high;
                unsigned cover=solid?static_cast<unsigned>(HdInk):0u;
                if(!outline && opacity==255 && solid && actual!=color) cover=HdContour;
                if(outline) {
                    if(solid && actual!=color) cover=HdContour;
                    if(!solid && actual!=background) cover=HdContour;
                    // Reproduce the contour operation's explicit horizontal
                    // edge conditions, even when colors happen to match.
                    if(xx+2<w) {
                        if(Read16(ink+(i+1)*2)!=low && Read16(ink+(i+2)*2)!=low && !inside) {
                            cover=HdContour;inside=true;
                        } else if(color==low && inside) {
                            cover=HdContour;inside=false;
                        }
                    } else if(inside) {
                        if(xx+1<w) records[(i+1)*8+4]=HdContour;
                        inside=false;
                    }
                    if(records[i*8+4]==HdContour && !solid) cover=HdContour;
                }
                if(!cover) continue;
                auto* p=records.data()+i*8;
                p[0]=after[i*2];p[1]=after[i*2+1];
                p[2]=before[i*2];p[3]=before[i*2+1];
                p[4]=static_cast<unsigned char>(cover);
                p[5]=(cover==HdInk && opacity==255)?1:0; // nearest earlier write to certify
                p[6]=static_cast<unsigned char>(opacity);
            }
        }
        if(!AppendBytes(records.data(),bytes,bytes,x,y,w,h,HdRaw,0,0,0,actor,
            actor.id && opacity==255 && !outline?before:nullptr,len)) return false;
        rawBytes+=static_cast<unsigned>(bytes);++raw;if(keyed) ++rawKeyed;
        if(outline || opacity<255) ++hdEffects;
        return true;
    }

    // Work back-to-front to preserve the last selected write. A subsequent
    // unobserved CPU writer may have changed a pixel: leave that pixel intact.
    // 65535 is an explicit CPU conflict (not a sprite ID); the mixed GPU ABI
    // reads it as base, so no additional full-frame conflict cleanup is needed.
    // Only the copied prelight upload is cleared; the live CPU surface, its
    // lighting reference, and the complete final fallback remain untouched.
    void Seal() {sealed_=true;}
    bool Prepare(std::vector<unsigned char>& source,unsigned w,unsigned h,bool actorLayers=false) {
        commonShadows.Finish(source,w,h);
        sealed_=true;owned=nckOwned=rawOwned=conflicts=overlaps=shadowOwned=layerActors=layerShadows=actorChainPixels=0;owners.clear();
        terrainOwned=terrainConflicts=terrainOverlaps=0;
        std::fill_n(ownedByDraw.begin(),draws.size(),0u);
        if (draws.empty() || w!=width_ || h!=height_ ||
            source.size()!=static_cast<std::size_t>(w)*h*2) return false;
        try { owners.assign(static_cast<std::size_t>(w)*h,0); }
        catch (...) { return false; }
        for (std::size_t j=draws.size();j>0;--j) {
            const auto& d=draws[j-1];
            const auto* data=pixels.data()+4*static_cast<std::size_t>(d.offsetWords);
            for (unsigned y=0;y<d.height;++y) for (unsigned x=0;x<d.width;++x) {
                const auto i=static_cast<std::size_t>(y)*d.width+x;
                unsigned expected=0;
                const unsigned char* shadow=nullptr;
                if (d.format==Raw) {
                    const auto* p=data+i*2;
                    expected=p[0]|(static_cast<unsigned>(p[1])<<8);
                    if (d.keyed && expected>=d.low && expected<=d.high) continue;
                } else if(d.format==HdRaw) {
                    const auto* p=data+i*8;
                    if(!p[4]) continue;
                    expected=Read16(p);
                } else {
                    const auto* p=data+i*4;
                    if (p[3]==ShadowGap || p[3]==ShadowPainted) {
                        shadow=p;
                        expected=p[3]==ShadowPainted?0u:(p[0]|(static_cast<unsigned>(p[1])<<8));
                    } else {
                        if (p[3]!=255) continue;
                        expected=((p[0]>>3)<<11)|((p[1]>>2)<<5)|(p[2]>>3);
                    }
                }
                const auto at=static_cast<std::size_t>(d.y+y)*w+d.x+x;
                if (owners[at]) {
                    ++overlaps;if(d.format==Terrain) ++terrainOverlaps;
                    // If the latest visible write is a modern shadow, recover
                    // its true underlay through earlier captured shadow runs.
                    // An opaque write or mismatching CPU value stops the chain.
                    const unsigned encoded=owners[at];
                    const unsigned id=encoded==Conflict?Conflict:(encoded&DrawMask);
                    // A last visible HD object may hide an earlier character.
                    // Verify the exact immediate RGB565 underlay and only
                    // reveal the nearest recorded opaque character pixel.
                    // Never reveal a character through an intervening object.
                    if(id!=Conflict && id && draws[id-1].format==HdRaw && !drawActors[id-1].id) {
                        const auto& last=draws[id-1];
                        const auto index=static_cast<size_t>(d.y+y-last.y)*last.width+d.x+x-last.x;
                        auto* q=pixels.data()+4*static_cast<size_t>(last.offsetWords)+8*index;
                        if(q[5]&1) {
                            q[5]=0;
                            if(!shadow && drawActors[j-1].id &&
                                (d.format!=HdRaw || (data[i*8+4]==HdInk && data[i*8+6]==255)) && Read16(q+2)==expected) {
                                q[6]=140;
                                ++hdOccluded;
                            }
                        }
                    }
                    // Optional V11 actor chain: peel exact same-actor writes
                    // in reverse order. A different actor, unknown before sample,
                    // special effect or mismatching RGB565 breaks certification.
                    if(actorLayers && encoded!=Conflict && (encoded&ActorLayer) && j>backdropStart_) {
                        const auto a=drawActors[id-1],b=drawActors[j-1];
                        const auto& before=underlays_[j-1];
                        const bool same=a.id && a.id==b.id && a.kind==b.kind;
                        const bool exact=same && !shadow && d.format!=HdRaw &&
                            before.size()==static_cast<size_t>(d.width)*d.height*2 &&
                            Read16(source.data()+at*2)==expected;
                        if(encoded&CleanLayer) --layerActors;
                        owners[at]=static_cast<std::uint16_t>(id|(exact?static_cast<unsigned>(ActorLayer):0u));
                        if(exact) {
                            source[at*2]=before[i*2];source[at*2+1]=before[i*2+1];
                        } else source[at*2]=source[at*2+1]=0;
                        continue;
                    }
                    // Any overlapping recorded write after the clean backdrop
                    // makes a single-layer translation ambiguous. Keep the
                    // existing ordered reconstruction; do not reveal it.
                    if (encoded!=Conflict && (encoded&CleanLayer) && j>backdropStart_) {
                        const auto& last=draws[id-1];
                        bool lastShadow=false;
                        if(last.format==Nck) {
                            const auto i2=static_cast<size_t>(d.y+y-last.y)*last.width+d.x+x-last.x;
                            const auto coverage=pixels[4*(static_cast<size_t>(last.offsetWords)+i2)+3];
                            lastShadow=coverage==ShadowGap || coverage==ShadowPainted;
                        }
                        if(lastShadow) --layerShadows;else --layerActors;
                        owners[at]=static_cast<std::uint16_t>(id);
                        source[at*2]=source[at*2+1]=0;
                    }
                    if (id!=Conflict && draws[id-1].format==Nck) {
                        const auto& last=draws[id-1];
                        auto* q=pixels.data()+4*(static_cast<std::size_t>(last.offsetWords)+
                            static_cast<std::size_t>(d.y+y-last.y)*last.width+d.x+x-last.x);
                        if ((q[3]==ShadowGap || q[3]==ShadowPainted) && !q[2]) {
                            const unsigned beneath=q[0]|(static_cast<unsigned>(q[1])<<8);
                            if (shadow && beneath==expected) {q[0]=shadow[0];q[1]=shadow[1];}
                            else q[2]=1; // opaque or unexplained intervening writer
                        }
                    }
                    continue;
                }
                unsigned actual=source[at*2]|(static_cast<unsigned>(source[at*2+1])<<8);
                // The independent common shadow layer certifies the original terrain color.
                if(d.format==Terrain && commonShadows.packed.size()>at*4+2 && commonShadows.packed[at*4+2])
                    actual=Read16(commonShadows.packed.data()+at*4);
                if (actual!=expected) {owners[at]=Conflict;++conflicts;if(d.format==Terrain) ++terrainConflicts;continue;}
                owners[at]=static_cast<std::uint16_t>(j);
                source[at*2]=source[at*2+1]=0;
                // Separate the actual pre-object backdrop only where the
                // immediate before-draw sample agrees byte-for-byte. The
                // clean flag is cleared for later-discovered overlaps.
                if (BackdropReady() && j>backdropStart_ && drawActors[j-1].id) {
                    const auto& before=underlays_[j-1];
                    const auto* u=shadow?shadow:(before.size()==static_cast<size_t>(d.width)*d.height*2?before.data()+i*2:nullptr);
                    if(actorLayers && !shadow && d.format!=HdRaw && u && !drawAssets[j-1].name.empty()) {
                        owners[at]|=ActorLayer;source[at*2]=u[0];source[at*2+1]=u[1];
                    }
                    if (u && u[0]==backdrop[at*2] && u[1]==backdrop[at*2+1]) {
                        owners[at]|=CleanLayer;source[at*2]=u[0];source[at*2+1]=u[1];
                        if(shadow) ++layerShadows;else ++layerActors;
                    }
                }
                ++owned;++ownedByDraw[j-1];if(d.format==Terrain) ++terrainOwned;
                if(d.format==Raw || d.format==HdRaw) ++rawOwned;else {++nckOwned;if(shadow) ++shadowOwned;}
            }
        }
        if (!owned) {owners.clear();return false;}
        // Mark only independently needed nearby empty pixels as confirmed
        // backdrop. No full-frame scan or extra texture upload. The 18 px
        // margin covers bounded actor/camera displacement.
        if (BackdropReady()) for (size_t j=backdropStart_;j<draws.size();++j) {
            if (!drawActors[j].id) continue;
            const auto& d=draws[j];
            const unsigned l=d.x>18?d.x-18:0,t=d.y>18?d.y-18:0;
            const unsigned r=d.x+d.width+18<w?d.x+d.width+18:w,b=d.y+d.height+18<h?d.y+d.height+18:h;
            for(unsigned y=t;y<b;++y) for(unsigned x=l;x<r;++x) {
                const auto at=static_cast<size_t>(y)*w+x;
                if(actorLayers && owners[at]!=Conflict && (owners[at]&ActorLayer) && (owners[at]&DrawMask)==j+1) {
                    const bool certified=source[at*2]==backdrop[at*2] && source[at*2+1]==backdrop[at*2+1];
                    if(!certified) {
                        owners[at]&=DrawMask;source[at*2]=source[at*2+1]=0;
                    } else if(owners[at]&CleanLayer) {
                        owners[at]&=static_cast<std::uint16_t>(~ActorLayer);
                    } else {
                        // This remains distinct from CleanLayer: motion must
                        // not treat a multilayer actor as one legacy draw.
                        ++actorChainPixels;
                    }
                }
                if(!owners[at] && source[at*2]==backdrop[at*2] && source[at*2+1]==backdrop[at*2+1])
                    owners[at]=CleanLayer; // zero draw index: confirmed bare backdrop
            }
        }
        return true;
    }
    // Geometry is immutable legacy geometry; replacement only changes its artwork.
    void SetLastAsset(const std::string& name,unsigned w,unsigned h,long long cropX,long long cropY,bool mirror) {
        if(draws.empty() || name.empty() || name.size()>96 || !w || !h || w>MaxSprite || h>MaxSprite ||
            cropX<0 || cropY<0 || cropX+draws.back().width>w || cropY+draws.back().height>h) return;
        try { auto& a=drawAssets[draws.size()-1];a.name=name;a.width=w;a.height=h;
            a.cropX=static_cast<unsigned>(cropX);a.cropY=static_cast<unsigned>(cropY);a.mirror=mirror?1u:0u;
        } catch(...) {}
    }
    TerrainSelectionStats terrainSelection={};
    unsigned terrainOwned=0,terrainConflicts=0,terrainOverlaps=0;
    std::array<unsigned,MaxDraws> ownedByDraw={};
    CommonShadowLayer commonShadows;
    std::array<WorldAssetMeta,MaxDraws> drawAssets={};
    std::vector<ResidentSpriteDraw> draws;
    std::array<SpriteActorKey,MaxDraws> drawActors={};
    std::vector<unsigned char> pixels,backdrop;
    bool backdropReady_=false;
    std::vector<std::uint16_t> owners;
    unsigned attempts=0,normal=0,mirror=0,rawAttempts=0,raw=0,rawKeyed=0,rawBytes=0,nckBytes=0,
        owned=0,nckOwned=0,rawOwned=0,conflicts=0,overlaps=0;
    unsigned nckFused=0,nckFallback=0,shadowDraws=0,shadowOwned=0,layerActors=0,layerShadows=0,actorChainPixels=0,hdEffects=0,hdOccluded=0;
    unsigned long long decodeUs=0,rawCopyUs=0,prepareUs=0,fusedUs=0,fallbackUs=0;
private:
    static unsigned Read16(const unsigned char* p) {return p[0]|(static_cast<unsigned>(p[1])<<8);}
    bool CanCapture() const {
        return !sealed_ && width_ && height_ && width_<=MaxSide && height_<=MaxSide &&
            draws.size()<MaxDraws && pixels.size()<MaxBytes;
    }
    bool ValidRect(const unsigned char* data,unsigned x,unsigned y,unsigned w,unsigned h) const {
        return CanCapture() && data && w && h && w<=MaxSprite && h<=MaxSprite &&
            x<=width_ && y<=height_ && w<=width_-x && h<=height_-y;
    }
    bool AppendBytes(const unsigned char* data,std::size_t len,std::size_t padded,
                     unsigned x,unsigned y,unsigned w,unsigned h,unsigned format,unsigned keyed,unsigned low,unsigned high,SpriteActorKey actor,const unsigned char* underlay,size_t underlayLen) {
        const auto old=pixels.size();
        if (padded>MaxBytes-old || draws.size()>=MaxDraws) return false;
        try {
            pixels.insert(pixels.end(),data,data+len);
            pixels.resize(old+padded,0);
            draws.push_back({static_cast<std::uint32_t>(old/4),x,y,w,h,format,keyed,low,high});
            drawActors[draws.size()-1]=actor;
        } catch (...) {
            pixels.resize(old);
            return false;
        }
        auto& u=underlays_[draws.size()-1];u.clear();
        if (underlay && underlayLen==static_cast<size_t>(w)*h*2) {
            try {u.assign(underlay,underlay+underlayLen);} catch (...) {u.clear();}
        }
        return true;
    }
    std::size_t backdropStart_=0,terrainRecords_=0,terrainBytes_=0;
    std::array<std::vector<unsigned char>,MaxDraws> underlays_;
    unsigned width_=0,height_=0;
    bool sealed_=false;
};
}}
#endif
