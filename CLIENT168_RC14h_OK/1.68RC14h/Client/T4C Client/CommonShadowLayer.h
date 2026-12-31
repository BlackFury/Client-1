#ifndef T5C_COMMON_SHADOW_LAYER_H
#define T5C_COMMON_SHADOW_LAYER_H
#include <cstdint>
#include <cstddef>
#include <vector>
#include <cstring>
#include <algorithm>
#include <utility>
namespace t5c { namespace render {
// Same eight-byte record in Rust. CPU-only reference to the exact original
// prelight pixel and the last legacy shadow write; union, not multiplication.
struct ShadowCell {
    std::uint16_t base=0,expected=0;
    std::uint8_t opacity=0,staticOpacity=0,pad[2]={};
};
static_assert(sizeof(ShadowCell)==8,"common shadow cell ABI");
struct ShadowLayerView {ShadowCell* cells=nullptr;std::size_t count=0;unsigned width=0,height=0;};
class CommonShadowLayer {
public:
    void Reset() {packed.clear();sparse_.clear();visible=overlaps=conflicts=softPixels=nckPixels=0;width_=height_=0;sealed_=false;}
    bool Begin(unsigned w,unsigned h) {
        Reset();
        if(!w||!h||w>2048||h>2048) return false;
        try {
            // The producer retains this dense scratch even when the GPU
            // worker still owns an immutable snapshot. Only touched tiles
            // from the previous frame are reset, not the entire viewport.
            if(scratch_.width!=w || scratch_.height!=h) {
                Scratch next;
                next.width=w;next.height=h;next.cols=(w+Tile-1)/Tile;
                next.cells.resize(static_cast<size_t>(w)*h);
                const size_t n=static_cast<size_t>(next.cols)*((h+Tile-1)/Tile);
                next.marked.assign(n,0);next.dirty.reserve(n);
                scratch_=std::move(next);
            } else {
                for(unsigned tile:scratch_.dirty) {
                    const unsigned x=(tile%scratch_.cols)*Tile,y=(tile/scratch_.cols)*Tile;
                    const unsigned right=(std::min)(x+Tile,w),bottom=(std::min)(y+Tile,h);
                    for(unsigned row=y;row<bottom;++row)
                        std::memset(static_cast<void*>(scratch_.cells.data()+static_cast<size_t>(row)*w+x),0,(right-x)*sizeof(ShadowCell));
                    scratch_.marked[tile]=0;
                }
                scratch_.dirty.clear();
            }
        } catch(...) {return false;}
        width_=w;height_=h;return true;
    }
    bool Active() const {return width_!=0 && height_!=0;}
    // Existing direct writers may use the whole view. Runtime NCK provides
    // a conservative rectangle including the one-pixel mirrored outline.
    ShadowLayerView View() {return ViewRect(0,0,width_,height_);}
    ShadowLayerView ViewRect(long long l,long long t,long long r,long long b) {
        if(!Active() || sealed_) return {};
        MarkRect(l,t,r,b);
        return {scratch_.cells.data(),scratch_.cells.size(),width_,height_};
    }
    // Seal before publishing: compact only nonzero cells from touched tiles.
    // The worker never reads or owns the producer's dense scratch.
    void Seal() {
        if(!Active() || sealed_) return;
        try {
            for(unsigned tile:scratch_.dirty) {
                const unsigned x=(tile%scratch_.cols)*Tile,y=(tile/scratch_.cols)*Tile;
                const unsigned right=(std::min)(x+Tile,width_),bottom=(std::min)(y+Tile,height_);
                for(unsigned row=y;row<bottom;++row) for(unsigned col=x;col<right;++col) {
                    const unsigned i=row*width_+col;
                    const auto& c=scratch_.cells[i];
                    if(c.opacity) sparse_.push_back({i,c});
                }
            }
            sealed_=true;
        } catch(...) {Reset();} // exact CPU shadow remains in the source
    }
    void ReturnScratchTo(CommonShadowLayer& producer) {
        // Called only after snapshot transfer and before publication; sealed
        // records, geometry and statistics stay with the immutable snapshot.
        if(sealed_ || !Active()) std::swap(scratch_,producer.scratch_);
    }
    static unsigned Read(const unsigned char* p) {return p[0]|(static_cast<unsigned>(p[1])<<8);}
    // All bounds and source lengths checked before indexing.
    bool Rect(unsigned x,unsigned y,unsigned w,unsigned h) const {
        return Active() && !sealed_ && w && h && x<=width_ && y<=height_ && w<=width_-x && h<=height_-y;
    }
    void Record(unsigned x,unsigned y,unsigned before,unsigned after,unsigned alpha,bool dynamic) {
        if(alpha==0 || alpha>255 || !Rect(x,y,1,1)) return;
        MarkRect(x,y,static_cast<long long>(x)+1,static_cast<long long>(y)+1);
        auto& c=scratch_.cells[static_cast<std::size_t>(y)*width_+x];
        if(!c.opacity || c.expected!=before) {c.base=static_cast<std::uint16_t>(before);c.opacity=c.staticOpacity=0;c.pad[0]=0;}
        else ++overlaps;
        if(!dynamic && alpha>c.staticOpacity) c.staticOpacity=static_cast<std::uint8_t>(alpha);
        if(alpha>c.opacity) c.opacity=static_cast<std::uint8_t>(alpha);
        c.expected=static_cast<std::uint16_t>(after);++softPixels;
    }
    // A genuine later opaque write hides the shadow even if it happens to
    // have the same RGB565 value as the expected darkened pixel.
    void Occlude(unsigned x,unsigned y,unsigned w,unsigned h,const unsigned char* pixels=nullptr,
                 std::size_t len=0,bool keyed=false,unsigned low=0,unsigned high=0) {
        if(!Rect(x,y,w,h)) return;
        const bool known=pixels && len==static_cast<std::size_t>(w)*h*2;
        for(unsigned j=0;j<h;++j) for(unsigned i=0;i<w;++i) {
            auto& c=scratch_.cells[static_cast<std::size_t>(y+j)*width_+x+i];
            if(!c.opacity) continue;
            if(known&&keyed) {const auto v=Read(pixels+2*(static_cast<std::size_t>(j)*w+i));if(v>=low&&v<=high) continue;}
            c.opacity=c.staticOpacity=0;c.pad[0]=0;
        }
    }
    bool Intersects(unsigned x,unsigned y,unsigned w,unsigned h) const {
        if(!Rect(x,y,w,h)) return false;
        for(unsigned j=0;j<h;++j) for(unsigned i=0;i<w;++i)
            if(scratch_.cells[static_cast<std::size_t>(y+j)*width_+x+i].opacity) return true;
        return false;
    }
    // Black sprites use their original nominal alpha; for gray shadow
    // artwork retain the measured reduction instead of inventing color.
    static unsigned SoftOpacity(unsigned from,unsigned to,unsigned ink,unsigned nominal) {
        if (ink==0) return nominal>255?255:nominal;
        unsigned r=(from>>11)&31,g=(from>>5)&63,b=from&31;
        unsigned rr=(to>>11)&31,gg=(to>>5)&63,bb=to&31;
        // A colored/highlight sprite is not a black shadow.
        if(rr>r||gg>g||bb>b) return 0;
        const unsigned sum=r*2+g+b*2, dark=(r-rr)*2+(g-gg)+(b-bb)*2;
        if(!sum||!dark) return 0;
        const unsigned a=(dark*255+sum/2)/sum;
        return a>nominal?nominal:a;
    }
    void Finish(const std::vector<unsigned char>& original,unsigned w,unsigned h) {
        packed.clear();visible=conflicts=nckPixels=0;
        if(!Active()||w!=width_||h!=height_||original.size()!=static_cast<size_t>(w)*h*2) return;
        if(!sealed_) Seal();
        if(sparse_.empty()) return;
        try {packed.resize(static_cast<size_t>(w)*h*4,0);} catch(...) {return;}
        for(const auto& item:sparse_) {
            const size_t i=item.index;
            const auto& c=item.cell;
            if(Read(original.data()+2*i)!=c.expected) {++conflicts;continue;}
            auto* p=packed.data()+4*i;p[0]=static_cast<unsigned char>(c.base);
            p[1]=static_cast<unsigned char>(c.base>>8);p[2]=c.opacity;p[3]=c.staticOpacity;++visible;
            if(c.pad[0]&1) ++nckPixels;
            if(c.pad[0]&2) ++overlaps;
        }
        if(!visible) packed.clear();
    }
    std::vector<unsigned char> packed;
    unsigned visible=0,overlaps=0,conflicts=0,softPixels=0,nckPixels=0;
private:
    enum : unsigned {Tile=32};
    struct SparseCell {unsigned index;ShadowCell cell;};
    struct Scratch {
        std::vector<ShadowCell> cells;
        std::vector<unsigned char> marked;
        std::vector<unsigned> dirty;
        unsigned width=0,height=0,cols=0;
    } scratch_;
    void MarkRect(long long l,long long t,long long r,long long b) {
        l=(std::max)(0LL,l);t=(std::max)(0LL,t);
        r=(std::min)(static_cast<long long>(width_),r);b=(std::min)(static_cast<long long>(height_),b);
        if(l>=r || t>=b) return;
        for(unsigned y=static_cast<unsigned>(t)/Tile;y<=static_cast<unsigned>(b-1)/Tile;++y)
            for(unsigned x=static_cast<unsigned>(l)/Tile;x<=static_cast<unsigned>(r-1)/Tile;++x) {
                const unsigned id=y*scratch_.cols+x;
                if(!scratch_.marked[id]) {scratch_.marked[id]=1;scratch_.dirty.push_back(id);}
            }
    }
    std::vector<SparseCell> sparse_;
    bool sealed_=false;
    unsigned width_=0,height_=0;
};
}}
#endif
