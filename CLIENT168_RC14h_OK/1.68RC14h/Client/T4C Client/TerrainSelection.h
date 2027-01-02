#ifndef T5C_TERRAIN_SELECTION_H
#define T5C_TERRAIN_SELECTION_H
#include "TerrainBenchCache.h"
#include "ResidentSpriteBatch.h"
#include <tuple>
#include <chrono>

namespace t5c { namespace terrain_bench {
// Terrain has its own reservation. Every already-certified cache placement
// can be submitted without borrowing any of the 32 dynamic slots.
static_assert(static_cast<unsigned>(t5c::render::ResidentSpriteBatch::MaxTerrainDraws)>=static_cast<unsigned>(MaxPlacements),
              "visible terrain budget cannot be smaller than cache placement budget");
using Batch=t5c::render::ResidentSpriteBatch;
struct Candidate {
    const Patch* patch=nullptr;
    Rect dst;
    unsigned count=0;
    bool full=false;
};
inline const char* RejectName(Batch::TerrainReject reason) {
    switch(reason) {
        case Batch::TerrainReject::Limit:return "record-limit";
        case Batch::TerrainReject::Bytes:return "mask-bytes";
        case Batch::TerrainReject::Invalid:return "geometry-or-order";
        case Batch::TerrainReject::Allocation:return "allocation";
        default:return "none";
    }
}
// Selection is in deterministic physical geometry order, independent of
// the order in which the circular assembly happened to insert fragments.
// Certified cache ownership is disjoint; its per-cell RGB565/masks retain
// the legacy draw order rather than inferring coverage from equal colors.
template<class Report>
Batch::TerrainSelectionStats SelectTerrain(const Cache& cache,Rect source,Rect destination,Rect frame,
                                          Batch& batch,unsigned limit,Report reject) {
    using Clock=std::chrono::steady_clock;
    const auto start=Clock::now();
    Batch::TerrainSelectionStats stats;
    stats.limitUsed=(std::min)(limit,static_cast<unsigned>(Batch::MaxTerrainDraws));
    if(!source.valid() || !destination.valid() || source.r-source.l!=destination.r-destination.l ||
       source.b-source.t!=destination.b-destination.t) return stats;
    const int dx=destination.l-source.l,dy=destination.t-source.t;
    static thread_local std::vector<Candidate> candidates;
    candidates.clear();candidates.reserve(cache.Patches().size());
    for(const auto& patch:cache.Patches()) {
        auto r=Intersection(source,patch.Bounds());if(!r.valid()) continue;
        r=Intersection(frame,{r.l+dx,r.t+dy,r.r+dx,r.b+dy});if(!r.valid()) continue;
        const unsigned w=r.r-r.l,h=r.b-r.t;
        const bool full=r.l-dx==patch.x && r.t-dy==patch.y && w==patch.width && h==patch.height;
        unsigned count=patch.count;
        if(!full) {
            count=0;
            for(int y=r.t;y<r.b;++y) for(int x=r.l;x<r.r;++x) if(patch.Pixel(x-dx,y-dy)[3]) ++count;
        }
        if(count) candidates.push_back({&patch,r,count,full});
    }
    std::sort(candidates.begin(),candidates.end(),[](const Candidate& a,const Candidate& b) {
        const auto& p=*a.patch;const auto& q=*b.patch;
        return std::tie(a.dst.t,a.dst.l,a.dst.b,a.dst.r,p.name,p.x,p.y,p.width,p.height,p.mirror)<
               std::tie(b.dst.t,b.dst.l,b.dst.b,b.dst.r,q.name,q.x,q.y,q.width,q.height,q.mirror);
    });
    stats.eligible=static_cast<unsigned>(candidates.size());
    static thread_local std::vector<unsigned char> mask;
    for(const auto& item:candidates) {
        const auto& patch=*item.patch;const auto& r=item.dst;
        const unsigned w=r.r-r.l,h=r.b-r.t;
        const size_t length=static_cast<size_t>(w)*h*4;
        const unsigned cropX=r.l-dx-patch.x,cropY=r.t-dy-patch.y;
        Batch::TerrainReject reason=Batch::TerrainReject::None;
        if(stats.retained>=stats.limitUsed) reason=Batch::TerrainReject::Limit;
        else if(length>Batch::MaxTerrainBytes-stats.maskBytes) reason=Batch::TerrainReject::Bytes;
        else {
            const unsigned char* data=patch.rgba.data();
            if(!item.full) {
                mask.resize(length);
                for(unsigned yy=0;yy<h;++yy)
                    std::copy_n(patch.Pixel(r.l-dx,r.t-dy+yy),static_cast<size_t>(w)*4,mask.data()+static_cast<size_t>(yy)*w*4);
                data=mask.data();
            }
            reason=batch.AppendTerrainDetailed(data,length,r.l,r.t,w,h,stats.limitUsed);
        }
        if(reason==Batch::TerrainReject::None) {
            batch.SetLastAsset(patch.name,patch.width,patch.height,cropX,cropY,patch.mirror);
            ++stats.retained;stats.pixels+=item.count;stats.maskBytes+=static_cast<unsigned>(length);
            if(batch.drawAssets[batch.draws.size()-1].name.empty()) {
                ++stats.metadata;reject(item,cropX,cropY,"metadata");
            }
        } else {
            if(reason==Batch::TerrainReject::Limit) ++stats.limit;
            else if(reason==Batch::TerrainReject::Bytes) ++stats.bytes;
            else if(reason==Batch::TerrainReject::Invalid) ++stats.invalid;
            else ++stats.allocation;
            reject(item,cropX,cropY,RejectName(reason));
        }
    }
    stats.buildUs=static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count());
    return stats;
}
}}
#endif
