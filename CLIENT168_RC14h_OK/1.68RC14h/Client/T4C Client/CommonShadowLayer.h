#ifndef T5C_COMMON_SHADOW_LAYER_H
#define T5C_COMMON_SHADOW_LAYER_H
#include <cstdint>
#include <cstddef>
#include <vector>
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
    void Reset() {cells_.clear();packed.clear();visible=overlaps=conflicts=softPixels=nckPixels=0;width_=height_=0;}
    bool Begin(unsigned w,unsigned h) {
        Reset();
        if(!w||!h||w>2048||h>2048) return false;
        try {cells_.resize(static_cast<std::size_t>(w)*h);} catch(...) {return false;}
        width_=w;height_=h;return true;
    }
    bool Active() const {return !cells_.empty();}
    ShadowLayerView View() {return {cells_.data(),cells_.size(),width_,height_};}
    static unsigned Read(const unsigned char* p) {return p[0]|(static_cast<unsigned>(p[1])<<8);}
    // All bounds and source lengths checked before indexing.
    bool Rect(unsigned x,unsigned y,unsigned w,unsigned h) const {
        return Active() && w && h && x<=width_ && y<=height_ && w<=width_-x && h<=height_-y;
    }
    void Record(unsigned x,unsigned y,unsigned before,unsigned after,unsigned alpha,bool dynamic) {
        if(alpha==0 || alpha>255 || !Rect(x,y,1,1)) return;
        auto& c=cells_[static_cast<std::size_t>(y)*width_+x];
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
            auto& c=cells_[static_cast<std::size_t>(y+j)*width_+x+i];
            if(!c.opacity) continue;
            if(known&&keyed) {const auto v=Read(pixels+2*(static_cast<std::size_t>(j)*w+i));if(v>=low&&v<=high) continue;}
            c.opacity=c.staticOpacity=0;c.pad[0]=0;
        }
    }
    bool Intersects(unsigned x,unsigned y,unsigned w,unsigned h) const {
        if(!Rect(x,y,w,h)) return false;
        for(unsigned j=0;j<h;++j) for(unsigned i=0;i<w;++i)
            if(cells_[static_cast<std::size_t>(y+j)*width_+x+i].opacity) return true;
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
        if(!Active()||w!=width_||h!=height_||original.size()!=cells_.size()*2) return;
        // Separate GPU texture: unshadowed RGB565 + total/static opacity.
        // Leave the original CPU reference completely untouched.
        try {packed.resize(cells_.size()*4,0);} catch(...) {return;}
        for(std::size_t i=0;i<cells_.size();++i) {
            const auto& c=cells_[i];if(!c.opacity) continue;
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
    std::vector<ShadowCell> cells_;
    unsigned width_=0,height_=0;
};
}}
#endif
