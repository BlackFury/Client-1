#include "SdlWindowBridge.h"
#include "ShutdownLifecycle.h"
#include <process.h>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
unsigned closeMessages = 0, charMessages = 0, keyMessages = 0, appMessages = 0;
t5c::platform::ShutdownLifecycle lifecycle;
unsigned __stdcall CleanupWorker(void*) {
    // Cleanup completes on a worker; no process exit and no SDL calls here.
    lifecycle.Complete(true);
    return 0;
}
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (lifecycle.Requested() && t5c::platform::RetainWindowWhileClosing(msg, w)) return 0;
    switch (msg) {
    case WM_CLOSE: ++closeMessages; return 0;
    case WM_CHAR: ++charMessages; return 0;
    case WM_KEYDOWN: ++keyMessages; return 0;
    case WM_APP + 42: ++appMessages; return 0;
    default: return DefWindowProcW(hwnd, msg, w, l);
    }
}
}

int main(int argc, char** argv) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW cls = {};
    cls.hInstance = instance;
    cls.lpszClassName = L"T5CSDL3ExternalWindowTest";
    cls.lpfnWndProc = WndProc;
    assert(RegisterClassW(&cls));
    HWND hwnd = CreateWindowW(cls.lpszClassName, L"Original title", WS_OVERLAPPEDWINDOW,
        20, 20, 640, 480, nullptr, nullptr, instance, nullptr);
    assert(hwnd);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    const LONG_PTR original = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    t5c::platform::SdlWindowBridge host;

    // A missing DLL is safe: the host remains a normal Win32 window.
    if (argc > 1 && std::strcmp(argv[1], "--missing") == 0) {
        assert(!host.Attach(hwnd));
        assert(IsWindow(hwnd) && GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == original);
        DestroyWindow(hwnd);
        std::puts("SDL3 missing-DLL fallback passed.");
        return 0;
    }

    assert(SetEnvironmentVariableA("T5C_SDL3", "0"));
    assert(!host.Attach(hwnd));
    assert(GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == original);
    assert(SetEnvironmentVariableA("T5C_SDL3", nullptr));
    assert(host.Attach(hwnd));
    int w = 0, h = 0;
    RECT rect = {};
    assert(GetClientRect(hwnd, &rect));
    assert(host.DrawableSize(hwnd, w, h));
    assert(w == rect.right && h == rect.bottom);
    char title[128] = {};
    assert(GetWindowTextA(hwnd, title, sizeof(title)) > 0);
    assert(std::strcmp(title, t5c::platform::GameWindowTitle()) == 0);
    host.DrainEvents();

    // SDL observes the same real HWND but cannot take ownership of the
    // Win32 pump. Messages posted to it must still be there after polling.
    assert(PostMessageW(hwnd, WM_APP+42, 0, 0));
    host.DrainEvents();
    MSG msg = {};
    assert(PeekMessageW(&msg, hwnd, WM_APP+42, WM_APP+42, PM_REMOVE));
    DispatchMessageW(&msg);
    assert(appMessages == 1);

    // SDL's external window subclass must forward the original key, char and
    // close messages unchanged. No translated SDL events are sent to the game.
    SendMessageW(hwnd, WM_KEYDOWN, 'A', 1 | (0x1e << 16));
    SendMessageW(hwnd, WM_CHAR, 'a', 1);
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    host.DrainEvents();
    assert(keyMessages == 1 && charMessages == 1 && closeMessages == 1);
    assert(host.CloseEvents() != 0);

    const unsigned resizeBefore = host.ResizeEvents();
    assert(SetWindowPos(hwnd, nullptr, 0, 0, 800, 600, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
    host.DrainEvents();
    assert(GetClientRect(hwnd, &rect));
    assert(host.DrawableSize(hwnd, w, h));
    assert(w == rect.right && h == rect.bottom);
    assert(host.ResizeEvents() > resizeBefore);

    // Regression: repeated WM_CLOSE/SC_CLOSE cannot destroy the HWND
    // while the renderer/game cleanup worker is still running.
    assert(lifecycle.Begin() && !lifecycle.Begin());
    assert(lifecycle.Requested() && !lifecycle.Finished());
    SendMessageW(hwnd, WM_CLOSE, 0, 0);
    SendMessageW(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
    assert(IsWindow(hwnd) && closeMessages == 1);
    unsigned workerId = 0;
    HANDLE worker = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, CleanupWorker, nullptr, CREATE_SUSPENDED, &workerId));
    assert(worker && !t5c::platform::WaitForGameWorker(worker, 0));
    lifecycle.SetWorker(worker);
    assert(ResumeThread(worker) != static_cast<DWORD>(-1));
    assert(lifecycle.JoinWorker(5000) && lifecycle.Succeeded());
    assert(IsWindow(hwnd));
    // Detaching SDL must leave the external HWND and original WndProc intact.
    host.Stop();
    assert(IsWindow(hwnd));
    assert(GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == original);
    DestroyWindow(hwnd);
    std::puts("SDL3 x86 external HWND, sizing, resize/close observation, Win32 message forwarding, opt-out and ordered shutdown passed.");
    return 0;
}
