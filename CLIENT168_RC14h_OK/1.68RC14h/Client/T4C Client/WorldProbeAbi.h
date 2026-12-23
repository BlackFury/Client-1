#ifndef T5C_WORLD_PROBE_ABI_H
#define T5C_WORLD_PROBE_ABI_H
#include <cstddef>
#include <cstdint>
namespace t5c { namespace render {
struct WorldProbeResult { std::uint32_t mismatches, cpuChanged, transparent; };
struct WorldProbeDraw {
    std::uint32_t offset,length,width,height,x,y,keyed,low,high;
};
// Explicit mixed stream: format 0 = RGB565, 1 = RGBA8 NCK coverage.
struct WorldMixedProbeDraw {
    std::uint32_t offset,length,width,height,x,y,format,keyed,low,high,flags,shadowWrites;
};
static_assert(sizeof(WorldMixedProbeDraw)==48,"mixed world probe draw ABI");
static_assert(sizeof(WorldProbeResult)==12,"world probe result ABI");
static_assert(sizeof(WorldProbeDraw)==36,"world probe draw ABI");
// Original single-sprite ABI stays available for older clients.
bool ProbeWorldRgb565(const unsigned char* before,const unsigned char* sprite,const unsigned char* after,
    std::size_t len,unsigned width,unsigned height,bool keyed,unsigned low,unsigned high,WorldProbeResult& result);
// Entire immutable CPU reference frame and an ordered, bounded packed sprite stream.
bool ProbeWorldBatchRgb565(const unsigned char* before,const unsigned char* after,std::size_t frameLen,
    const unsigned char* pixels,std::size_t pixelLen,const WorldProbeDraw* draws,unsigned count,
    unsigned width,unsigned height,WorldProbeResult& result);
bool ProbeWorldMixedRgb565(const unsigned char* before,const unsigned char* after,std::size_t frameLen,
    const unsigned char* pixels,std::size_t pixelLen,const WorldMixedProbeDraw* draws,unsigned count,
    unsigned width,unsigned height,WorldProbeResult& result);
int ComposeWorldNckPatchRgb565(const unsigned char* before,std::size_t frameLen,
    const unsigned char* mask,std::size_t maskLen,unsigned char* output,std::size_t outputLen,unsigned width,unsigned height);
}}
#endif
