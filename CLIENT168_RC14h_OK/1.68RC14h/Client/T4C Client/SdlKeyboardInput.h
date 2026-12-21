#ifndef T5C_SDL_KEYBOARD_INPUT_H
#define T5C_SDL_KEYBOARD_INPUT_H

#include <SDL3/SDL_scancode.h>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>

namespace t5c { namespace platform {

// Physical SDL scancodes to the game action engine's stable 256-byte bitmap.
// This is an adapter for the existing action engine, not a DirectInput device.
// Keep key positions separate from text/accelerators, which still use the
// original Windows character and virtual-key messages (including AZERTY).
enum GameKey : unsigned char {
    KeyLeftControl = 0x1D,
    KeyRightControl = 0x9D,
    KeyLeftShift = 0x2A,
    KeyRightShift = 0x36,
    KeyDown = 0xD0,
    KeyUp = 0xC8,
    KeyLeft = 0xCB,
    KeyRight = 0xCD,
    KeyHome = 0xC7,
    KeyEnd = 0xCF,
    KeyPageUp = 0xC9,
    KeyPageDown = 0xD1,
    KeyInsert = 0xD2,
    KeyDelete = 0xD3,
    KeyKeypad1 = 0x4F,
    KeyKeypad2 = 0x50,
    KeyKeypad3 = 0x51,
    KeyKeypad4 = 0x4B,
    KeyKeypad5 = 0x4C,
    KeyKeypad6 = 0x4D,
    KeyKeypad7 = 0x47,
    KeyKeypad8 = 0x48,
    KeyKeypad9 = 0x49,
    KeyF1 = 0x3B,
    KeyF2 = 0x3C,
    KeyF3 = 0x3D,
    KeyF4 = 0x3E,
    KeyF5 = 0x3F,
    KeyF6 = 0x40,
    KeyF7 = 0x41,
    KeyF8 = 0x42,
    KeyF9 = 0x43,
    KeyF10 = 0x44,
    KeyF11 = 0x57,
    KeyF12 = 0x58
};

struct LegacyKeyMapping { SDL_Scancode sdl; unsigned char legacy; };
inline const LegacyKeyMapping* LegacyKeyboardMap(size_t& count) {
    static constexpr LegacyKeyMapping map[] = {
        {SDL_SCANCODE_ESCAPE, 0x01},
        {SDL_SCANCODE_1, 0x02}, {SDL_SCANCODE_2, 0x03}, {SDL_SCANCODE_3, 0x04},
        {SDL_SCANCODE_4, 0x05}, {SDL_SCANCODE_5, 0x06}, {SDL_SCANCODE_6, 0x07},
        {SDL_SCANCODE_7, 0x08}, {SDL_SCANCODE_8, 0x09}, {SDL_SCANCODE_9, 0x0A},
        {SDL_SCANCODE_0, 0x0B}, {SDL_SCANCODE_MINUS, 0x0C}, {SDL_SCANCODE_EQUALS, 0x0D},
        {SDL_SCANCODE_BACKSPACE, 0x0E}, {SDL_SCANCODE_TAB, 0x0F},
        {SDL_SCANCODE_Q, 0x10}, {SDL_SCANCODE_W, 0x11}, {SDL_SCANCODE_E, 0x12},
        {SDL_SCANCODE_R, 0x13}, {SDL_SCANCODE_T, 0x14}, {SDL_SCANCODE_Y, 0x15},
        {SDL_SCANCODE_U, 0x16}, {SDL_SCANCODE_I, 0x17}, {SDL_SCANCODE_O, 0x18},
        {SDL_SCANCODE_P, 0x19}, {SDL_SCANCODE_LEFTBRACKET, 0x1A}, {SDL_SCANCODE_RIGHTBRACKET, 0x1B},
        {SDL_SCANCODE_RETURN, 0x1C}, {SDL_SCANCODE_LCTRL, KeyLeftControl},
        {SDL_SCANCODE_A, 0x1E}, {SDL_SCANCODE_S, 0x1F}, {SDL_SCANCODE_D, 0x20},
        {SDL_SCANCODE_F, 0x21}, {SDL_SCANCODE_G, 0x22}, {SDL_SCANCODE_H, 0x23},
        {SDL_SCANCODE_J, 0x24}, {SDL_SCANCODE_K, 0x25}, {SDL_SCANCODE_L, 0x26},
        {SDL_SCANCODE_SEMICOLON, 0x27}, {SDL_SCANCODE_APOSTROPHE, 0x28}, {SDL_SCANCODE_GRAVE, 0x29},
        {SDL_SCANCODE_LSHIFT, KeyLeftShift}, {SDL_SCANCODE_BACKSLASH, 0x2B},
        {SDL_SCANCODE_Z, 0x2C}, {SDL_SCANCODE_X, 0x2D}, {SDL_SCANCODE_C, 0x2E},
        {SDL_SCANCODE_V, 0x2F}, {SDL_SCANCODE_B, 0x30}, {SDL_SCANCODE_N, 0x31},
        {SDL_SCANCODE_M, 0x32}, {SDL_SCANCODE_COMMA, 0x33}, {SDL_SCANCODE_PERIOD, 0x34},
        {SDL_SCANCODE_SLASH, 0x35}, {SDL_SCANCODE_RSHIFT, KeyRightShift},
        {SDL_SCANCODE_KP_MULTIPLY, 0x37}, {SDL_SCANCODE_LALT, 0x38}, {SDL_SCANCODE_SPACE, 0x39},
        {SDL_SCANCODE_CAPSLOCK, 0x3A},
        {SDL_SCANCODE_F1, KeyF1}, {SDL_SCANCODE_F2, KeyF2}, {SDL_SCANCODE_F3, KeyF3},
        {SDL_SCANCODE_F4, KeyF4}, {SDL_SCANCODE_F5, KeyF5}, {SDL_SCANCODE_F6, KeyF6},
        {SDL_SCANCODE_F7, KeyF7}, {SDL_SCANCODE_F8, KeyF8}, {SDL_SCANCODE_F9, KeyF9},
        {SDL_SCANCODE_F10, KeyF10}, {SDL_SCANCODE_NUMLOCKCLEAR, 0x45}, {SDL_SCANCODE_SCROLLLOCK, 0x46},
        {SDL_SCANCODE_KP_7, KeyKeypad7}, {SDL_SCANCODE_KP_8, KeyKeypad8}, {SDL_SCANCODE_KP_9, KeyKeypad9},
        {SDL_SCANCODE_KP_MINUS, 0x4A}, {SDL_SCANCODE_KP_4, KeyKeypad4},
        {SDL_SCANCODE_KP_5, KeyKeypad5}, {SDL_SCANCODE_KP_6, KeyKeypad6}, {SDL_SCANCODE_KP_PLUS, 0x4E},
        {SDL_SCANCODE_KP_1, KeyKeypad1}, {SDL_SCANCODE_KP_2, KeyKeypad2}, {SDL_SCANCODE_KP_3, KeyKeypad3},
        {SDL_SCANCODE_KP_0, 0x52}, {SDL_SCANCODE_KP_PERIOD, 0x53},
        {SDL_SCANCODE_NONUSBACKSLASH, 0x56}, {SDL_SCANCODE_F11, KeyF11}, {SDL_SCANCODE_F12, KeyF12},
        {SDL_SCANCODE_F13, 0x64}, {SDL_SCANCODE_F14, 0x65}, {SDL_SCANCODE_F15, 0x66},
        {SDL_SCANCODE_KP_ENTER, 0x9C}, {SDL_SCANCODE_RCTRL, KeyRightControl},
        {SDL_SCANCODE_KP_DIVIDE, 0xB5}, {SDL_SCANCODE_PRINTSCREEN, 0xB7}, {SDL_SCANCODE_RALT, 0xB8},
        {SDL_SCANCODE_PAUSE, 0xC5}, {SDL_SCANCODE_HOME, KeyHome}, {SDL_SCANCODE_UP, KeyUp},
        {SDL_SCANCODE_PAGEUP, KeyPageUp}, {SDL_SCANCODE_LEFT, KeyLeft}, {SDL_SCANCODE_RIGHT, KeyRight},
        {SDL_SCANCODE_END, KeyEnd}, {SDL_SCANCODE_DOWN, KeyDown}, {SDL_SCANCODE_PAGEDOWN, KeyPageDown},
        {SDL_SCANCODE_INSERT, KeyInsert}, {SDL_SCANCODE_DELETE, KeyDelete},
        {SDL_SCANCODE_LGUI, 0xDB}, {SDL_SCANCODE_RGUI, 0xDC}, {SDL_SCANCODE_APPLICATION, 0xDD}
    };
    count = sizeof(map)/sizeof(map[0]);
    return map;
}

// Single owner-thread publisher, synchronized readers (legacy maintenance
// and UI workers). A reader never accesses SDL's mutable internal array.
class SdlKeyboardInput final {
public:
    bool Active() const { return active_.load(std::memory_order_acquire); }
    void Start() {
        std::lock_guard<std::mutex> guard(lock_);
        Clear();
        active_.store(true, std::memory_order_release);
    }
    void Stop() {
        std::lock_guard<std::mutex> guard(lock_);
        active_.store(false, std::memory_order_release);
        Clear();
    }
    void FocusLost() {
        std::lock_guard<std::mutex> guard(lock_);
        Clear();
    }
    void Publish(bool focused, const bool* states, int numkeys, bool numLock) {
        std::lock_guard<std::mutex> guard(lock_);
        if (!Active()) return;
        if (!focused || !states || numkeys <= 0) { Clear(); return; }
        std::array<unsigned char, 256> next{};
        size_t count = 0;
        const LegacyKeyMapping* mapping = LegacyKeyboardMap(count);
        for (size_t i = 0; i < count; ++i) {
            const int scan = static_cast<int>(mapping[i].sdl);
            if (scan >= 0 && scan < numkeys && states[scan]) next[mapping[i].legacy] = 0x80;
        }
        // Ignore keys already held when regaining focus until their release.
        if (!focused_) suppressed_ = next;
        focused_ = true;
        numLock_ = numLock;
        for (size_t i = 0; i < next.size(); ++i) {
            suppressed_[i] &= next[i];
            bitmap_[i] = next[i] & ~suppressed_[i];
        }
    }
    bool Read(char* bitmap, bool* numLock = nullptr) {
        std::lock_guard<std::mutex> guard(lock_);
        std::memcpy(bitmap, bitmap_.data(), bitmap_.size());
        if (numLock) *numLock = numLock_;
        return Active();
    }
private:
    void Clear() {
        focused_ = false;
        numLock_ = false;
        bitmap_.fill(0);
        suppressed_.fill(0);
    }
    std::mutex lock_;
    std::atomic<bool> active_{false};
    bool focused_ = false, numLock_ = false;
    std::array<unsigned char, 256> bitmap_{}, suppressed_{};
};
inline SdlKeyboardInput& KeyboardInput() { static SdlKeyboardInput input; return input; }
} }
#endif
