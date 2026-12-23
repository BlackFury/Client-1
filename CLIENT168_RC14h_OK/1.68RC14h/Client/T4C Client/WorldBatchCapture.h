#ifndef T5C_WORLD_BATCH_CAPTURE_H
#define T5C_WORLD_BATCH_CAPTURE_H
#include "WorldProbeAbi.h"
#include <vector>
#include <utility>
#include <algorithm>
namespace t5c { namespace world_capture {

// Deliberately conservative: consecutive eligible draws can share a batch
// only if the entire visible pre-light frame between them is unchanged.
// Hidden CPU writers (GDI, effects, etc.) therefore form a real barrier.
struct Batch {
    std::vector<unsigned char> before,after,pixels;
    std::vector<t5c::render::WorldMixedProbeDraw> draws;
    unsigned NckCount() const {
        unsigned n=0;for(const auto& d:draws) if(d.format==1) ++n;return n;
    }
    unsigned OverlapPairs() const {
        unsigned n=0;
        for (std::size_t i=0;i<draws.size();++i)
            for (std::size_t j=0;j<i;++j) {
                const auto& a=draws[i];const auto& b=draws[j];
                if (a.x<b.x+b.width && b.x<a.x+a.width &&
                    a.y<b.y+b.height && b.y<a.y+a.height) ++n;
            }
        return n;
    }
};
class BatchCapture {
public:
    enum : unsigned { MaxSide=2048, MaxSprite=512, MaxDraws=8, MaxAttempts=16 };
    void SetSize(unsigned w,unsigned h) { width_=w;height_=h; }
    bool ValidSize() const { return width_ && height_ && width_<=MaxSide && height_<=MaxSide; }
    bool CanAttempt() const { return ValidSize() && attempts_<MaxAttempts; }
    bool BeginAttempt() {
        if (!CanAttempt()) return false;
        ++attempts_;return true;
    }
    void Reject() { ++rejected_; Seal(); }
    bool Add(std::vector<unsigned char> before,std::vector<unsigned char> after,
             std::vector<unsigned char> sprite,t5c::render::WorldMixedProbeDraw draw) {
        if (!ValidSize()) { Reject();return false; }
        const auto frameLen=static_cast<std::size_t>(width_)*height_*2;
        if (before.size()!=frameLen || after.size()!=frameLen ||
            !draw.width || !draw.height || draw.width>MaxSprite || draw.height>MaxSprite ||
            draw.x>width_ || draw.width>width_-draw.x || draw.y>height_ || draw.height>height_-draw.y ||
            draw.format>1 || draw.keyed>1 || (draw.format==1 && (draw.keyed || draw.flags>15)) ||
            (draw.format==0 && (draw.flags || draw.shadowWrites)) ||
            sprite.size()!=static_cast<std::size_t>(draw.width)*draw.height*(draw.format==1?4:2)) {
            Reject();return false;
        }
        // Full visible frame comparison, not a pointer identity or a digest.
        // Overlap ordering remains exact even for writes outside the next rect.
        if (!active_.draws.empty() && before!=active_.after) {
            ++barriers_;Seal();
        }
        if (ActiveSize()>=MaxDraws) Seal();
        if (active_.draws.empty()) active_.before=std::move(before);
        draw.offset=static_cast<std::uint32_t>(active_.pixels.size());
        draw.length=static_cast<std::uint32_t>(sprite.size());
        active_.pixels.insert(active_.pixels.end(),sprite.begin(),sprite.end());
        active_.draws.push_back(draw);
        active_.after=std::move(after);
        ++captured_;
        return true;
    }
    // Called after all world passes. On ties prefer an overlapping run.
    const Batch& Best() const {
        if (Better(active_,best_)) return active_;
        return best_;
    }
    unsigned Attempts() const {return attempts_;}
    unsigned Captured() const {return captured_;}
    unsigned Barriers() const {return barriers_;}
    unsigned Rejected() const {return rejected_;}
private:
    std::size_t ActiveSize() const {return active_.draws.size();}
    static bool Better(const Batch& a,const Batch& b) {
        if ((a.NckCount()!=0)!=(b.NckCount()!=0)) return a.NckCount()!=0;
        return a.draws.size()>b.draws.size() ||
            (a.draws.size()==b.draws.size() && a.OverlapPairs()>b.OverlapPairs());
    }
    void Seal() {
        if (Better(active_,best_)) best_=std::move(active_);
        active_=Batch{};
    }
    unsigned width_=0,height_=0,attempts_=0,captured_=0,barriers_=0,rejected_=0;
    Batch active_,best_;
};
}}
#endif
