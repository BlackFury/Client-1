#ifndef T5C_DYNAMIC_VIEW_GATE_H
#define T5C_DYNAMIC_VIEW_GATE_H
#include <mutex>
#include "RenderLaunch.h"
namespace t5c { namespace render {
inline bool DynamicViewEnabled() {
    // The HD, debug and ordinary launchers all use the same wgpu window.
    // The native-view switch still controls the *initial* large resolution.
    // Live adaptation now runs for every wgpu launch, unless opted out.
    static const bool enabled=ReadLaunchOptions().wgpu && !EnvEquals("T5C_DYNAMIC_VIEW","0");
    return enabled;
}
inline std::mutex& DynamicViewGate() { static std::mutex gate; return gate; }
}}
#endif
