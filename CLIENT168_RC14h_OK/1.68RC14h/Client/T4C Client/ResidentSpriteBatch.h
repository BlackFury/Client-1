#ifndef T5C_RESIDENT_SPRITE_BATCH_H
#define T5C_RESIDENT_SPRITE_BATCH_H
#include <cstddef>
#include <cstdint>
#include <vector>

// Portable and independently tested. A sprite mask is RGBA8 from the
// original NCK runs, not a crop of the already-rendered CPU world.
namespace t5c { namespace render {
struct ResidentSpriteDraw {
    std::uint32_t offsetWords,x,y,width,height;
};
static_assert(sizeof(ResidentSpriteDraw)==20,"resident sprite ABI");

class ResidentSpriteBatch {
public:
    enum : unsigned { MaxDraws=16, MaxAttempts=24, MaxSide=2048, MaxSprite=512,
                      MaxBytes=4*1024*1024, Conflict=255 };
    void Reset(unsigned w=0,unsigned h=0) {
        width_=w;height_=h;draws.clear();pixels.clear();owners.clear();
        attempts=normal=mirror=owned=conflicts=overlaps=0;sealed_=false;decodeUs=prepareUs=0;
    }
    bool BeginAttempt() {
        if (sealed_ || !width_ || !height_ || width_>MaxSide || height_>MaxSide ||
            draws.size()>=MaxDraws || attempts>=MaxAttempts || pixels.size()>=MaxBytes) return false;
        ++attempts;return true;
    }
    bool Append(const unsigned char* mask,std::size_t len,unsigned x,unsigned y,unsigned w,unsigned h,bool mirrored) {
        if (sealed_ || !mask || !w || !h || w>MaxSprite || h>MaxSprite || x>width_ || y>height_ ||
            w>width_-x || h>height_-y || len!=static_cast<std::size_t>(w)*h*4 ||
            draws.size()>=MaxDraws || len>MaxBytes-pixels.size()) return false;
        const auto old=pixels.size();
        try {
            pixels.insert(pixels.end(),mask,mask+len);
            draws.push_back({static_cast<std::uint32_t>(old/4),x,y,w,h});
        } catch (...) {
            pixels.resize(old);
            return false;
        }
        if (mirrored) ++mirror;else ++normal;
        return true;
    }

    // Work back-to-front to preserve the last selected write. A subsequent
    // unobserved CPU writer may have changed a pixel: leave that pixel intact.
    // Only the copied prelight upload is cleared; the live CPU surface, its
    // lighting reference, and the complete final fallback remain untouched.
    bool Prepare(std::vector<unsigned char>& source,unsigned w,unsigned h) {
        sealed_=true;owned=conflicts=overlaps=0;owners.clear();
        if (draws.empty() || w!=width_ || h!=height_ ||
            source.size()!=static_cast<std::size_t>(w)*h*2) return false;
        try { owners.assign(static_cast<std::size_t>(w)*h,0); }
        catch (...) { return false; }
        for (std::size_t j=draws.size();j>0;--j) {
            const auto& d=draws[j-1];
            for (unsigned y=0;y<d.height;++y) for (unsigned x=0;x<d.width;++x) {
                const auto* p=pixels.data()+4*(static_cast<std::size_t>(d.offsetWords)+y*d.width+x);
                if (p[3]!=255) continue; // only actual opaque NCK writes
                const auto at=static_cast<std::size_t>(d.y+y)*w+d.x+x;
                if (owners[at]) {++overlaps;continue;}
                const unsigned expected=((p[0]>>3)<<11)|((p[1]>>2)<<5)|(p[2]>>3);
                const unsigned actual=source[at*2]|(static_cast<unsigned>(source[at*2+1])<<8);
                if (actual!=expected) {owners[at]=Conflict;++conflicts;continue;}
                owners[at]=static_cast<unsigned char>(j);
                source[at*2]=source[at*2+1]=0;
                ++owned;
            }
        }
        for (auto& owner:owners) if (owner==Conflict) owner=0;
        if (!owned) {owners.clear();return false;}
        return true;
    }
    std::vector<ResidentSpriteDraw> draws;
    std::vector<unsigned char> pixels,owners;
    unsigned attempts=0,normal=0,mirror=0,owned=0,conflicts=0,overlaps=0;
    unsigned long long decodeUs=0,prepareUs=0;
private:
    unsigned width_=0,height_=0;
    bool sealed_=false;
};
}}
#endif
