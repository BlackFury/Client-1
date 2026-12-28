#ifndef T5C_SDL_WINDOW_BRIDGE_H
#define T5C_SDL_WINDOW_BRIDGE_H

#include <windows.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cstdio>
#include <cwchar>
#include <atomic>
#include "RenderLaunch.h"
#include "RenderBackend.h"
#include "SdlMouseInput.h"
#include "SdlKeyboardInput.h"
#include "../T5CBranding.h"

namespace t5c { namespace platform {

inline const char* GameWindowTitle() { return T5C_DISPLAY_TITLE; }

// Hide only over the visible, foreground game client itself. In particular,
// a title bar, a native dialog/child, another monitor and alt-tab must not
// steal the desktop cursor. Points and client rectangles share client space.
inline bool OwnsSoftwareCursor(HWND game, HWND foreground, HWND pointed,
    bool enabled, bool visible, bool minimized, const RECT& client, POINT point) {
    return enabled && game && foreground == game && pointed == game &&
        visible && !minimized && PtInRect(&client, point) != FALSE;
}

// Visibility belongs to the owner thread. Reconcile SDL's state on every
// sample (SDL may process cursor/focus messages between samples), and clear
// a native cursor that Windows or another handler reintroduced. Show only
// after we owned it; never manipulate the legacy Win32 display-count API.
class SoftwareCursorState {
public:
    bool Owned() const { return owned_; }
    template<class Hide, class Show, class Clear>
    void Update(bool want, bool sdlVisible, Hide hide, Show show, Clear clear) {
        if (want) {
            if (sdlVisible) hide();
            clear();
            owned_ = true;
        } else if (owned_) {
            if (show()) owned_ = false;
        }
    }
private:
    bool owned_ = false;
};

// Transitional window host: SDL wraps (but does not own) the existing HWND.
// WinMain remains the sole Win32 message pump. SDL calls are confined to its
// owner thread, including detach; the game's rendering workers never call SDL.
class SdlWindowBridge {
public:
    SdlWindowBridge() = default;
    SdlWindowBridge(const SdlWindowBridge&) = delete;
    SdlWindowBridge& operator=(const SdlWindowBridge&) = delete;

    // Called before the launcher connects. Load only; SDL_Init and all
    // window operations still happen on the owner thread after sizing.
    bool Preflight() {
        if (owner_ && !OnOwnerThread()) return false;
        owner_ = GetCurrentThreadId();
        if (!Load()) {
            Log("required SDL3.dll unavailable or incompatible");
            Stop();
            return false;
        }
        return true;
    }

    bool Attach(HWND hwnd) {
        if (window_) return hwnd == hwnd_ && OnOwnerThread() &&
            MouseInput().Active() && KeyboardInput().Active();
        if (!hwnd || GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId()) {
            Log("window must be attached on its owner thread");
            return false;
        }
        if (!Preflight()) return false;
        // SDL must not dispatch the client's Win32 queue, grab the cursor, or
        // interfere with the established Win32 character and shortcut handling.
        if (!setHint_(SDL_HINT_WINDOWS_ENABLE_MESSAGELOOP, "0", SDL_HINT_OVERRIDE) ||
            !setHint_(SDL_HINT_MOUSE_AUTO_CAPTURE, "0", SDL_HINT_OVERRIDE) ||
            !setHint_(SDL_HINT_WINDOWS_RAW_KEYBOARD, "0", SDL_HINT_OVERRIDE) ||
            !setHint_(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "0", SDL_HINT_OVERRIDE) ||
            !setHint_(SDL_HINT_VIDEO_DRIVER, "windows", SDL_HINT_OVERRIDE)) {
            LogError("hints rejected");
            Stop();
            return false;
        }
        mainReady_();
        initialized_ = true; // SDL_Quit also cleans up a partial initialization.
        if (!init_(SDL_INIT_VIDEO)) {
            LogError("initialization failed");
            Stop();
            return false;
        }
        SDL_PropertiesID props = createProperties_();
        if (!props) {
            LogError("cannot allocate properties");
            Stop();
            return false;
        }
        const bool ok = setPointer_(props, SDL_PROP_WINDOW_CREATE_WIN32_HWND_POINTER, hwnd);
        window_ = ok ? createWindow_(props) : nullptr;
        destroyProperties_(props);
        if (!window_) {
            LogError("cannot attach the existing HWND");
            Stop();
            return false;
        }
        hwnd_ = hwnd;
        HWND returned = static_cast<HWND>(getPointer_(windowProperties_(window_),
            SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        if (returned != hwnd_) {
            Log("SDL returned a different HWND; startup refused");
            Stop();
            return false;
        }
        id_ = windowId_(window_);
        if (!id_) { Stop(); return false; }
        if (!setTitle_(window_, GameWindowTitle())) LogError("window title failed");
        int w = 0, h = 0;
        if (!DrawableSize(hwnd, w, h)) {
            LogError("SDL window has no drawable size");
            Stop();
            return false;
        }
        char msg[200] = {};
        sprintf_s(msg, sizeof(msg), "SDL3 %d attached to existing HWND; drawable %dx%d; Win32 dispatch retained",
            version_(), w, h);
        Log(msg);
        int keyCount = 0;
        if (!keyboard_(&keyCount) || keyCount < SDL_SCANCODE_COUNT) {
            LogError("required keyboard state unavailable");
            Stop();
            return false;
        }
        MouseInput().Start(GetSystemMetrics(SM_SWAPBUTTON) != 0);
        KeyboardInput().Start();
        Log("SDL3 mouse input available; owner-thread event and global-state sampling");
        Log("SDL3 keyboard polling available; Win32 text and virtual-key shortcuts retained");
        Log("SDL3 input ready; no DirectInput backend");
        return true;
    }

    bool DrawableSize(HWND hwnd, int& w, int& h) const {
        return window_ && hwnd == hwnd_ && OnOwnerThread() &&
            pixelSize_(window_, &w, &h) && w > 0 && h > 0;
    }

    void SetLogicalFrameSize(int width, int height) {
        // Pure geometry publication: callable by the game rendering thread.
        // SDL/window operations still belong exclusively to the HWND owner.
        logicalSize_.store((static_cast<std::uint32_t>(width)<<16) |
            static_cast<std::uint32_t>(height),std::memory_order_release);
    }

    bool Borderless() const { return borderless_; }

    // Only the owner thread changes the external HWND. No SDL fullscreen
    // mode, swap-chain recreation or display-mode change is required.
    bool ToggleBorderless() {
        if (!window_ || !OnOwnerThread() || !IsWindow(hwnd_) || IsIconic(hwnd_)) return false;
        ReleaseSoftwareCursor();
        MouseInput().Focus(false, 0, 0, 0);
        if (borderless_) {
            if (!RestoreWindowed()) return false;
            borderless_ = false;
            Log("window mode restored; previous placement and maximize state preserved");
            return true;
        }
        HMONITOR monitor = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info = {};
        info.cbSize = sizeof(info);
        if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
        oldPlacement_ = {};
        oldPlacement_.length = sizeof(oldPlacement_);
        if (!GetWindowPlacement(hwnd_, &oldPlacement_)) return false;
        oldStyle_ = GetWindowLongPtrW(hwnd_, GWL_STYLE);
        // Keep the fullscreen monitor chosen BEFORE restoring a maximized
        // window (its previous normal rectangle may be on another monitor).
        if (IsZoomed(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        const LONG_PTR style = (oldStyle_ & ~(WS_CAPTION | WS_THICKFRAME |
            WS_MAXIMIZEBOX | WS_MINIMIZEBOX | WS_SYSMENU | WS_MAXIMIZE)) | WS_POPUP;
        if (!SetStyle(style)) {
            SetWindowPlacement(hwnd_, &oldPlacement_);
            Log("fullscreen refused: window style change failed");
            return false;
        }
        const RECT r = info.rcMonitor;
        if (!SetWindowPos(hwnd_, HWND_TOP, r.left, r.top, r.right-r.left, r.bottom-r.top,
                SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW)) {
            RestoreWindowed();
            Log("fullscreen refused: monitor coverage failed");
            return false;
        }
        borderless_ = true;
        char msg[128] = {};
        sprintf_s(msg, sizeof(msg), "borderless fullscreen %ldx%ld at (%ld,%ld); logical frame follows window when dynamic view is enabled",
            r.right-r.left, r.bottom-r.top, r.left, r.top);
        Log(msg);
        return true;
    }

    // Called after the game resources (including its software cursor) are
    // initialized, and disabled before the game HWND is hidden on shutdown.
    void SetSoftwareCursorEnabled(bool enabled) {
        if (!window_ || !OnOwnerThread()) return;
        cursorEnabled_ = enabled;
        RefreshCursor();
    }

    void ReleaseSoftwareCursor() {
        if (!window_ || !OnOwnerThread()) return;
        ApplyCursorOwnership(false);
    }

    bool HandleSetCursor(HWND hwnd, HWND target, int hit) {
        if (!window_ || hwnd_ != hwnd || !OnOwnerThread()) return false;
        if (target != hwnd_ || hit != HTCLIENT) {
            ReleaseSoftwareCursor();
            return false; // DefWindowProc selects title bar / resize cursor.
        }
        const bool owns = CursorOverGameClient();
        ApplyCursorOwnership(owns);
        return owns;
    }

    void DrainEvents() {
        if (!window_ || !OnOwnerThread()) return;
        SDL_Event event = {};
        const bool samplingMouse = MouseInput().Active();
        float mouseX = 0, mouseY = 0;
        unsigned mouseButtons = 0;
        if (samplingMouse) {
            mouseButtons = LegacyMouseMask(globalMouse_(&mouseX, &mouseY));
            MouseInput().Focus(GetForegroundWindow() == hwnd_, mouseButtons,
                static_cast<LONG>(mouseX), static_cast<LONG>(mouseY));
        }
        // Nonblocking, bounded processing. SDL creates events by observing
        // messages forwarded to its subclass; it never replaces GetMessage.
        for (int i = 0; i < 256 && poll_(&event); ++i) {
            if (samplingMouse && (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                event.type == SDL_EVENT_MOUSE_BUTTON_UP) && event.button.windowID == id_) {
                const unsigned bit = event.button.button > 0 && event.button.button <= SDL_BUTTON_X2
                    ? LegacyMouseMask(SDL_BUTTON_MASK(event.button.button)) : 0;
                POINT p = {static_cast<LONG>(event.button.x), static_cast<LONG>(event.button.y)};
                if (bit && ClientToScreen(hwnd_, &p))
                    MouseInput().Button(bit, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN, p.x, p.y);
                continue;
            }
            if (samplingMouse && event.type == SDL_EVENT_MOUSE_WHEEL && event.wheel.windowID == id_) {
                // Wheel sign matches native platform deltas; the existing
                // game-specific direction convention remains in Mouse.cpp.
                const float y = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event.wheel.y : event.wheel.y;
                MouseInput().Wheel(y, static_cast<LONG>(mouseX), static_cast<LONG>(mouseY));
                continue;
            }
            if (event.type < SDL_EVENT_WINDOW_FIRST || event.type > SDL_EVENT_WINDOW_LAST ||
                event.window.windowID != id_) continue;
            switch (event.type) {
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {
                ++resizeEvents_;
                int w = 0, h = 0;
                if (DrawableSize(hwnd_, w, h) && (w != lastW_ || h != lastH_)) {
                    lastW_ = w; lastH_ = h;
                    char msg[96] = {};
                    sprintf_s(msg, sizeof(msg), "SDL3 resize event: drawable %dx%d", w, h);
                    const DWORD now = GetTickCount();
                    if (!lastResizeLog_ || now-lastResizeLog_ >= 500) {
                        Log(msg);
                        lastResizeLog_ = now;
                    }
                }
                break;
            }
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
                ++focusEvents_; Log("SDL3 focus gained"); break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                ++focusEvents_; Log("SDL3 focus lost"); break;
            case SDL_EVENT_WINDOW_MINIMIZED:
                Log("SDL3 window minimized"); break;
            case SDL_EVENT_WINDOW_RESTORED:
                Log("SDL3 window restored"); break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                ++closeEvents_; Log("SDL3 close observed; legacy close handler retained"); break;
            default: break;
            }
        }
        if (samplingMouse) {
            // Recover releases outside the client window, and update desktop
            // cursor position even when no SDL mouse motion event was queued.
            mouseButtons = LegacyMouseMask(globalMouse_(&mouseX, &mouseY));
            MouseInput().Focus(GetForegroundWindow() == hwnd_, mouseButtons,
                static_cast<LONG>(mouseX), static_cast<LONG>(mouseY));
            MouseInput().Global(mouseButtons, static_cast<LONG>(mouseX), static_cast<LONG>(mouseY));
        }
        if (KeyboardInput().Active()) {
            int numkeys = 0;
            const bool* state = keyboard_(&numkeys);
            const bool focused = GetForegroundWindow() == hwnd_ && GetFocus() == hwnd_;
            KeyboardInput().Publish(focused, state, numkeys, (mods_() & SDL_KMOD_NUM) != 0);
            ++keyboardSamples_;
        }
        RefreshCursor();
    }

    unsigned KeyboardSamples() const { return keyboardSamples_; }
    SDL_WindowID WindowId() const { return id_; }
    unsigned ResizeEvents() const { return resizeEvents_; }
    unsigned FocusEvents() const { return focusEvents_; }
    unsigned CloseEvents() const { return closeEvents_; }

    void Stop() {
        if (!OnOwnerThread()) return;
        MouseInput().Stop();
        KeyboardInput().Stop();
        SetSoftwareCursorEnabled(false);
        // An external SDL window is detached, not destroyed. Never call this
        // from the asynchronous legacy shutdown thread.
        if (window_) destroyWindow_(window_);
        window_ = nullptr;
        cursorEnabled_ = false;
        logicalSize_.store(0,std::memory_order_release);
        borderless_ = false;
        cursorState_ = SoftwareCursorState();
        cursorHideFailed_ = cursorShowFailed_ = false;
        hwnd_ = nullptr;
        id_ = 0;
        if (initialized_) {
            quitSubsystem_(SDL_INIT_VIDEO);
            if (!wasInit_(0)) quit_();
        }
        initialized_ = false;
        if (dll_) {
            FreeLibrary(dll_);
            dll_ = nullptr;
        }
        owner_ = 0;
    }

private:
    bool SetStyle(LONG_PTR style) const {
        SetLastError(0);
        return SetWindowLongPtrW(hwnd_, GWL_STYLE, style) != 0 || GetLastError() == 0;
    }
    bool RestoreWindowed() const {
        if (!SetStyle(oldStyle_ & ~WS_MAXIMIZE)) return false;
        if (!SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED)) return false;
        return SetWindowPlacement(hwnd_, &oldPlacement_) != FALSE;
    }
    bool CursorOverGameClient() const {
        POINT screen = {}, clientPoint = {};
        RECT client = {};
        if (!hwnd_ || !GetCursorPos(&screen) || !GetClientRect(hwnd_, &client)) return false;
        clientPoint = screen;
        if (!ScreenToClient(hwnd_, &clientPoint)) return false;
        const auto logical=logicalSize_.load(std::memory_order_acquire);
        const int logicalW=logical>>16, logicalH=logical&0xffff;
        if (logicalW > 0 && logicalH > 0) {
            const auto v = t5c::render::PresentOutputViewport(logicalW, logicalH, client.right, client.bottom);
            if (!v.Contains(clientPoint.x, clientPoint.y)) return false;
        }
        return OwnsSoftwareCursor(hwnd_, GetForegroundWindow(), WindowFromPoint(screen),
            cursorEnabled_, IsWindowVisible(hwnd_) != FALSE, IsIconic(hwnd_) != FALSE,
            client, clientPoint);
    }

    void RefreshCursor() {
        if (!window_ || !OnOwnerThread()) return;
        ApplyCursorOwnership(CursorOverGameClient());
    }

    void ApplyCursorOwnership(bool owns) {
        const bool before = cursorState_.Owned();
        cursorState_.Update(owns, cursorVisible_(),
            [this] {
                if (!hideCursor_() && !cursorHideFailed_) {
                    cursorHideFailed_ = true;
                    LogError("SDL hide cursor failed; using Win32 client cursor fallback");
                }
            },
            [this] {
                if (!showCursor_()) {
                    if (!cursorShowFailed_) {
                        cursorShowFailed_ = true;
                        LogError("SDL restore cursor failed");
                    }
                    return false;
                }
                // Restore an arrow immediately if we are still the foreground
                // game window and the native cursor was cleared (e.g. exit).
                // Non-client hit testing will choose the correct shape.
                if (GetForegroundWindow() == hwnd_ && !GetCursor())
                    SetCursor(LoadCursor(nullptr, IDC_ARROW));
                return true;
            },
            [] {
                if (GetCursor()) SetCursor(nullptr);
            });
        if (before != cursorState_.Owned())
            Log(cursorState_.Owned() ? "software cursor owns game client" : "native cursor restored");
    }

    static unsigned LegacyMouseMask(SDL_MouseButtonFlags flags) {
        return ((flags & SDL_BUTTON_LMASK) ? 1u : 0u) |
            ((flags & SDL_BUTTON_RMASK) ? 2u : 0u) |
            ((flags & SDL_BUTTON_MMASK) ? 4u : 0u) |
            ((flags & SDL_BUTTON_X1MASK) ? 8u : 0u);
    }
    bool OnOwnerThread() const { return owner_ && owner_ == GetCurrentThreadId(); }
    static void Log(const char* msg) { t5c::render::TraceRenderLaunch("sdl3", msg); }
    void LogError(const char* stage) const {
        char msg[320] = {};
        sprintf_s(msg, sizeof(msg), "%s: %.240s; SDL3 input required", stage,
            error_ ? error_() : "unknown SDL error");
        Log(msg);
    }
    template<typename Fn> bool Resolve(Fn& out, const char* name) {
        out = reinterpret_cast<Fn>(GetProcAddress(dll_, name));
        return out != nullptr;
    }
    bool Load() {
        if (dll_) return true;
        wchar_t path[MAX_PATH] = {};
        DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (!n || n >= MAX_PATH) return false;
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash) return false;
        const wchar_t name[] = L"SDL3.dll";
        const size_t prefix = static_cast<size_t>(slash + 1 - path);
        if (prefix + sizeof(name) / sizeof(wchar_t) > MAX_PATH) return false;
        memcpy(path + prefix, name, sizeof(name));
        // Use the packaged x86 DLL, never a search-path DLL.
        dll_ = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll_) return false;
        const bool ok = Resolve(mainReady_, "SDL_SetMainReady") &&
            Resolve(setHint_, "SDL_SetHintWithPriority") &&
            Resolve(init_, "SDL_Init") &&
            Resolve(quit_, "SDL_Quit") &&
            Resolve(quitSubsystem_, "SDL_QuitSubSystem") &&
            Resolve(wasInit_, "SDL_WasInit") &&
            Resolve(createProperties_, "SDL_CreateProperties") &&
            Resolve(setPointer_, "SDL_SetPointerProperty") &&
            Resolve(createWindow_, "SDL_CreateWindowWithProperties") &&
            Resolve(destroyProperties_, "SDL_DestroyProperties") &&
            Resolve(windowProperties_, "SDL_GetWindowProperties") &&
            Resolve(getPointer_, "SDL_GetPointerProperty") &&
            Resolve(windowId_, "SDL_GetWindowID") &&
            Resolve(setTitle_, "SDL_SetWindowTitle") &&
            Resolve(pixelSize_, "SDL_GetWindowSizeInPixels") &&
            Resolve(destroyWindow_, "SDL_DestroyWindow") &&
            Resolve(poll_, "SDL_PollEvent") &&
            Resolve(error_, "SDL_GetError") &&
            Resolve(version_, "SDL_GetVersion") &&
            Resolve(globalMouse_, "SDL_GetGlobalMouseState") &&
            Resolve(keyboard_, "SDL_GetKeyboardState") &&
            Resolve(mods_, "SDL_GetModState") &&
            Resolve(hideCursor_, "SDL_HideCursor") &&
            Resolve(showCursor_, "SDL_ShowCursor") &&
            Resolve(cursorVisible_, "SDL_CursorVisible");
        if (!ok || version_() < SDL_VERSIONNUM(3, 2, 0) || version_() >= SDL_VERSIONNUM(4, 0, 0)) {
            FreeLibrary(dll_);
            dll_ = nullptr;
            return false;
        }
        return true;
    }

    // Exact function-pointer types from the pinned SDL headers. There is no
    // link-time SDL import, so the existing client can still boot without it.
    decltype(&SDL_SetMainReady) mainReady_ = nullptr;
    decltype(&SDL_SetHintWithPriority) setHint_ = nullptr;
    decltype(&SDL_Init) init_ = nullptr;
    decltype(&SDL_Quit) quit_ = nullptr;
    decltype(&SDL_QuitSubSystem) quitSubsystem_ = nullptr;
    decltype(&SDL_WasInit) wasInit_ = nullptr;
    decltype(&SDL_CreateProperties) createProperties_ = nullptr;
    decltype(&SDL_SetPointerProperty) setPointer_ = nullptr;
    decltype(&SDL_CreateWindowWithProperties) createWindow_ = nullptr;
    decltype(&SDL_DestroyProperties) destroyProperties_ = nullptr;
    decltype(&SDL_GetWindowProperties) windowProperties_ = nullptr;
    decltype(&SDL_GetPointerProperty) getPointer_ = nullptr;
    decltype(&SDL_GetWindowID) windowId_ = nullptr;
    decltype(&SDL_SetWindowTitle) setTitle_ = nullptr;
    decltype(&SDL_GetWindowSizeInPixels) pixelSize_ = nullptr;
    decltype(&SDL_DestroyWindow) destroyWindow_ = nullptr;
    decltype(&SDL_PollEvent) poll_ = nullptr;
    decltype(&SDL_GetError) error_ = nullptr;
    decltype(&SDL_GetVersion) version_ = nullptr;
    decltype(&SDL_GetGlobalMouseState) globalMouse_ = nullptr;
    decltype(&SDL_GetKeyboardState) keyboard_ = nullptr;
    decltype(&SDL_GetModState) mods_ = nullptr;
    decltype(&SDL_HideCursor) hideCursor_ = nullptr;
    decltype(&SDL_ShowCursor) showCursor_ = nullptr;
    decltype(&SDL_CursorVisible) cursorVisible_ = nullptr;
    SoftwareCursorState cursorState_;
    bool cursorEnabled_ = false;
    bool cursorHideFailed_ = false, cursorShowFailed_ = false;
    unsigned keyboardSamples_ = 0;
    HMODULE dll_ = nullptr;
    SDL_Window* window_ = nullptr;
    HWND hwnd_ = nullptr;
    DWORD owner_ = 0;
    SDL_WindowID id_ = 0;
    bool initialized_ = false;
    int lastW_ = 0, lastH_ = 0;
    std::atomic<std::uint32_t> logicalSize_{0};
    bool borderless_ = false;
    LONG_PTR oldStyle_ = 0;
    WINDOWPLACEMENT oldPlacement_ = {};
    DWORD lastResizeLog_ = 0;
    unsigned resizeEvents_ = 0, focusEvents_ = 0, closeEvents_ = 0;
};

inline SdlWindowBridge& WindowHost() { static SdlWindowBridge host; return host; }
// WinMain owns teardown even on its early returns. The bridge's implicit
// destructor never calls SDL on a worker thread during forced process exit.
struct WindowHostLifetime {
    ~WindowHostLifetime() { WindowHost().Stop(); }
};

} }
#endif
