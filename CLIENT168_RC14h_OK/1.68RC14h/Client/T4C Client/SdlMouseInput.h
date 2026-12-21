#ifndef T5C_SDL_MOUSE_INPUT_H
#define T5C_SDL_MOUSE_INPUT_H
#include <windows.h>
#include <atomic>
#include <cmath>
#include <mutex>

namespace t5c { namespace platform {

// SDL reports logical left/right buttons on Windows. The historical game
// applies its own SM_SWAPBUTTON handling, so publish physical button bits
// to the mouse worker and preserve its existing UI semantics.
struct MouseSnapshot {
    LONG x = 0, y = 0;          // desktop coordinates, like GetCursorPos
    unsigned buttons = 0;       // bit 0 left, 1 right, 2 middle, 3 X1
    int wheel = 0;              // complete vertical detents (SDL sign)
    bool focused = false;
};

inline unsigned PhysicalMouseButtons(unsigned logical, bool swapped) {
    return swapped ? (logical & ~3u) | ((logical & 1u) << 1) | ((logical & 2u) >> 1) : logical;
}

// One SDL owner-thread producer, one legacy mouse worker consumer. Never
// invoke SDL or the game/UI while holding the queue mutex. Motion is coalesced;
// button transitions and wheel detents are retained in order.
class SdlMouseInput final {
public:
    bool Active() const { return active_.load(std::memory_order_acquire); }
    void Start(bool swapped) {
        std::lock_guard<std::mutex> guard(lock_);
        swapped_ = swapped;
        latest_ = {};
        logical_ = suppressed_ = 0;
        fraction_ = 0;
        head_ = count_ = 0;
        active_.store(true, std::memory_order_release);
    }
    void Stop() {
        std::lock_guard<std::mutex> guard(lock_);
        active_.store(false, std::memory_order_release);
        latest_ = {};
        logical_ = suppressed_ = 0;
        fraction_ = 0;
        head_ = count_ = 0;
    }
    void Focus(bool focused, unsigned globalButtons, LONG x, LONG y) {
        std::lock_guard<std::mutex> guard(lock_);
        if (!Active()) return;
        if (latest_.focused == focused) return;
        latest_ = {};
        latest_.x = x; latest_.y = y; latest_.focused = focused;
        logical_ = 0;
        // Do not turn buttons held outside the game into fresh presses when
        // the game is activated. They become eligible after release.
        suppressed_ = focused ? globalButtons & 15u : 0;
        fraction_ = 0;
        head_ = count_ = 0;
    }
    void Global(unsigned logical, LONG x, LONG y) {
        std::lock_guard<std::mutex> guard(lock_);
        if (!Active()) return;
        latest_.x = x; latest_.y = y;
        if (!latest_.focused) return;
        suppressed_ &= logical;
        SetButtons(logical & ~suppressed_);
    }
    void Button(unsigned bit, bool down, LONG x, LONG y) {
        std::lock_guard<std::mutex> guard(lock_);
        if (!Active() || !latest_.focused || !(bit & 15u)) return;
        latest_.x = x; latest_.y = y;
        if (!down) suppressed_ &= ~bit;
        if (suppressed_ & bit) return;
        SetButtons(down ? logical_ | bit : logical_ & ~bit);
    }
    void Wheel(float di, LONG x, LONG y) {
        std::lock_guard<std::mutex> guard(lock_);
        if (!Active() || !latest_.focused || !std::isfinite(di)) return;
        latest_.x = x; latest_.y = y;
        // Bound a malformed event without losing high-resolution fractions.
        if (di > 32.0f) di = 32.0f;
        if (di < -32.0f) di = -32.0f;
        fraction_ += di;
        const int steps = static_cast<int>(fraction_);
        fraction_ -= steps;
        if (!steps) return;
        MouseSnapshot event = latest_;
        event.wheel = steps;
        Push(event);
    }
    bool Read(MouseSnapshot& out) {
        std::lock_guard<std::mutex> guard(lock_);
        if (!Active()) return false;
        if (count_) {
            out = pending_[head_];
            head_ = (head_ + 1) % Capacity;
            --count_;
        } else {
            out = latest_;
        }
        return true;
    }
private:
    static constexpr unsigned Capacity = 256;
    void SetButtons(unsigned logical) {
        logical &= 15u;
        if (logical == logical_) return;
        logical_ = logical;
        latest_.buttons = PhysicalMouseButtons(logical, swapped_);
        Push(latest_);
    }
    void Push(const MouseSnapshot& item) {
        // On overload, discard stale pending events and resynchronize to the
        // latest physical state instead of leaving a held game button stuck.
        if (count_ == Capacity) { head_ = count_ = 0; }
        pending_[(head_ + count_) % Capacity] = item;
        ++count_;
    }
    std::mutex lock_;
    std::atomic<bool> active_{false};
    bool swapped_ = false;
    unsigned logical_ = 0, suppressed_ = 0;
    float fraction_ = 0;
    MouseSnapshot latest_{};
    MouseSnapshot pending_[Capacity]{};
    unsigned head_ = 0, count_ = 0;
};

inline SdlMouseInput& MouseInput() { static SdlMouseInput input; return input; }
} }
#endif
