#include "DebugTelemetryMath.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace t5c::debug;
int main() {
    assert(PerSecond(60,0,1000)==60);
    assert(PerSecond(1100,100,2000)==500);
    assert(PerSecond(4,0xfffffffeu,1000)==6); // wrap
    assert(PerSecond(1,1,1000)==0);
    assert(PerSecond(1,0,0)==0);
    assert(ProcessCpu(10000000,0,1000,8)==12.5); // one logical CPU saturated
    assert(ProcessCpu(80000000,0,1000,8)==100);
    assert(ProcessCpu(90000000,0,1000,8)==100); // rounding cap
    assert(ProcessCpu(0,0,1000,8)==0);
    assert(ProcessCpu(1,2,1000,8)<0);
    assert(ProcessCpu(1,0,0,8)<0);
    std::puts("debug telemetry rates, CPU normalization and wrap PASS");
}
