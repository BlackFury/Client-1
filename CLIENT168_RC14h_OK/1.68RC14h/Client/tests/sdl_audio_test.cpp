#include "T3Sound.h"
#include "SdlAudioBridge.h"
#include <atomic>
#include <cassert>
#include <cstdio>

struct Source : T3Filter {
    WAVEFORMATEX pcm = {};
    DWORD bytes;
    std::atomic<unsigned> reads{0};
    Source(WORD bits, WORD channels, DWORD hz, DWORD frames) {
        pcm.wFormatTag = WAVE_FORMAT_PCM;
        pcm.wBitsPerSample = bits;
        pcm.nChannels = channels;
        pcm.nSamplesPerSec = hz;
        pcm.nBlockAlign = channels * (bits / 8);
        pcm.nAvgBytesPerSec = hz * pcm.nBlockAlign;
        bytes = frames * pcm.nBlockAlign;
    }
    void LoadSegment(DWORD start, DWORD end, LPBYTE out) override {
        assert(start < end && end <= bytes);
        assert(start % pcm.nBlockAlign == 0 && end % pcm.nBlockAlign == 0);
        memset(out, pcm.wBitsPerSample == 8 ? 128 : 0, end - start);
        ++reads;
    }
    DWORD GetSize() override { return bytes; }
    LPWAVEFORMATEX GetWaveFormatEx() override { return &pcm; }
};

int main(int argc, char**) {
    using namespace t5c::audio;
    std::string err;
    T3SoundBuffer surviving;
    if (argc > 1) {
        SetEnvironmentVariableA("SDL_AUDIO_DRIVER", "t5c-no-such-driver");
        {
            T3SoundManager m;
            assert(!m.Create(nullptr, 44100, 16, 2, err));
            assert(!(m.fFlag & TS_SOUNDDRIVER));
            Source silent(8, 1, 11025, 20);
            surviving.Create(&silent, TS_MEMORY, 1000);
            surviving.Play(FALSE);
            assert(!surviving.IsPlaying());
        }
        T5CQuitAudioOnOwner();
        puts("Missing audio device is nonfatal.");
        return 0;
    }
    SetEnvironmentVariableA("SDL_AUDIO_DRIVER", "dummy");
    assert(LegacyGain(0) == 1.0f && LegacyGain(-10000) == 0.0f);
    assert(LegacyGain(-2000) > 0.099f && LegacyGain(-2000) < 0.101f);
    Source mono(8, 1, 11025, 2205);
    Source stereo(16, 2, 44100, 4410);
    Source invalid(24, 2, 44100, 100);
    {
        T3SoundManager m;
        assert(m.Create(nullptr, 44100, 16, 2, err));
        assert(Device().Opened());
        T3SoundBuffer effect, copy, music, broken;
        broken.Create(&invalid, TS_MEMORY, 1000);
        assert(!broken.dwType);
        effect.Create(&mono, TS_MEMORY, 1000);
        assert(effect.dwType == TS_MEMORY);
        assert(mono.reads == 1);
        assert(copy.Duplicate(effect));
        effect.SetVolume(static_cast<DWORD>(-2000));
        effect.Play(FALSE);
        copy.Play(FALSE);
        assert(effect.IsPlaying() && copy.IsPlaying());
        auto until = GetTickCount64() + 3000;
        while ((effect.IsPlaying() || copy.IsPlaying()) && GetTickCount64() < until) Sleep(20);
        assert(!effect.IsPlaying() && !copy.IsPlaying());
        assert(mono.reads == 1);
        music.Create(&stereo, TS_STREAMING, 1000);
        assert(!stereo.reads);
        music.Play(TRUE);
        effect.Play(FALSE);
        assert(music.IsPlaying() && effect.IsPlaying());
        assert(stereo.reads >= 5); // short source wraps during a 500 ms prefill
        unsigned before = stereo.reads;
        Sleep(650);
        assert(music.IsPlaying() && stereo.reads > before);
        music.Stop();
        before = stereo.reads;
        Sleep(150);
        assert(!music.IsPlaying() && stereo.reads == before);
        music.Play(TRUE);
        assert(music.IsPlaying() && stereo.reads > before);
        music.Release();
        assert(!music.IsPlaying() && !music.dwType);
        surviving.Create(&stereo, TS_STREAMING, 1000);
        surviving.Play(TRUE);
        assert(surviving.IsPlaying());
    } // manager joins queue worker and invalidates still-live voice
    assert(!Device().Opened());
    assert(!surviving.IsPlaying() && !surviving.dwType);
    surviving.Release();
    T5CQuitAudioOnOwner();
    puts("SDL3 PCM mono/stereo, mixing, volume scale, looping, duplication, stop, shutdown passed.");
}
