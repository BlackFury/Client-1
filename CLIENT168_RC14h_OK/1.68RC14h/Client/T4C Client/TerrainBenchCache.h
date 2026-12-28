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
