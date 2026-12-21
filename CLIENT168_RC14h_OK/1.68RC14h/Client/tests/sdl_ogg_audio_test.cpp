#include "VorbisAudioSource.h"
#include "SdlAudioBridge.h"
#include <cassert>
#include <cstdio>

int main(int argc, char** argv) {
    using namespace t5c::audio;
    assert(argc == 4); // isolated cwd, mono fixture, stereo fixture
    assert(SetCurrentDirectoryA(argv[1]));
    assert(CreateDirectoryA("gamefiles", nullptr) || GetLastError() == ERROR_ALREADY_EXISTS);
    assert(CreateDirectoryA("gamefiles\\audio", nullptr) || GetLastError() == ERROR_ALREADY_EXISTS);
    assert(VorbisPath("Sadness Music") == "gamefiles\\audio\\s-sadness music.ogg");
    assert(VorbisPath("../x:y") == "gamefiles\\audio\\s-~2e~2e~2fx~3ay.ogg");
    assert(VorbisPath("CON") == "gamefiles\\audio\\s-con.ogg");
    assert(VorbisPath("~2f") != VorbisPath("/"));

    VorbisAudioSource effect, music, missing;
    assert(missing.OpenForSoundId("missing") == VorbisAudioSource::OpenResult::Missing);
    FILE* invalid = nullptr;
    assert(fopen_s(&invalid, VorbisPath("bad").c_str(), "wb") == 0 && invalid);
    fputs("not ogg", invalid);
    fclose(invalid);
    assert(missing.OpenForSoundId("bad") == VorbisAudioSource::OpenResult::Invalid);
    assert(!missing.Ready());
    assert(CopyFileA(argv[2], VorbisPath("Test Effect").c_str(), FALSE));
    assert(CopyFileA(argv[3], VorbisPath("Sadness Music").c_str(), FALSE));
    assert(effect.OpenForSoundId("TEST EFFECT") == VorbisAudioSource::OpenResult::Ready);
    assert(music.OpenForSoundId("Sadness Music") == VorbisAudioSource::OpenResult::Ready);
    assert(effect.GetWaveFormatEx()->nChannels == 1 && effect.GetWaveFormatEx()->nSamplesPerSec == 22050);
    assert(music.GetWaveFormatEx()->nChannels == 2 && music.GetSize() == 52920 * 4);
    std::vector<BYTE> first(2000), second(2000);
    assert(music.ReadSegment(0, 2000, first.data()));
    assert(music.ReadSegment(2000, 4000, second.data()));
    assert(music.ReadSegment(0, 2000, second.data()));
    assert(first == second);
    bool nonzero = false;
    for (auto v : first) nonzero = nonzero || v != 0;
    assert(nonzero);
    assert(!music.ReadSegment(1, 2001, second.data()));

    std::string err;
    {
        T3SoundManager manager;
        assert(manager.Create(nullptr, 44100, 16, 2, err));
        T3SoundBuffer e, m;
        e.Create(&effect, TS_MEMORY, 1000);
        m.Create(&music, TS_STREAMING, 1000);
        assert(e.dwType == TS_MEMORY && m.dwType == TS_STREAMING);
        e.Play(FALSE);
        m.Play(TRUE);
        assert(e.IsPlaying() && m.IsPlaying());
        auto until = GetTickCount64() + 3000;
        while (e.IsPlaying() && GetTickCount64() < until) Sleep(20);
        assert(!e.IsPlaying() && m.IsPlaying());
        Sleep(1700); // exceeds 1.2-second track: actual refill/loop
        assert(m.IsPlaying());
        m.Stop();
        assert(!m.IsPlaying());
        m.Play(TRUE);
        assert(m.IsPlaying());
        Sleep(100);
        m.Release();
        e.Release();
    }
    T5CQuitAudioOnOwner();
    puts("Rust Ogg source -> actual SDL3 buffer: mono effect, stereo music, loop refill, stop/restart, missing/invalid override passed.");
}
