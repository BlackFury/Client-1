#ifndef T5C_ZONE_DIAGNOSTICS_H
#define T5C_ZONE_DIAGNOSTICS_H

#include <windows.h>
#include <process.h>
#include <psapi.h>
#include <wct.h>
#include "RenderLaunch.h"

#pragma comment(lib, "advapi32.lib")

namespace t5c { namespace diagnostics {

struct Progress {
    HWND hwnd = nullptr;
    volatile LONG started = 0, stopped = 0, serial = 0;
    volatile LONG packetThread = 0, renderThread = 0, uiThread = 0;
    volatile LONG active = 0, stageTick = 0, frameTick = 0, pendingFrame = 0;
    volatile LONG surfaceBorrows = 0, surfaceOwner = 0, surfaceTick = 0;
    PVOID volatile stage = nullptr;
};
inline Progress& State() { static Progress state; return state; }
inline LONG Read(volatile LONG& field) { return InterlockedCompareExchange(&field, 0, 0); }
inline void Trace(const char* stage, const char* message) {
    t5c::render::TraceRenderLaunch(stage, message);
}

inline void ResourceSnapshot(const char* phase, LONG sequence) {
    PROCESS_MEMORY_COUNTERS_EX mem = {};
    mem.cb = sizeof(mem);
    typedef BOOL (WINAPI *MemoryFn)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    MemoryFn memory = kernel ? reinterpret_cast<MemoryFn>(GetProcAddress(kernel,"K32GetProcessMemoryInfo")) : nullptr;
    const bool memoryOk = memory && memory(GetCurrentProcess(), reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&mem), sizeof(mem));
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    char line[256] = {};
    sprintf_s(line, sizeof(line), "transition=%ld %s privateKiB=%llu workingKiB=%llu memory_ok=%d handles=%lu GDI=%lu USER=%lu",
        sequence, phase, static_cast<unsigned long long>(mem.PrivateUsage / 1024),
        static_cast<unsigned long long>(mem.WorkingSetSize / 1024), memoryOk ? 1 : 0,
        static_cast<unsigned long>(handles),
        static_cast<unsigned long>(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)),
        static_cast<unsigned long>(GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS)));
    Trace("resources", line);
}

// The native surface mutex is recursive but globally exclusive. Count public
// pixel/HDC borrows, not temporary scoped locks; a long borrow is diagnostic.
inline void SurfaceBorrowed() {
    auto& s = State();
    if (InterlockedIncrement(&s.surfaceBorrows) == 1) {
        InterlockedExchange(&s.surfaceOwner, static_cast<LONG>(GetCurrentThreadId()));
        InterlockedExchange(&s.surfaceTick, static_cast<LONG>(GetTickCount()));
    }
}
inline void SurfaceReleased() {
    auto& s = State();
    if (InterlockedDecrement(&s.surfaceBorrows) == 0) {
        InterlockedExchange(&s.surfaceOwner,0);
        InterlockedExchange(&s.surfaceTick,0);
    }
}
inline void SurfaceBorrowError(const char* reason) {
    static volatile LONG reports = 0;
    if (InterlockedIncrement(&reports) <= 16) {
        char line[180] = {};
        sprintf_s(line, sizeof(line), "%s tid=%lu outstanding=%ld owner=%ld", reason,
            static_cast<unsigned long>(GetCurrentThreadId()), Read(State().surfaceBorrows), Read(State().surfaceOwner));
        Trace("surface-lock", line);
    }
}
inline void PacketStage(const char* message) {
    auto& s = State();
    InterlockedExchange(&s.packetThread, static_cast<LONG>(GetCurrentThreadId()));
    InterlockedExchangePointer(&s.stage, const_cast<char*>(message));
    InterlockedExchange(&s.stageTick, static_cast<LONG>(GetTickCount()));
    Trace("zone", message);
}

class ZoneTrace {
public:
    ZoneTrace(const char* route, int ox, int oy, int ow, int x, int y, int w)
        : sequence_(InterlockedIncrement(&State().serial)) {
        auto& s = State();
        InterlockedExchange(&s.packetThread, static_cast<LONG>(GetCurrentThreadId()));
        InterlockedExchange(&s.active, sequence_);
        char line[220] = {};
        sprintf_s(line, sizeof(line), "transition=%ld tid=%lu %s (%d,%d,w%d) -> (%d,%d,w%d)",
            sequence_, static_cast<unsigned long>(GetCurrentThreadId()), route, ox,oy,ow,x,y,w);
        Trace("zone", line);
        Stage("start");
        ResourceSnapshot("begin", sequence_);
    }
    void Stage(const char* text) const {
        auto& s = State();
        InterlockedExchangePointer(&s.stage, const_cast<char*>(text));
        InterlockedExchange(&s.stageTick, static_cast<LONG>(GetTickCount()));
        char line[176] = {};
        sprintf_s(line, sizeof(line), "transition=%ld tid=%lu %s", sequence_,
            static_cast<unsigned long>(GetCurrentThreadId()), text);
        Trace("zone", line);
    }
    void Complete() {
        Stage("complete");
        ResourceSnapshot("complete", sequence_);
        InterlockedExchange(&State().pendingFrame, sequence_);
        InterlockedExchange(&State().active, 0);
    }
private:
    LONG sequence_;
};

// Only on successful presentation. The watchdog never touches game locks or SDL.
inline void FramePresented() {
    auto& s = State();
    InterlockedExchange(&s.renderThread, static_cast<LONG>(GetCurrentThreadId()));
    InterlockedExchange(&s.frameTick, static_cast<LONG>(GetTickCount()));
    if (Read(s.pendingFrame)) {
        LONG sequence = InterlockedExchange(&s.pendingFrame, 0);
        if (sequence) {
            char line[100] = {};
            sprintf_s(line, sizeof(line), "transition=%ld first frame presented after transition", sequence);
            Trace("zone", line);
        }
    }
}

inline void DumpWaitChain(DWORD tid, const char* role) {
    if (!tid) return;
    HWCT session = OpenThreadWaitChainSession(0, nullptr);
    if (!session) { Trace("hang", "cannot open wait-chain session"); return; }
    WAITCHAIN_NODE_INFO nodes[WCT_MAX_NODE_COUNT] = {};
    DWORD count = WCT_MAX_NODE_COUNT;
    BOOL cycle = FALSE;
    char line[224] = {};
    if (GetThreadWaitChain(session, 0, 0, tid, &count, nodes, &cycle)) {
        sprintf_s(line, sizeof(line), "%s tid=%lu wait-chain nodes=%lu cycle=%d",
            role, static_cast<unsigned long>(tid), static_cast<unsigned long>(count), cycle);
        Trace("hang", line);
        for (DWORD i=0; i<count && i<WCT_MAX_NODE_COUNT; ++i) {
            const DWORD nodeTid = nodes[i].ObjectType == WctThreadType ? nodes[i].ThreadObject.ThreadId : 0;
            sprintf_s(line, sizeof(line), "%s node=%lu type=%d status=%d tid=%lu",
                role, static_cast<unsigned long>(i), static_cast<int>(nodes[i].ObjectType),
                static_cast<int>(nodes[i].ObjectStatus), static_cast<unsigned long>(nodeTid));
            Trace("hang", line);
        }
    } else {
        sprintf_s(line, sizeof(line), "%s tid=%lu wait-chain unavailable win32=%lu",
            role, static_cast<unsigned long>(tid), static_cast<unsigned long>(GetLastError()));
        Trace("hang", line);
    }
    CloseThreadWaitChainSession(session);
}

inline unsigned __stdcall Watch(void*) {
    auto& s = State();
    bool reported = false;
    while (!Read(s.stopped)) {
        Sleep(1000);
        if (Read(s.stopped) || !IsWindow(s.hwnd)) break;
        // The game can stop drawing while minimized. Do not treat that as a hang.
        if (IsIconic(s.hwnd) || !IsWindowVisible(s.hwnd)) { reported = false; continue; }
        const DWORD now = GetTickCount();
        const DWORD frame = static_cast<DWORD>(Read(s.frameTick));
        const LONG active = Read(s.active);
        const DWORD stageAge = now - static_cast<DWORD>(Read(s.stageTick));
        const DWORD frameAge = now - frame;
        const bool wndHung = IsHungAppWindow(s.hwnd) != FALSE;
        const bool stalled = wndHung || (frame && frameAge >= 10000) || (active && stageAge >= 10000);
        if (stalled && !reported) {
            reported = true;
            const char* stage = static_cast<const char*>(InterlockedCompareExchangePointer(&s.stage, nullptr, nullptr));
            char line[300] = {};
            sprintf_s(line, sizeof(line), "stall window_hung=%d foreground=%d last_frame_ms=%lu transition=%ld stage_age_ms=%lu last_stage=%s",
                wndHung ? 1 : 0, GetForegroundWindow()==s.hwnd ? 1 : 0,
                static_cast<unsigned long>(frameAge), Read(s.serial),
                static_cast<unsigned long>(stageAge), stage ? stage : "(none)");
            Trace("hang", line);
            ResourceSnapshot("stall", Read(s.serial));
            const LONG borrows = Read(s.surfaceBorrows);
            const DWORD owner = static_cast<DWORD>(Read(s.surfaceOwner));
            const DWORD borrowAge = borrows > 0 ? now-static_cast<DWORD>(Read(s.surfaceTick)) : 0;
            sprintf_s(line, sizeof(line), "surface outstanding_borrows=%ld owner_tid=%lu borrow_age_ms=%lu",
                borrows, static_cast<unsigned long>(owner), static_cast<unsigned long>(borrowAge));
            Trace("hang", line);
            const DWORD ui = static_cast<DWORD>(Read(s.uiThread));
            const DWORD packet = static_cast<DWORD>(Read(s.packetThread));
            const DWORD render = static_cast<DWORD>(Read(s.renderThread));
            DumpWaitChain(ui, "window");
            if (packet && packet != ui) DumpWaitChain(packet, "packet");
            if (render && render != ui && render != packet) DumpWaitChain(render, "render");
            if (owner && owner != ui && owner != packet && owner != render) DumpWaitChain(owner, "surface-owner");
        } else if (!stalled && reported) {
            reported = false;
            Trace("hang", "application resumed");
        }
    }
    return 0;
}
inline void StartWatchdog(HWND hwnd) {
    auto& s = State();
    if (!hwnd || InterlockedCompareExchange(&s.started,1,0)) return;
    s.hwnd = hwnd;
    InterlockedExchange(&s.uiThread, static_cast<LONG>(GetWindowThreadProcessId(hwnd,nullptr)));
    uintptr_t h = _beginthreadex(nullptr, 0, Watch, nullptr, 0, nullptr);
    if (h) {
        CloseHandle(reinterpret_cast<HANDLE>(h));
        Trace("hang", "passive window/render/transition watchdog active");
    } else {
        InterlockedExchange(&s.started,0);
        Trace("hang", "watchdog could not start");
    }
}
inline void StopWatchdog() { InterlockedExchange(&State().stopped, 1); }

} }
#endif
