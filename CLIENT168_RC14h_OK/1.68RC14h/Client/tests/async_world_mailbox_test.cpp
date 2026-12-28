#include "AsyncWorldMailbox.h"
#include <cassert>
#include <thread>
#include <vector>
#include <future>
#include <iostream>
using Mailbox=t5c::render::AsyncWorldMailbox<std::vector<unsigned char>>;
int main() {
    Mailbox q;
    auto old=q.Acquire();old.frame->assign(4,1);
    q.Pause();
    assert(!q.Publish(std::move(old),1,1)); // stale generation
    auto a=q.Acquire();a.frame->assign(4,2);
    assert(q.Publish(std::move(a),2,3));
    auto b=q.Acquire();b.frame->assign(4,7);
    assert(q.Publish(std::move(b),4,5));
    auto work=q.Wait(Mailbox::Clock::now());
    assert(work.frame&&(*work.frame)[0]==7&&work.cursorX==4&&work.cursorY==5);
    assert(q.GetStats().published==2&&q.GetStats().replaced==1&&q.GetStats().taken==1);
    q.SetCursor(9,8);
    auto repeat=q.Wait(Mailbox::Clock::now());
    assert(!repeat.frame&&repeat.epoch==work.epoch&&repeat.cursorX==9&&repeat.cursorY==8);
    assert(q.Current(work.epoch));q.Recycle(std::move(work.frame));
    auto pending=q.Acquire();pending.frame->assign(2,10);q.Publish(std::move(pending),0,0);
    q.Pause();assert(!q.Current(repeat.epoch));
    auto noWork=std::async(std::launch::async,[&]{return q.Wait(Mailbox::Clock::now());});
    assert(noWork.wait_for(std::chrono::milliseconds(15))==std::future_status::timeout);
    q.Stop();assert(noWork.get().stopped);
    q.Reset();auto fresh=q.Acquire();fresh.frame->assign(1,11);
    assert(q.Publish(std::move(fresh),0,0));
    auto next=q.Wait(Mailbox::Clock::now());assert(next.frame&&next.frame->at(0)==11);
    // Producer can replace an image even while the renderer owns another.
    auto inFlight=q.Acquire();inFlight.frame->assign(1,22);q.Publish(std::move(inFlight),1,1);
    assert(next.frame->at(0)==11);
    q.Stop();assert(!q.Current(next.epoch));q.Recycle(std::move(next.frame));
    std::cout<<"bounded immutable frame mailbox, cursor, barriers and shutdown passed\n";
}
