#include "ZoneDiagnostics.h"
#include "CrashDiagnostic.h"
#include <cassert>
#include <cstdio>

int main() {
    using namespace t5c::diagnostics;
    InitCrashLog();
    ZoneTrace trace("synthetic transition", 15, 20, 0, 100, 120, 1);
    trace.Stage("test lock wait");
    SurfaceBorrowed();
    SurfaceBorrowed();
    assert(Read(State().surfaceBorrows) == 2);
    SurfaceReleased();
    SurfaceReleased();
    assert(Read(State().surfaceBorrows) == 0);
    trace.Complete();
    assert(Read(State().pendingFrame) != 0);
    FramePresented();
    assert(Read(State().pendingFrame) == 0);
    DumpWaitChain(GetCurrentThreadId(), "test");
    EXCEPTION_RECORD er = {};
    er.ExceptionCode=EXCEPTION_ACCESS_VIOLATION;
    er.ExceptionAddress=reinterpret_cast<void*>(&main);
    er.NumberParameters=2;
    er.ExceptionInformation[0]=1;
    er.ExceptionInformation[1]=0x12345678;
    EXCEPTION_POINTERS ep = {};
    ep.ExceptionRecord=&er;
    RecordUnhandledException(&ep);
    std::puts("Transition, nested borrow counter, frame and crash marker diagnostics passed.");
    return 0;
}
