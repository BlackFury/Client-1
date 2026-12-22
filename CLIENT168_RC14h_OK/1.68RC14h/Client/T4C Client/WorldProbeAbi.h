#ifndef T5C_WORLD_PROBE_ABI_H
#define T5C_WORLD_PROBE_ABI_H
#include <cstddef>
namespace t5c { namespace render {
struct WorldProbeResult { unsigned mismatches, cpuChanged, transparent; };
static_assert(sizeof(WorldProbeResult)==12,"world probe ABI");
bool ProbeWorldRgb565(const unsigned char* before,const unsigned char* sprite,const unsigned char* after,
    std::size_t len,unsigned width,unsigned height,bool keyed,unsigned low,unsigned high,WorldProbeResult& result);
}}
#endif
