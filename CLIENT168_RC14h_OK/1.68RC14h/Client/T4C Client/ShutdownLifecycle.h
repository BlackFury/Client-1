#ifndef T5C_SHUTDOWN_LIFECYCLE_H
#define T5C_SHUTDOWN_LIFECYCLE_H
#include <windows.h>

namespace t5c { namespace platform {

// One cleanup worker; the owner thread alone finishes the window and exits.
// The Interlocked state also publishes all completed worker cleanup writes.
class ShutdownLifecycle final {
public:
    bool Begin() { return InterlockedCompareExchange(&phase_, 1, 0) == 0; }
    bool Requested() const { return Phase() != 0; }
    bool Finished() const { return Phase() >= 2; }
    bool Succeeded() const { return Phase() == 2; }
    void Complete(bool success) { InterlockedExchange(&phase_, success ? 2 : 3); }
    // Published before the newly created cleanup worker is allowed to run.
    void SetWorker(HANDLE thread) { InterlockedExchangePointer(&worker_, thread); }
    bool JoinWorker(DWORD timeout) {
        HANDLE thread = static_cast<HANDLE>(InterlockedCompareExchangePointer(&worker_, nullptr, nullptr));
        if (!thread || WaitForSingleObject(thread, timeout) != WAIT_OBJECT_0) return false;
        CloseHandle(thread);
        InterlockedExchangePointer(&worker_, nullptr);
        return true;
    }
private:
    LONG Phase() const { return InterlockedCompareExchange(&phase_, 0, 0); }
    mutable volatile LONG phase_ = 0;
    PVOID volatile worker_ = nullptr;
};
inline ShutdownLifecycle& Shutdown() { static ShutdownLifecycle shutdown; return shutdown; }

inline bool WaitForGameWorker(HANDLE thread, DWORD timeout) {
    return thread == nullptr || WaitForSingleObject(thread, timeout) == WAIT_OBJECT_0;
}
inline bool RetainWindowWhileClosing(UINT message, WPARAM wParam) {
    return message == WM_CLOSE || (message == WM_SYSCOMMAND && (wParam & 0xFFF0) == SC_CLOSE);
}

} }
#endif
