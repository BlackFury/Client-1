#ifndef T5C_DYNAMIC_VIEW_GATE_H
#define T5C_DYNAMIC_VIEW_GATE_H
#include <mutex>
#include "RenderLaunch.h"
namespace t5c { namespace render {
inline bool DynamicViewEnabled() {
    static const bool enabled=ReadLaunchOptions().nativeView && !EnvEquals("T5C_DYNAMIC_VIEW","0");
    return enabled;
}
inline std::mutex& DynamicViewGate() { static std::mutex gate; return gate; }
}}
#endif
