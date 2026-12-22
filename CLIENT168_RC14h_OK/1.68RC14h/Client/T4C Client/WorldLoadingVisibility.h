#ifndef T5C_WORLD_LOADING_VISIBILITY_H
#define T5C_WORLD_LOADING_VISIBILITY_H

#include <atomic>
#include <cstdint>

namespace t5c { namespace render {

// Initial character-to-world transition only. The first successful image
// presentation starts the visibility budget; the packet thread can redraw it
// without extending the budget. The draw thread waits outside game locks.
// A missing image must never delay entry. Timestamps are monotonic milliseconds.
class WorldLoadingVisibility {
public:
    static constexpr std::uint64_t MinimumMs = 1000;

    void Reset() { first_.store(0); }
    void MarkPresented(std::uint64_t now) {
        std::uint64_t expected = 0;
        first_.compare_exchange_strong(expected, now + 1);
    }
    std::uint64_t RemainingMs(std::uint64_t now) const {
        const auto first = first_.load();
        if (!first) return 0;
        if (now < first - 1) return MinimumMs;
        const auto elapsed = now - (first - 1);
        return elapsed >= MinimumMs ? 0 : MinimumMs - elapsed;
    }
    bool Finish() { return first_.exchange(0) != 0; }

private:
    // Zero = no visible image; offset by one so tick zero is valid.
    std::atomic<std::uint64_t> first_{0};
};

inline WorldLoadingVisibility& WorldLoading() {
    static WorldLoadingVisibility visibility;
    return visibility;
}

}} // namespace t5c::render
#endif
