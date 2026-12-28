#ifndef T5C_ASYNC_WORLD_MAILBOX_H
#define T5C_ASYNC_WORLD_MAILBOX_H
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

namespace t5c { namespace render {
// One producer, one renderer. Only the newest complete snapshot can wait.
// No surface or game object is touched by this mailbox. A generation barrier
// rejects snapshots built before a transition, resize, capture or shutdown.
template<class Frame> class AsyncWorldMailbox {
public:
    using Clock=std::chrono::steady_clock;
    struct Ticket { std::unique_ptr<Frame> frame; std::uint64_t epoch=0; };
    struct Work {
        std::unique_ptr<Frame> frame;
        std::uint64_t epoch=0;
        int cursorX=0,cursorY=0;
        bool stopped=false;
    };
    struct Stats {std::uint64_t published=0,replaced=0,taken=0;};
    Ticket Acquire() {
        Ticket ticket;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if(stopped_) return ticket;
            ticket.epoch=epoch_;
            ticket.frame=std::move(spare_);
        }
        // Allocation never runs under the mailbox mutex.
        if(!ticket.frame) ticket.frame.reset(new Frame);
        return ticket;
    }
    bool Publish(Ticket ticket,int x,int y) {
        std::unique_ptr<Frame> discard;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if(stopped_ || !ticket.frame || ticket.epoch!=epoch_) return false;
            if(pending_) {
                ++stats_.replaced;
                discard=std::move(pending_);
            }
            pending_=std::move(ticket.frame);
            cursorX_=x;cursorY_=y;active_=true;++stats_.published;
            if(!spare_) spare_=std::move(discard);
        }
        changed_.notify_one();
        return true;
    }
    // Discard the pending snapshot at a generation boundary. The renderer
    // checks the same epoch before submitting or replaying an in-flight one.
    void Pause() {
        std::unique_ptr<Frame> discard;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ++epoch_;active_=false;
            discard=std::move(pending_);
            if(!spare_) spare_=std::move(discard);
        }
        changed_.notify_one();
    }
    void Stop() {
        std::unique_ptr<Frame> discard;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ++epoch_;stopped_=true;active_=false;
            discard=std::move(pending_);
        }
        changed_.notify_all();
    }
    // Only after the previous renderer has joined.
    void Reset() {
        std::unique_ptr<Frame> old,spare;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            old=std::move(pending_);spare=std::move(spare_);
            ++epoch_;stopped_=false;active_=false;stats_={};
        }
    }
    Work Wait(Clock::time_point deadline) {
        std::unique_lock<std::mutex> lock(mutex_);
        for(;;) {
            changed_.wait(lock,[&]{return stopped_||active_;});
            if(stopped_) {Work w;w.stopped=true;return w;}
            // New frames replace the pending frame, but do not reset the
            // presentation deadline or create an unbounded wake-up loop.
            if(Clock::now()<deadline) {
                changed_.wait_until(lock,deadline,[&]{return stopped_||!active_;});
                continue;
            }
            Work w;w.epoch=epoch_;w.cursorX=cursorX_;w.cursorY=cursorY_;
            w.frame=std::move(pending_);if(w.frame) ++stats_.taken;
            return w;
        }
    }
    bool Current(std::uint64_t epoch) {
        std::lock_guard<std::mutex> lock(mutex_);
        return !stopped_&&active_&&epoch_==epoch;
    }
    void SetCursor(int x,int y) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(active_) {cursorX_=x;cursorY_=y;}
    }
    void Recycle(std::unique_ptr<Frame> frame) {
        std::lock_guard<std::mutex> lock(mutex_);
        if(!spare_) spare_=std::move(frame);
    }
    Stats GetStats() {
        std::lock_guard<std::mutex> lock(mutex_);return stats_;
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::unique_ptr<Frame> pending_,spare_;
    std::uint64_t epoch_=1;
    int cursorX_=0,cursorY_=0;
    bool stopped_=false,active_=false;
    Stats stats_;
};
}}
#endif
