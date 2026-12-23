#ifndef T5C_FRAME_REFRESH_CLOCK_H
#define T5C_FRAME_REFRESH_CLOCK_H
#include <cstdint>
namespace t5c { namespace render {
class FrameRefreshClock {
    std::uint32_t last_=0, budget_=5;
    bool ready_=false;
public:
    void BeginWorld(std::uint32_t now,bool ready) {last_=now;ready_=ready;}
    bool Due(std::uint32_t now,std::uint32_t worldStart,std::uint32_t legacyWait) const {
        const auto elapsed=now-worldStart;
        return ready_ && elapsed<=legacyWait && now-last_>=8 &&
            legacyWait-elapsed>=budget_+2;
    }
    void Complete(std::uint32_t start,std::uint32_t end,bool ok) {
        last_=end;
        const auto duration=end-start;
        // A slow/blocking GPU refresh cannot keep stealing world time.
        budget_=duration>100?100:(duration+2>5?duration+2:5);
        if (!ok) ready_=false;
    }
};
}}
#endif
