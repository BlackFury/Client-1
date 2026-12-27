#include "SdlWindowBridge.h"
#include "ShutdownLifecycle.h"
#include <process.h>
#include <thread>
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
    // Deterministic hit tests do not depend on the CI desktop's focus or
    // monitor placement. Right/bottom are exclusive, just like Win32.
    HWND game = reinterpret_cast<HWND>(1), other = reinterpret_cast<HWND>(2);
    RECT client = {0, 0, 640, 480};
    const auto owns = [&](HWND foreground, HWND pointed, bool enabled,
            bool visible, bool minimized, POINT p) {
        return t5c::platform::OwnsSoftwareCursor(game, foreground, pointed,
            enabled, visible, minimized, client, p);
    };
    assert(owns(game, game, true, true, false, POINT{0, 0}));
    assert(owns(game, game, true, true, false, POINT{639, 479}));
    assert(!owns(game, game, true, true, false, POINT{640, 479}));
    assert(!owns(game, game, true, true, false, POINT{1, -1}));
    assert(!owns(game, game, true, true, false, POINT{-1, 1}));
    assert(!owns(game, other, true, true, false, POINT{1, 1}));
    assert(!owns(other, game, true, true, false, POINT{1, 1}));
    assert(!owns(game, game, false, true, false, POINT{1, 1}));
    assert(!owns(game, game, true, false, false, POINT{1, 1}));
    assert(!owns(game, game, true, true, true, POINT{1, 1}));

    // Exactly one restoration on exit; an unexpected SDL/native cursor
    // reappearance inside the client is cleared on the next sample.
    t5c::platform::SoftwareCursorState state;
    bool nativeVisible = true, sdlVisible = true, allowShow = true;
    unsigned hides = 0, shows = 0, clears = 0;
    const auto sample = [&](bool want) {
        state.Update(want, sdlVisible,
            [&] { ++hides; sdlVisible = false; },
            [&] { ++shows; if (!allowShow) return false;
                  sdlVisible = nativeVisible = true; return true; },
            [&] { ++clears; nativeVisible = false; });
    };
    sample(false);
    assert(!state.Owned() && hides == 0 && shows == 0);
    sample(true); sample(true);
    assert(state.Owned() && !nativeVisible && !sdlVisible && hides == 1 && clears == 2);
    nativeVisible = sdlVisible = true; // focus/SDL reintroduces the OS cursor
    sample(true);
    assert(!nativeVisible && !sdlVisible && hides == 2);
    allowShow = false; sample(false);
    assert(state.Owned() && shows == 1); // retry if restore fails
    allowShow = true; sample(false); sample(false);
    assert(!state.Owned() && nativeVisible && sdlVisible && shows == 2);
    std::puts("Software cursor policy: client edges, focus, overlap, disabled/minimized, cursor reappearance and restoration passed.");

    // Exercise the same producer/consumer path that the game mouse worker uses.
    t5c::platform::SdlMouseInput mouse;
    t5c::platform::MouseSnapshot snapshot;
    assert(!mouse.Active() && !mouse.Read(snapshot));
    mouse.Start(false);
    mouse.Focus(true, 0, -20, 40);
    mouse.Button(1, true, -20, 40);
    mouse.Button(1, false, -19, 41);
    mouse.Wheel(0.5f, -19, 41);
    mouse.Wheel(0.5f, -19, 41);
    mouse.Wheel(1.0f, -18, 42);
    mouse.Wheel(-2.0f, -18, 42);
    bool consumed = false;
    std::thread consumer([&] {
        assert(mouse.Read(snapshot) && snapshot.buttons == 1 && snapshot.x == -20 && snapshot.y == 40);
        assert(mouse.Read(snapshot) && snapshot.buttons == 0 && snapshot.x == -19);
        assert(mouse.Read(snapshot) && snapshot.wheel == 1);
        assert(mouse.Read(snapshot) && snapshot.wheel == 1);
        assert(mouse.Read(snapshot) && snapshot.wheel == -2);
        assert(mouse.Read(snapshot) && snapshot.wheel == 0);
        consumed = true;
    });
    consumer.join();
    assert(consumed);
    mouse.Button(2, true, 10, 10);
    mouse.Focus(false, 2, 10, 10);
    assert(mouse.Read(snapshot) && !snapshot.focused && !snapshot.buttons);
    mouse.Focus(true, 2, 10, 10);
    mouse.Global(2, 10, 10);
    assert(mouse.Read(snapshot) && snapshot.focused && !snapshot.buttons);
    mouse.Global(0, 10, 10);
    mouse.Button(2, true, 10, 10);
    assert(mouse.Read(snapshot) && snapshot.buttons == 2);
    mouse.Stop();
    mouse.Start(true);
    mouse.Focus(true, 0, 2, 3);
    mouse.Button(1, true, 2, 3);
    assert(mouse.Read(snapshot) && snapshot.buttons == 2);
    mouse.Global(0, 2, 3);
    assert(mouse.Read(snapshot) && snapshot.buttons == 0);
    mouse.Stop();
    assert(!mouse.Read(snapshot));
    std::puts("SDL mouse queue: fast clicks, wheel fractions and repeats, focus suppression, swapped buttons and cross-thread consumption passed.");

    // SDL physical scancodes are translated to the same 256-byte array the
    // real maintenance thread consumes for movement, modifiers and automove.
    t5c::platform::SdlKeyboardInput keyboard;
    bool keys[SDL_SCANCODE_COUNT] = {};
    char bitmap[256] = {};
    bool numLock = false;
    const auto down = [&](unsigned index) { return static_cast<unsigned char>(bitmap[index]) == 0x80; };
    assert(!keyboard.Read(bitmap, &numLock));
    keyboard.Start();
    keyboard.Publish(true, keys, SDL_SCANCODE_COUNT, false);
    keys[SDL_SCANCODE_UP] = keys[SDL_SCANCODE_LEFT] = true;
    keys[SDL_SCANCODE_LCTRL] = keys[SDL_SCANCODE_RSHIFT] = true;
    keys[SDL_SCANCODE_INSERT] = keys[SDL_SCANCODE_DELETE] = true;
    keys[SDL_SCANCODE_KP_8] = keys[SDL_SCANCODE_KP_1] = true;
    keys[SDL_SCANCODE_A] = keys[SDL_SCANCODE_RETURN] = true;
    keyboard.Publish(true, keys, SDL_SCANCODE_COUNT, true);
    std::thread keyConsumer([&] {
        assert(keyboard.Read(bitmap, &numLock) && numLock);
        assert(down(t5c::platform::KeyUp) && down(t5c::platform::KeyLeft) &&
            down(t5c::platform::KeyLeftControl) && down(t5c::platform::KeyRightShift));
        assert(down(0xD2) && down(0xD3) && down(0x48) && down(0x4F));
        assert(down(0x1E) && down(0x1C) && !down(0x9C) && !down(0xCD));
    });
    keyConsumer.join();
    keyboard.FocusLost();
    assert(keyboard.Read(bitmap, &numLock) && !numLock);
    for (char key : bitmap) assert(!key);
    // These keys are still down on refocus: suppress until released, then
    // accept a new press, rather than moving or casting involuntarily.
    keyboard.Publish(true, keys, SDL_SCANCODE_COUNT, true);
    assert(keyboard.Read(bitmap, &numLock) && numLock);
    for (char key : bitmap) assert(!key);
    std::memset(keys, 0, sizeof(keys));
    keyboard.Publish(true, keys, SDL_SCANCODE_COUNT, false);
    keys[SDL_SCANCODE_RCTRL] = keys[SDL_SCANCODE_DOWN] = true;
    keys[SDL_SCANCODE_KP_ENTER] = keys[SDL_SCANCODE_F12] = true;
    keyboard.Publish(true, keys, SDL_SCANCODE_COUNT, false);
    assert(keyboard.Read(bitmap, &numLock) && !numLock);
    assert(down(0x9D) && down(0xD0) && down(0x9C) && down(0x58) && !down(0x1C));
    keyboard.Publish(true, keys, 2, false); // short input array must be safe
    assert(keyboard.Read(bitmap));
    for (char key : bitmap) assert(!key);
    keyboard.Stop();
    assert(!keyboard.Read(bitmap));
    std::puts("SDL keyboard snapshot: movement, diagonals, modifiers, keypad, automove, NumLock, focus and cross-thread consumption passed.");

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

    // A missing required DLL must be detected before starting the game.
    if (argc > 1 && std::strcmp(argv[1], "--missing") == 0) {
        assert(!host.Preflight());
        assert(!host.Attach(hwnd));
        assert(!t5c::platform::MouseInput().Active() && !t5c::platform::KeyboardInput().Active());
        assert(IsWindow(hwnd) && GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == original);
        DestroyWindow(hwnd);
        std::puts("SDL3 missing required-runtime rejection passed.");
        return 0;
    }

    // Preflight must not subclass the HWND or activate game input.
    assert(host.Preflight());
    assert(GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == original);
    assert(!t5c::platform::MouseInput().Active() && !t5c::platform::KeyboardInput().Active());
    // Historical opt-out variables can still be set by old launchers. They
    // must not produce an input-less game or revive the removed backend.
    assert(SetEnvironmentVariableA("T5C_SDL3", "0"));
    assert(SetEnvironmentVariableA("T5C_SDL3_MOUSE", "0"));
    assert(SetEnvironmentVariableA("T5C_SDL3_KEYBOARD", "0"));
    assert(host.Attach(hwnd) && host.Attach(hwnd));
    assert(t5c::platform::MouseInput().Active());
    assert(t5c::platform::KeyboardInput().Active());
    // Real SDL3 state on the actual attached external HWND, exercised
    // independently of whether the CI window can be made foreground.
    HMODULE sdl = GetModuleHandleW(L"SDL3.dll");
    assert(sdl);
    const auto hide = reinterpret_cast<decltype(&SDL_HideCursor)>(GetProcAddress(sdl, "SDL_HideCursor"));
    const auto show = reinterpret_cast<decltype(&SDL_ShowCursor)>(GetProcAddress(sdl, "SDL_ShowCursor"));
    const auto visible = reinterpret_cast<decltype(&SDL_CursorVisible)>(GetProcAddress(sdl, "SDL_CursorVisible"));
    assert(hide && show && visible);
    assert(show() && visible());
    t5c::platform::SoftwareCursorState realCursor;
    unsigned realClears = 0;
    const auto update = [&](bool owns) {
        realCursor.Update(owns, visible(),
            [&] { assert(hide()); }, [&] { return show(); }, [&] { ++realClears; });
    };
    update(true);
    assert(realCursor.Owned() && !visible());
    assert(show() && visible()); // simulate SDL restoring its cursor
    update(true);
    assert(!visible() && realClears == 2);
    update(false);
    assert(!realCursor.Owned() && visible());
    // Native launcher/default mode and non-client hit tests never claim it.
    assert(!host.HandleSetCursor(hwnd, hwnd, HTCLIENT));
    host.SetSoftwareCursorEnabled(true);
    assert(!host.HandleSetCursor(hwnd, hwnd, HTCAPTION));
    assert(visible());
    assert(!host.HandleSetCursor(hwnd, hwnd, HTRIGHT));
    assert(visible());
    host.SetSoftwareCursorEnabled(false);
    assert(visible());
    std::puts("SDL3 real cursor visibility: hide, unexpected show, re-hide and restore passed.");

    assert(SetEnvironmentVariableA("T5C_SDL3", nullptr));
    assert(SetEnvironmentVariableA("T5C_SDL3_MOUSE", nullptr));
    assert(SetEnvironmentVariableA("T5C_SDL3_KEYBOARD", nullptr));
    int w = 0, h = 0;
    RECT rect = {};
    assert(GetClientRect(hwnd, &rect));
    assert(host.DrawableSize(hwnd, w, h));
    assert(w == rect.right && h == rect.bottom);
    char title[128] = {};
    assert(GetWindowTextA(hwnd, title, sizeof(title)) > 0);
    assert(std::strcmp(title, t5c::platform::GameWindowTitle()) == 0);
    host.DrainEvents();
    // Read one real SDL global-state sample as published by DrainEvents.
    assert(t5c::platform::MouseInput().Read(snapshot));
    assert(snapshot.focused == (GetForegroundWindow() == hwnd));
    assert(host.KeyboardSamples() != 0 && t5c::platform::KeyboardInput().Read(bitmap, &numLock));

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

    // The external HWND is not recreated, the monitor is covered without
    // exclusive mode, and normal geometry and maximize state survive toggles.
    host.SetLogicalFrameSize(1280,800);
    RECT beforeToggle = {}, afterToggle = {};
    assert(GetWindowRect(hwnd,&beforeToggle));
    HMONITOR monitor=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi={};mi.cbSize=sizeof(mi);
    assert(GetMonitorInfoW(monitor,&mi));
    assert(host.ToggleBorderless() && host.Borderless());
    host.DrainEvents();
    assert(GetWindowRect(hwnd,&afterToggle) && EqualRect(&afterToggle,&mi.rcMonitor));
    assert(!(GetWindowLongPtrW(hwnd,GWL_STYLE)&WS_CAPTION));
    assert(host.ToggleBorderless() && !host.Borderless());
    host.DrainEvents();
    assert(GetWindowRect(hwnd,&afterToggle) && EqualRect(&afterToggle,&beforeToggle));
    assert(GetWindowLongPtrW(hwnd,GWL_STYLE)&WS_THICKFRAME);
    ShowWindow(hwnd,SW_MAXIMIZE);
    host.DrainEvents();
    assert(IsZoomed(hwnd));
    assert(host.ToggleBorderless() && host.Borderless());
    assert(!IsZoomed(hwnd));
    assert(host.ToggleBorderless() && !host.Borderless());
    assert(IsZoomed(hwnd));
    ShowWindow(hwnd,SW_RESTORE);
    host.DrainEvents();
    assert(IsWindow(hwnd));
    std::puts("SDL3 same-HWND borderless round trip and maximized restoration passed.");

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
    assert(!t5c::platform::MouseInput().Active());
    assert(!t5c::platform::KeyboardInput().Active());
    assert(IsWindow(hwnd));
    assert(GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == original);
    DestroyWindow(hwnd);
    std::puts("SDL3 x86 external HWND, sizing, resize/close observation, Win32 message forwarding, required input and ordered shutdown passed.");
    return 0;
}
