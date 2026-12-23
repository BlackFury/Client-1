#ifndef T5C_MOTION_CAPTURE_H
#define T5C_MOTION_CAPTURE_H

#include <cstdint>
#include <array>
#include "RenderLaunch.h"

namespace t5c { namespace render {
inline bool MotionEnabled() {
    static const bool enabled=!EnvEquals("T5C_WORLD_INTERPOLATION","0") &&
        !EnvEquals("T5C_HIGH_REFRESH","0");
    return enabled;
}
// Exact Sprite3D anchor and conservative actual V2Sprite clip bounds.
// No object pointer is retained across updates. All coordinates are logical pixels.
struct MotionActor {
    std::uint32_t id,type;
    std::int32_t x,y,left,top,right,bottom;
    std::uint32_t ambiguous;
};
static_assert(sizeof(MotionActor)==36,"motion actor ABI");
struct MotionFrame {
    enum : unsigned { MaxActors=128 };
    std::array<MotionActor,MaxActors> actors={};
    unsigned count=0;
    std::uint32_t sequence=0,world=0;
    std::int32_t cameraX=0,cameraY=0;
    std::uint64_t time=0;
    bool recording=false,ready=false;
    void Reset() {++sequence;count=0;recording=false;ready=false;}
    void Camera(unsigned map,int x,int y,std::uint64_t now) {
        world=map;cameraX=x;cameraY=y;time=now;recording=true;
    }
    void Complete() {ready=recording;recording=false;}
    void Record(unsigned id,unsigned type,int x,int y,int left,int top,int right,int bottom) {
        if (!recording || !id || left>=right || top>=bottom) return;
        for (unsigned i=0;i<count;++i) {
            auto& a=actors[i];
            if (a.id!=id) continue;
            // Composite body parts at a shared anchor can be merged; a sprite
            // drawn more than once at different anchors has no unique motion.
            if (a.type!=type || a.x!=x || a.y!=y) a.ambiguous=1;
            if (left<a.left) a.left=left;
            if (top<a.top) a.top=top;
            if (right>a.right) a.right=right;
            if (bottom>a.bottom) a.bottom=bottom;
            return;
        }
        if (count<MaxActors) actors[count++]={id,type,x,y,left,top,right,bottom,0};
    }
};
inline MotionFrame& WorldMotion() {
    static thread_local MotionFrame frame;
    return frame;
}
struct ActorAnchor {
    unsigned id=0,type=0;
    int x=0,y=0;
};
inline ActorAnchor& ActiveActorAnchor() {
    static thread_local ActorAnchor actor;
    return actor;
}
class ActorMotionScope {
    ActorAnchor previous_;
public:
    ActorMotionScope(unsigned id,unsigned type,int x,int y):previous_(ActiveActorAnchor()) {
        ActiveActorAnchor()={id,type,x,y};
    }
    ~ActorMotionScope() {ActiveActorAnchor()=previous_;}
    ActorMotionScope(const ActorMotionScope&)=delete;
    ActorMotionScope& operator=(const ActorMotionScope&)=delete;
};
}}
#endif
