#ifndef T5C_WORLD_CAPTURE_ABI_H
#define T5C_WORLD_CAPTURE_ABI_H
#include <cstdint>

#ifdef _WIN32
#define T5C_WORLD_CALL __cdecl
#else
#define T5C_WORLD_CALL
#endif
namespace t5c { namespace world_capture {
enum Phase : std::uint32_t {
    Terrain=0, Water, Animated, Selection, Shadow, Objects, Overlap,
    Weather, Lighting, PostLight, PhaseCount
};
enum Target : std::uint32_t { PreLight=1, BackBuffer=2, Other=3 };
enum GeometryFlags : std::uint32_t { HasClip=1, HasWrap=2, SemiTransparent=4 };
// Value-only metadata: no asset, surface, RECT or object pointers cross the ABI.
// nameTag is diagnostic only, never a texture/cache identity.
struct Command {
    std::uint32_t comp, width, height, transparency, transColor, fx, alpha, target, geometryFlags, nameTag;
    std::int32_t x,y,offX,offY;
    std::int32_t clip[4],wrap[4];
};
struct Summary {
    std::uint32_t width,height,completed,seen,retained,dropped,phaseMask,badPhases;
    std::uint32_t raw,nck,other,preLight,backBuffer,otherTarget;
    std::uint32_t basicRaw,basicNck,mirrored,wrapped,special,clippedOut,named;
    std::uint32_t phaseCounts[PhaseCount];
    std::uint32_t digest;
};
static_assert(sizeof(Command)==88, "Rust world command ABI");
static_assert(sizeof(Summary)==128, "Rust world summary ABI");
}}
extern "C" {
void* T5C_WORLD_CALL t5c_world_capture_begin(std::uint32_t width,std::uint32_t height);
int T5C_WORLD_CALL t5c_world_capture_phase(void* handle,std::uint32_t phase);
int T5C_WORLD_CALL t5c_world_capture_record(void* handle,const t5c::world_capture::Command* command);
int T5C_WORLD_CALL t5c_world_capture_finish(void* handle,std::uint32_t complete,t5c::world_capture::Summary* summary);
}
#endif
