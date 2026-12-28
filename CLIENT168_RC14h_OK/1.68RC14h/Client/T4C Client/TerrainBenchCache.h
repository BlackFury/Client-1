#ifndef T5C_TERRAIN_BENCH_CACHE_H
#define T5C_TERRAIN_BENCH_CACHE_H
#include <array>
#include <algorithm>
#include <cstddef>
#include <vector>

// The cache never owns or changes the historical RGB565 surfaces.
// Each fragment keeps its full logical origin and original draw-order UVs.
namespace t5c { namespace terrain_bench {
enum : int { Width=84, Height=60, MaxPlacements=64 };
struct Rect {
    int l=0,t=0,r=0,b=0;
    bool valid() const {return l<r && t<b;}
};
inline Rect Intersection(Rect a,Rect b) {
    return {(std::max)(a.l,b.l),(std::max)(a.t,b.t),(std::min)(a.r,b.r),(std::min)(a.b,b.b)};
}
struct Patch {
    int x=0,y=0;
    bool mirror=false;
    // CPU reference RGB + binary effective ownership, in draw order.
    std::array<unsigned char,Width*Height*4> rgba={};
    unsigned count=0;
    Rect Bounds() const {return {x,y,x+Width,y+Height};}
    const unsigned char* Pixel(int xx,int yy) const {return rgba.data()+4*((yy-y)*Width+xx-x);}
    unsigned char* Pixel(int xx,int yy) {return rgba.data()+4*((yy-y)*Width+xx-x);}
    void Set(int xx,int yy,const unsigned char* p) {
        auto* dst=Pixel(xx,yy);
        if(!dst[3]) ++count;
        std::copy(p,p+4,dst);
    }
    void Clear(int xx,int yy) {
        auto* dst=Pixel(xx,yy);
        if(dst[3]) {dst[3]=0;--count;}
    }
};
class Cache {
public:
    bool Intersects(Rect rect) const {
        for(const auto& p:patches_) if(Intersection(p.Bounds(),rect).valid()) return true;
        return false;
    }
    void Reset() {patches_.clear();}
    const std::vector<Patch>& Patches() const {return patches_;}
    template<class Writes> void Occlude(Rect rect,Writes writes) {
        if(!rect.valid()) return;
        for(auto& p:patches_) {
            const auto r=Intersection(p.Bounds(),rect);
            for(int y=r.t;y<r.b;++y) for(int x=r.l;x<r.r;++x)
                if(p.Pixel(x,y)[3] && writes(x,y)) p.Clear(x,y);
        }
        patches_.erase(std::remove_if(patches_.begin(),patches_.end(),[](const Patch& p){return !p.count;}),patches_.end());
    }
    void Erase(Rect r) {Occlude(r,[](int,int){return true;});}
    // Capture only effective opaque pixels and verify the corresponding high
    // resolution cell is fully opaque. Transparent or uncertain cells stay CPU.
    unsigned Record(int originX,int originY,bool mirror,Rect dst,const unsigned char* rgba,
                    const unsigned char* hd,unsigned scale) {
        if(!rgba || !hd || !scale || scale>4 || !dst.valid()) return 0;
        const Rect logical={originX,originY,originX+Width,originY+Height};
        const Rect r=Intersection(logical,dst);
        if(!r.valid()) return 0;
        unsigned mismatches=0;
        Patch* patch=nullptr;
        for(int y=r.t;y<r.b;++y) for(int x=r.l;x<r.r;++x) {
            const auto* p=rgba+4*((y-dst.t)*(dst.r-dst.l)+(x-dst.l));
            const int u=mirror?Width-1-(x-originX):x-originX,v=y-originY;
            bool opaque=true,transparent=true;
            for(unsigned dy=0;dy<scale;++dy) for(unsigned dx=0;dx<scale;++dx) {
                unsigned char a=hd[4*((v*scale+dy)*Width*scale+u*scale+dx)+3];
                opaque=opaque && a==255;transparent=transparent && a==0;
            }
            if((p[3]==255 && !opaque)||(p[3]==0 && !transparent)||(p[3]!=0 && p[3]!=255)) ++mismatches;
            if(p[3]!=255 || !opaque) continue;
            if(!patch) patch=Find(originX,originY,mirror);
            if(!patch) return mismatches;
            patch->Set(x,y,p);
        }
        return mismatches;
    }
    // The disk format is NCK, but Load140 commonly expands it into a
    // keyed RAW RGB565 surface before drawing. Use the actual runtime
    // blit pixels, in the already-mirrored draw order, and actual key.
    struct RawRecordResult {
        bool valid=false;
        unsigned opaque=0,mismatches=0;
    };
    RawRecordResult RecordRaw(Rect src,Rect dst,bool mirror,const unsigned char* packed,
                              std::size_t bytes,bool keyed,unsigned low,unsigned high,
                              const unsigned char* hd,unsigned scale) {
        RawRecordResult result;
        if(!src.valid() || !dst.valid() || src.l<0 || src.t<0 || src.r>Width || src.b>Height ||
            src.r-src.l!=dst.r-dst.l || src.b-src.t!=dst.b-dst.t ||
            !packed || !hd || !scale || scale>4 || (keyed && (low>high || high>65535))) return result;
        const auto count=static_cast<std::size_t>(src.r-src.l)*(src.b-src.t);
        if(bytes!=count*2) return result;
        // Exact RGB565 components: the existing NCK-shaped batch repacks
        // these with shifts, recovering the exact legacy 16-bit pixel.
        std::array<unsigned char,Width*Height*4> mask={};
        for(std::size_t i=0;i<count;++i) {
            const unsigned v=packed[2*i]|(static_cast<unsigned>(packed[2*i+1])<<8);
            if(keyed && v>=low && v<=high) continue;
            mask[4*i]=static_cast<unsigned char>(((v>>11)&31)<<3);
            mask[4*i+1]=static_cast<unsigned char>(((v>>5)&63)<<2);
            mask[4*i+2]=static_cast<unsigned char>((v&31)<<3);
            mask[4*i+3]=255;++result.opaque;
        }
        // Occlude prior ownership only where the actual historical blit
        // writes. Transparent cells do not erase existing terrain.
        Occlude(dst,[&](int x,int y) {
            return mask[4*(static_cast<std::size_t>(y-dst.t)*(dst.r-dst.l)+x-dst.l)+3]!=0;
        });
        result.mismatches=Record(dst.l-src.l,dst.t-src.t,mirror,dst,mask.data(),hd,scale);
        result.valid=true;return result;
    }
    // Same-size physical Blt, not world/tile coordinates. Partial copies
    // preserve origin/crop; disjoint wrapped fragments merge after translation.
    void CopyFrom(const Cache& source,Rect src,Rect dst) {
        Erase(dst);
        if(!src.valid() || !dst.valid() || src.r-src.l!=dst.r-dst.l || src.b-src.t!=dst.b-dst.t) return;
        const int dx=dst.l-src.l,dy=dst.t-src.t;
        for(const auto& p:source.patches_) {
            const auto r=Intersection(p.Bounds(),src);
            Patch* q=nullptr;
            for(int y=r.t;y<r.b;++y) for(int x=r.l;x<r.r;++x) {
                const auto* pixel=p.Pixel(x,y);
                if(!pixel[3]) continue;
                if(!q) q=Find(p.x+dx,p.y+dy,p.mirror);
                if(!q) break;
                q->Set(x+dx,y+dy,pixel);
            }
        }
    }
private:
    Patch* Find(int x,int y,bool mirror) {
        for(auto& p:patches_) if(p.x==x && p.y==y && p.mirror==mirror) return &p;
        if(patches_.size()>=MaxPlacements) return nullptr; // legacy fallback
        patches_.emplace_back();
        auto& p=patches_.back();p.x=x;p.y=y;p.mirror=mirror;return &p;
    }
    std::vector<Patch> patches_;
};
}}
#endif
