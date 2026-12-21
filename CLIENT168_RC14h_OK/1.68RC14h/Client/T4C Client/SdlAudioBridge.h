#ifndef T5C_SDL_AUDIO_BRIDGE_H
#define T5C_SDL_AUDIO_BRIDGE_H

#include <windows.h>
#include <mmreg.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cmath>
#include <string>
#include "RenderLaunch.h"

namespace t5c { namespace audio {

// PCM is the only dependency of the playback engine. VSB/WAV are sources;
// a future Vorbis decoder can supply the same interleaved frames.
inline bool PcmSpec(const WAVEFORMATEX& pcm, SDL_AudioSpec& spec) {
    if (pcm.wFormatTag != WAVE_FORMAT_PCM ||
        (pcm.nChannels != 1 && pcm.nChannels != 2) ||
        (pcm.wBitsPerSample != 8 && pcm.wBitsPerSample != 16) ||
        pcm.nSamplesPerSec < 1000 || pcm.nSamplesPerSec > 192000 ||
        pcm.nBlockAlign != pcm.nChannels * (pcm.wBitsPerSample / 8) ||
        pcm.nAvgBytesPerSec != pcm.nSamplesPerSec * pcm.nBlockAlign) return false;
    spec.format = pcm.wBitsPerSample == 8 ? SDL_AUDIO_U8 : SDL_AUDIO_S16LE;
    spec.channels = pcm.nChannels;
    spec.freq = static_cast<int>(pcm.nSamplesPerSec);
    return true;
}

inline float LegacyGain(LONG hundredthsDb) {
    if (hundredthsDb <= -10000) return 0.0f;
    if (hundredthsDb >= 0) return 1.0f;
    return static_cast<float>(std::pow(10.0, hundredthsDb / 2000.0));
}

// One logical playback device; SDL resamples and mixes bound voices. No
// sound hardware is required to start the game. Initialization/quit belongs
// to WinMain; stream and device calls may run on game/cleanup workers.
class SdlAudioDevice {
public:
    bool Open(std::string& error) {
        if (device_) return true;
        if (!dll_ && !Load()) { error = "SDL3 audio API unavailable"; return false; }
        if (!initialized_) {
            mainReady_();
            if (!init_(SDL_INIT_AUDIO)) { error = Error(); return false; }
            initialized_ = true;
        }
        device_ = open_(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
        if (!device_) { error = Error(); return false; }
        char msg[256] = {};
        sprintf_s(msg, "SDL3 audio device opened; driver=%s; no DirectSound backend",
            driver_() ? driver_() : "unknown");
        Log(msg);
        return true;
    }

    void CloseDevice() {
        if (device_) { close_(device_); device_ = 0; Log("SDL3 audio device closed"); }
    }

    void QuitOnOwner() {
        CloseDevice();
        if (initialized_) {
            quitSubsystem_(SDL_INIT_AUDIO);
            initialized_ = false;
        }
        if (dll_) {
            if (wasInit_ && quit_ && !wasInit_(0)) quit_();
            FreeLibrary(dll_);
            dll_ = nullptr;
        }
    }

    SDL_AudioStream* Create(const WAVEFORMATEX& pcm) {
        SDL_AudioSpec spec = {};
        if (!device_ || !PcmSpec(pcm, spec)) return nullptr;
        return create_(&spec, &spec); // binding updates destination; permit prequeue
    }
    void Destroy(SDL_AudioStream* stream) { if (stream) destroy_(stream); }
    bool Start(SDL_AudioStream* stream) { return device_ && bind_(device_, stream); }
    void Stop(SDL_AudioStream* stream) {
        if (stream) { unbind_(stream); clear_(stream); }
    }
    bool Put(SDL_AudioStream* stream, const void* data, int bytes) {
        return put_(stream, data, bytes);
    }
    bool Flush(SDL_AudioStream* stream) { return flush_(stream); }
    int Queued(SDL_AudioStream* stream) { return queued_(stream); }
    int Available(SDL_AudioStream* stream) { return available_(stream); }
    bool Gain(SDL_AudioStream* stream, LONG value) { return gain_(stream, LegacyGain(value)); }
    const char* Error() const { return error_ ? error_() : "SDL3 unavailable"; }
    bool Opened() const { return device_ != 0; }
    static void Log(const char* msg) { t5c::render::TraceRenderLaunch("audio", msg); }
    void LogError(const char* msg) const {
        char buf[320] = {};
        sprintf_s(buf, "%s: %.240s", msg, Error());
        Log(buf);
    }

private:
    template<typename Fn> bool Resolve(Fn& out, const char* name) {
        out = reinterpret_cast<Fn>(GetProcAddress(dll_, name));
        return out != nullptr;
    }
    bool Load() {
        wchar_t path[MAX_PATH] = {};
        DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (!n || n >= MAX_PATH) return false;
        wchar_t* slash = wcsrchr(path, L'\\');
        if (!slash) return false;
        const wchar_t name[] = L"SDL3.dll";
        if (static_cast<size_t>(slash + 1 - path) + sizeof(name)/sizeof(wchar_t) > MAX_PATH) return false;
        memcpy(slash + 1, name, sizeof(name));
        dll_ = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll_) return false;
#define AUDIO_SYMBOL(member, fn) Resolve(member, #fn)
        bool ok = AUDIO_SYMBOL(mainReady_, SDL_SetMainReady) &&
            AUDIO_SYMBOL(init_, SDL_InitSubSystem) &&
            AUDIO_SYMBOL(quitSubsystem_, SDL_QuitSubSystem) &&
            AUDIO_SYMBOL(wasInit_, SDL_WasInit) && AUDIO_SYMBOL(quit_, SDL_Quit) &&
            AUDIO_SYMBOL(open_, SDL_OpenAudioDevice) && AUDIO_SYMBOL(close_, SDL_CloseAudioDevice) &&
            AUDIO_SYMBOL(create_, SDL_CreateAudioStream) && AUDIO_SYMBOL(destroy_, SDL_DestroyAudioStream) &&
            AUDIO_SYMBOL(bind_, SDL_BindAudioStream) && AUDIO_SYMBOL(unbind_, SDL_UnbindAudioStream) &&
            AUDIO_SYMBOL(put_, SDL_PutAudioStreamData) && AUDIO_SYMBOL(flush_, SDL_FlushAudioStream) &&
            AUDIO_SYMBOL(clear_, SDL_ClearAudioStream) && AUDIO_SYMBOL(queued_, SDL_GetAudioStreamQueued) &&
            AUDIO_SYMBOL(available_, SDL_GetAudioStreamAvailable) &&
            AUDIO_SYMBOL(gain_, SDL_SetAudioStreamGain) && AUDIO_SYMBOL(error_, SDL_GetError) &&
            AUDIO_SYMBOL(driver_, SDL_GetCurrentAudioDriver);
#undef AUDIO_SYMBOL
        if (!ok) { FreeLibrary(dll_); dll_ = nullptr; error_ = nullptr; }
        return ok;
    }
    HMODULE dll_ = nullptr;
    SDL_AudioDeviceID device_ = 0;
    bool initialized_ = false;
    decltype(&SDL_SetMainReady) mainReady_ = nullptr;
    decltype(&SDL_InitSubSystem) init_ = nullptr;
    decltype(&SDL_QuitSubSystem) quitSubsystem_ = nullptr;
    decltype(&SDL_WasInit) wasInit_ = nullptr;
    decltype(&SDL_Quit) quit_ = nullptr;
    decltype(&SDL_OpenAudioDevice) open_ = nullptr;
    decltype(&SDL_CloseAudioDevice) close_ = nullptr;
    decltype(&SDL_CreateAudioStream) create_ = nullptr;
    decltype(&SDL_DestroyAudioStream) destroy_ = nullptr;
    decltype(&SDL_BindAudioStream) bind_ = nullptr;
    decltype(&SDL_UnbindAudioStream) unbind_ = nullptr;
    decltype(&SDL_PutAudioStreamData) put_ = nullptr;
    decltype(&SDL_FlushAudioStream) flush_ = nullptr;
    decltype(&SDL_ClearAudioStream) clear_ = nullptr;
    decltype(&SDL_GetAudioStreamQueued) queued_ = nullptr;
    decltype(&SDL_GetAudioStreamAvailable) available_ = nullptr;
    decltype(&SDL_SetAudioStreamGain) gain_ = nullptr;
    decltype(&SDL_GetError) error_ = nullptr;
    decltype(&SDL_GetCurrentAudioDriver) driver_ = nullptr;
};

inline SdlAudioDevice& Device() {
    // All static legacy sounds can be destroyed after WinMain has torn down
    // SDL. The device is explicitly closed; only this empty holder persists.
    static SdlAudioDevice* const instance = new SdlAudioDevice;
    return *instance;
}

} }
#endif
