#include "T3Sound.h"
#include "SdlAudioBridge.h"

T3SoundManager* ug_T3SoundManager = NULL;
DWORD ThreadJTimeStamp = 0;

namespace {
struct Guard {
    CRITICAL_SECTION& cs;
    explicit Guard(CRITICAL_SECTION& c) : cs(c) { EnterCriticalSection(&cs); }
    ~Guard() { LeaveCriticalSection(&cs); }
};
using t5c::audio::Device;
using t5c::audio::SdlAudioDevice;
}

T3SoundManager::T3SoundManager()
    : FadeOut(nullptr), SoundVolume(0), Modifier(0), MaxVolume(0), fFlag(0),
      hEvent(nullptr), thread_(nullptr), effectLogged_(false), musicLogged_(false) {
    InitializeCriticalSection(&csInternal);
}

T3SoundManager::~T3SoundManager() {
    // Unlike the historical polling worker, join the real thread before
    // freeing any stream, filter or critical section it might access.
    if (hEvent) SetEvent(hEvent);
    if (thread_) {
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
    }
    {
        Guard lock(csInternal);
        FadeOut = nullptr;
        while (!voices_.empty()) voices_.back()->ReleaseLocked();
        fFlag = 0;
        Device().CloseDevice();
    }
    if (hEvent) CloseHandle(hEvent);
    DeleteCriticalSection(&csInternal);
    if (ug_T3SoundManager == this) ug_T3SoundManager = nullptr;
}

bool T3SoundManager::Create(HWND, DWORD, WORD, WORD, std::string& error) {
    ug_T3SoundManager = this;
    if (fFlag & TS_SOUNDDRIVER) return true;
    if (!Device().Open(error)) {
        SdlAudioDevice::LogError("SDL3 audio unavailable; client can continue muted");
        return false;
    }
    hEvent = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    if (hEvent) thread_ = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, Worker, this, 0, nullptr));
    if (!thread_) {
        error = "Cannot start SDL3 audio queue worker";
        if (hEvent) { CloseHandle(hEvent); hEvent = nullptr; }
        Device().CloseDevice();
        return false;
    }
    fFlag = TS_SOUNDDRIVER;
    return true;
}

unsigned __stdcall T3SoundManager::Worker(void* ptr) {
    T3SoundManager& m = *static_cast<T3SoundManager*>(ptr);
    while (WaitForSingleObject(m.hEvent, 25) == WAIT_TIMEOUT) m.Tick();
    SdlAudioDevice::Log("audio queue worker exited");
    return 0;
}

void T3SoundManager::Tick() {
    const DWORD start = GetTickCount();
    Guard lock(csInternal);
    for (T3SoundBuffer* voice : voices_) voice->TickLocked();
    // Legacy fades are applied using the original hundredths-of-dB scale.
    if (FadeOut) {
        FadeOut->SetVolume(SoundVolume);
        SoundVolume += Modifier;
        if (Modifier < 0 && SoundVolume < -2000) {
            T3SoundBuffer* ended = FadeOut;
            FadeOut = nullptr;
            ended->ReleaseLocked();
        } else if (Modifier >= 0 && SoundVolume > MaxVolume) FadeOut = nullptr;
    }
    ThreadJTimeStamp = GetTickCount() - start;
}

void T3SoundManager::FadeOutF(T3SoundBuffer* s, int volume) {
    Guard lock(csInternal);
    if (FadeOut && FadeOut != s) FadeOut->StopLocked();
    FadeOut = s && s->manager_ == this ? s : nullptr;
    SoundVolume = volume;
    Modifier = -50;
}

void T3SoundManager::FadeInF(T3SoundBuffer* s, int volume) {
    Guard lock(csInternal);
    if (FadeOut && FadeOut != s) FadeOut->StopLocked();
    FadeOut = s && s->manager_ == this ? s : nullptr;
    SoundVolume = -2000;
    MaxVolume = volume;
    Modifier = 50;
    if (FadeOut) {
        FadeOut->SetVolume(SoundVolume);
        FadeOut->Play(TRUE);
    }
}

void T5CQuitAudioOnOwner() {
    if (ug_T3SoundManager) delete ug_T3SoundManager; // early return before normal cleanup
    Device().QuitOnOwner();
}
