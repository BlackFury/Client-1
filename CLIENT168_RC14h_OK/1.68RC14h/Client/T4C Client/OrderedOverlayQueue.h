#ifndef T5C_ORDERED_OVERLAY_QUEUE_H
#define T5C_ORDERED_OVERLAY_QUEUE_H
#include <cstddef>

namespace t5c { namespace render {
// Fixed-capacity frame-local tail queue. Entries own retained source data.
// Flush always replays in insertion order, even after an individual failure.
template<class Entry, std::size_t Capacity>
class OrderedOverlayQueue {
public:
    std::size_t Size() const { return size_; }
    const Entry& At(std::size_t i) const { return entries_[i]; }
    template<class Capture>
    bool Append(Capture capture) {
        if (size_ == Capacity || !capture(entries_[size_])) return false;
        ++size_;
        return true;
    }
    template<class Replay>
    bool Flush(Replay replay) {
        bool ok = true;
        for (std::size_t i = 0; i < size_; ++i) {
            if (!replay(entries_[i])) ok = false;
            entries_[i].Reset();
        }
        size_ = 0;
        return ok;
    }
private:
    Entry entries_[Capacity] = {};
    std::size_t size_ = 0;
};
}}
#endif
