#include "FrameRefreshClock.h"
#include <cassert>
#include <cstdio>
using t5c::render::FrameRefreshClock;
int main() {
    FrameRefreshClock c;
    assert(!c.Due(10,0,29));
    c.BeginWorld(3,true);
    assert(!c.Due(10,0,29)); // minimum 8 ms since last present
    assert(c.Due(11,0,29));
    c.Complete(11,13,true);
    assert(!c.Due(20,0,29));
    assert(c.Due(21,0,29));
    assert(!c.Due(23,0,29)); // world deadline has priority
    c.Complete(21,40,true); // slow driver; reserve measured time next time
    c.BeginWorld(43,true);
    assert(!c.Due(51,40,29));
    assert(c.Due(51,40,58)); // historical 16 fps mode has more slack
    c.Complete(51,52,false);
    assert(!c.Due(60,40,58));
    c.BeginWorld(0xfffffff8u,true); // timeGetTime wrap
    assert(c.Due(0u,0xfffffff7u,29));
    assert(!c.Due(100u,0xfffffff7u,29));
    c.BeginWorld(0,false);
    assert(!c.Due(10,0,29));
    std::puts("Independent refresh budget and legacy deadline PASS");
}
