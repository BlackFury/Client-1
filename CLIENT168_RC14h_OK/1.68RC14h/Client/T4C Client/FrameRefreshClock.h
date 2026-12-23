#ifndef T5C_FRAME_REFRESH_CLOCK_H
#define T5C_FRAME_REFRESH_CLOCK_H
#include <cstdint>
namespace t5c { namespace render {
class FrameRefreshClock {
    std::uint32_t last_=0, budget_=5;
    bool ready_=false, attempted_=false;
public:
    void BeginWorld(std::uint32_t now,bool ready) {
        // A single hiccup must not permanently suppress independent presents.
        // Recover gradually on frames where the old budget prevented a probe.
        if (ready_ && !attempted_ && budget_>5)
            budget_=(budget_-5>4)?budget_-4:5;
        last_=now;ready_=ready;attempted_=false;
    }
    bool Due(std::uint32_t now,std::uint32_t worldStart,std::uint32_t legacyWait) const {
        const auto elapsed=now-worldStart;
        return ready_ && elapsed<=legacyWait && now-last_>=8 &&
            legacyWait-elapsed>=budget_+2;
    }
    std::uint32_t IdleSleep(std::uint32_t now,std::uint32_t worldStart,
                            std::uint32_t legacyWait,bool enabled) const {
        if (!enabled || !ready_) return 5;
        const auto elapsed=now-worldStart;
        if (elapsed>=legacyWait || legacyWait-elapsed<=5) return 1;
        const auto since=now-last_;
        if (since<8 && 8-since<5 && legacyWait-elapsed>=budget_+2+8-since)
            return 8-since;
        return 5;
    }
    void Complete(std::uint32_t start,std::uint32_t end,bool ok) {
        last_=end;attempted_=true;
        const auto duration=end-start;
        // Reserve measured present time; cap anomalous stalls and decay on idle.
        budget_=duration>=38?40:(duration+2>5?duration+2:5);
        if (!ok) ready_=false;
    }
    std::uint32_t Budget() const { return budget_; }
};
}}
#endif
