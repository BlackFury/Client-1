#ifndef T5C_TERRAIN_BENCH_CACHE_H
#define T5C_TERRAIN_BENCH_CACHE_H
#include <string>
#include <cstdint>
#include <algorithm>
#include <cstddef>
#include <vector>

// The cache never owns or changes the historical RGB565 surfaces.
// Each fragment keeps its full logical origin and original draw-order UVs.
namespace t5c { namespace terrain_bench {
enum : unsigned { MaxSide=512, MaxPlacements=1024, MaxBytes=32*1024*1024 };
struct Rect {
    int l=0,t=0,r=0,b=0;
    bool valid() const {return l<r && t<b;}
};
inline Rect Intersection(Rect a,Rect b) {
    return {(std::max)(a.l,b.l),(std::max)(a.t,b.t),(std::min)(a.r,b.r),(std::min)(a.b,b.b)};
}
// The historical binary smoothing uses the same sample coordinates in
// each material. Never infer ownership from a matching RGB565 color.
struct TransitionTile {
    enum : unsigned { Width=32, Height=16, Pixels=Width*Height };
    std::uint16_t pixels[Pixels];
    unsigned char material[Pixels];
    void Compose(const std::uint16_t* a,const std::uint16_t* b,const std::uint16_t* mask,
                 std::uint16_t white,std::uint16_t* dst) {
        for(unsigned i=0;i<Pixels;++i) {
            material[i]=mask[i]==white?1:0;
            // Keep the CPU result bit-for-bit unchanged, even for equal colors.
            dst[i]=pixels[i]=material[i]?b[i]:a[i];
        }
    }
};
struct TransitionAsset {
    const std::string* name=nullptr;
    const unsigned char* hd=nullptr;
    unsigned scale=0;
};
struct TransitionResult {
    bool valid=false;
    unsigned selected[2]={},retained[2]={},alphaRejected[2]={},capacityRejected[2]={};
};
struct Patch {
    int x=0,y=0;
    bool mirror=false;
    // CPU reference RGB + binary effective ownership, in draw order.
    std::string name; unsigned width=0,height=0;
    std::vector<unsigned char> rgba;
    unsigned count=0;
    Rect Bounds() const {return {x,y,x+static_cast<int>(width),y+static_cast<int>(height)};}
    const unsigned char* Pixel(int xx,int yy) const {return rgba.data()+4*((yy-y)*width+xx-x);}
    unsigned char* Pixel(int xx,int yy) {return rgba.data()+4*((yy-y)*width+xx-x);}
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
    void Reset() {patches_.clear();bytes_=0;}
    const std::vector<Patch>& Patches() const {return patches_;}
    unsigned long long CapacityRejects() const {return capacityRejects_;}
    template<class Writes> void Occlude(Rect rect,Writes writes) {
        if(!rect.valid()) return;
        for(auto& p:patches_) {
            const auto r=Intersection(p.Bounds(),rect);
            for(int y=r.t;y<r.b;++y) for(int x=r.l;x<r.r;++x)
                if(p.Pixel(x,y)[3] && writes(x,y)) p.Clear(x,y);
        }
        patches_.erase(std::remove_if(patches_.begin(),patches_.end(),[&](const Patch& p){if(p.count) return false; bytes_-=p.rgba.size();return true;}),patches_.end());
    }
    void Erase(Rect r) {Occlude(r,[](int,int){return true;});}
    // Capture only effective opaque pixels and verify the corresponding high
    // resolution cell is fully opaque. Transparent or uncertain cells stay CPU.
    unsigned Record(const std::string& name,unsigned width,unsigned height,int originX,int originY,bool mirror,Rect dst,const unsigned char* rgba,
                    const unsigned char* hd,unsigned scale) {
        if(!rgba || !hd || (scale!=1 && scale!=2 && scale!=4) || !dst.valid() || !width || !height || width>MaxSide || height>MaxSide || name.empty() || name.size()>96) return 0;
        const Rect logical={originX,originY,originX+static_cast<int>(width),originY+static_cast<int>(height)};
        const Rect r=Intersection(logical,dst);
        if(!r.valid()) return 0;
        unsigned mismatches=0;
        Patch* patch=nullptr;
        for(int y=r.t;y<r.b;++y) for(int x=r.l;x<r.r;++x) {
            const auto* p=rgba+4*((y-dst.t)*(dst.r-dst.l)+(x-dst.l));
            const int u=mirror?static_cast<int>(width)-1-(x-originX):x-originX,v=y-originY;
            bool opaque=true,transparent=true;
            for(unsigned dy=0;dy<scale;++dy) for(unsigned dx=0;dx<scale;++dx) {
                unsigned char a=hd[4*((v*scale+dy)*width*scale+u*scale+dx)+3];
                opaque=opaque && a==255;transparent=transparent && a==0;
            }
            if((p[3]==255 && !opaque)||(p[3]==0 && !transparent)||(p[3]!=0 && p[3]!=255)) ++mismatches;
            if(p[3]!=255 || !opaque) continue;
            if(!patch) patch=Find(name,width,height,originX,originY,mirror);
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
    RawRecordResult RecordRaw(const std::string& name,unsigned width,unsigned height,Rect src,Rect dst,bool mirror,const unsigned char* packed,
                              std::size_t bytes,bool keyed,unsigned low,unsigned high,
                              const unsigned char* hd,unsigned scale) {
        RawRecordResult result;
        if(!src.valid() || !dst.valid() || src.l<0 || src.t<0 || static_cast<unsigned>(src.r)>width || static_cast<unsigned>(src.b)>height || !width || !height || width>MaxSide || height>MaxSide ||
            src.r-src.l!=dst.r-dst.l || src.b-src.t!=dst.b-dst.t ||
            !packed || (keyed && (low>high || high>65535))) return result;
        const auto count=static_cast<std::size_t>(src.r-src.l)*(src.b-src.t);
        if(bytes!=count*2) return result;
        // Exact RGB565 components: the existing NCK-shaped batch repacks
        // these with shifts, recovering the exact legacy 16-bit pixel.
        std::vector<unsigned char> mask(count*4);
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
        result.mismatches=Record(name,width,height,dst.l-src.l,dst.t-src.t,mirror,dst,mask.data(),hd,scale);
        result.valid=true;return result;
    }
    // A successful unkeyed Temp draw overwrites the entire destination
    // rectangle. After invalidating old ownership *once*, independently
    // certify the cells belonging to each source; nonselected pixels
    // are not expected to be transparent in that material's PNG.
    TransitionResult RecordTransition(const TransitionTile& tile,Rect src,Rect dst,
                                      const TransitionAsset (&assets)[2]) {
        TransitionResult result;
        if(!dst.valid()) return result;
        Erase(dst);
        if(!src.valid() || src.l<0 || src.t<0 || src.r>int(TransitionTile::Width) ||
           src.b>int(TransitionTile::Height) || src.r-src.l!=dst.r-dst.l ||
           src.b-src.t!=dst.b-dst.t) return result;
        result.valid=true;
        const int ox=dst.l-src.l,oy=dst.t-src.t;
        for(unsigned m=0;m<2;++m) {
            const auto& asset=assets[m];
            const bool found=asset.name && !asset.name->empty() && asset.name->size()<=96 &&
                asset.hd && (asset.scale==1 || asset.scale==2 || asset.scale==4);
            Patch* patch=nullptr;bool exhausted=false;
            for(int y=src.t;y<src.b;++y) for(int x=src.l;x<src.r;++x) {
                const auto i=y*TransitionTile::Width+x;
                if(tile.material[i]!=m) continue;
                ++result.selected[m];
                if(!found) continue;
                bool opaque=true;
                for(unsigned dy=0;dy<asset.scale && opaque;++dy)
                    for(unsigned dx=0;dx<asset.scale;++dx)
                        if(asset.hd[4*((y*asset.scale+dy)*TransitionTile::Width*asset.scale+x*asset.scale+dx)+3]!=255) {
                            opaque=false;break;
                        }
                if(!opaque) {++result.alphaRejected[m];continue;}
                if(!patch && !exhausted) {
                    patch=Find(*asset.name,TransitionTile::Width,TransitionTile::Height,ox,oy,false);
                    exhausted=!patch;
                }
                if(!patch) {++result.capacityRejected[m];continue;}
                const unsigned v=tile.pixels[i];
                const unsigned char rgba[]={static_cast<unsigned char>(((v>>11)&31)<<3),
                    static_cast<unsigned char>(((v>>5)&63)<<2),static_cast<unsigned char>((v&31)<<3),255};
                patch->Set(ox+x,oy+y,rgba);++result.retained[m];
            }
        }
        return result;
    }
    // Same-size physical Blt, not world/tile coordinates. Partial copies
    // preserve origin/crop; disjoint wrapped fragments merge after translation.
    unsigned CopyFrom(const Cache& source,Rect src,Rect dst) {
        Erase(dst);
        if(!src.valid() || !dst.valid() || src.r-src.l!=dst.r-dst.l || src.b-src.t!=dst.b-dst.t) return 0;
        unsigned rejected=0;
        const int dx=dst.l-src.l,dy=dst.t-src.t;
        for(const auto& p:source.patches_) {
            const auto r=Intersection(p.Bounds(),src);
            Patch* q=nullptr;bool exhausted=false;
            for(int y=r.t;y<r.b && !exhausted;++y) for(int x=r.l;x<r.r;++x) {
                const auto* pixel=p.Pixel(x,y);
                if(!pixel[3]) continue;
                if(!q) q=Find(p.name,p.width,p.height,p.x+dx,p.y+dy,p.mirror);
                if(!q) {++rejected;exhausted=true;break;}
                q->Set(x+dx,y+dy,pixel);
            }
        }
        return rejected;
    }
private:
    Patch* Find(const std::string& name,unsigned width,unsigned height,int x,int y,bool mirror) {
        for(auto& p:patches_) if(p.name==name && p.width==width && p.height==height && p.x==x && p.y==y && p.mirror==mirror) return &p;
        const size_t bytes=static_cast<size_t>(width)*height*4;
        if(patches_.size()>=MaxPlacements || bytes>MaxBytes-bytes_) {++capacityRejects_;return nullptr;}
        Patch p;p.name=name;p.width=width;p.height=height;p.x=x;p.y=y;p.mirror=mirror;p.rgba.resize(bytes);
        patches_.push_back(std::move(p));bytes_+=bytes;return &patches_.back();
    }
    size_t bytes_=0;
    unsigned long long capacityRejects_=0;
    std::vector<Patch> patches_;
};
}}
#endif
