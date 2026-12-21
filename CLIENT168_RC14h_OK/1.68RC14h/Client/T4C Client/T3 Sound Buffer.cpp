#include "T3Sound.h"
#include "SdlAudioBridge.h"
#include <algorithm>
#include <limits.h>

namespace {
struct Guard {
    CRITICAL_SECTION& cs;
    explicit Guard(CRITICAL_SECTION& c) : cs(c) { EnterCriticalSection(&cs); }
    ~Guard() { LeaveCriticalSection(&cs); }
};
using t5c::audio::Device;
using t5c::audio::SdlAudioDevice;
const DWORD MAX_CLIP_BYTES = 64u * 1024u * 1024u;
}

T3SoundBuffer::T3SoundBuffer()
    : dwType(0), manager_(nullptr), stream_(nullptr), source_(nullptr),
      format_(), size_(0), position_(0), target_(0), volume_(0),
      loop_(false), playing_(false) {}

T3SoundBuffer::~T3SoundBuffer() { Release(); }

void T3SoundBuffer::Create(T3Filter* filter, DWORD type, DWORD bufferTime) {
    Release();
    if (!filter || !ug_T3SoundManager) return;
    T3SoundManager& m = *ug_T3SoundManager;
    Guard lock(m.csInternal);
    if (!(m.fFlag & TS_SOUNDDRIVER)) return;
    LPWAVEFORMATEX fmt = filter->GetWaveFormatEx();
    SDL_AudioSpec spec = {};
    if (!fmt || !t5c::audio::PcmSpec(*fmt, spec)) {
        SdlAudioDevice::Log("invalid or unsupported PCM format; sound skipped");
        return;
    }
    const DWORD size = filter->GetSize() / fmt->nBlockAlign * fmt->nBlockAlign;
    if (!size || (!(type & TS_STREAMING) && size > MAX_CLIP_BYTES)) {
        SdlAudioDevice::Log("empty or oversized PCM clip; sound skipped");
        return;
    }
    // Queue at most 500 ms per looping voice. Keep streaming tracks in the
    // VSB/WAV/Ogg source instead of duplicating an entire music track.
    format_ = *fmt;
    size_ = size;
    const DWORD ms = bufferTime && bufferTime < 500 ? bufferTime : 500;
    target_ = static_cast<DWORD>((static_cast<ULONGLONG>(format_.nAvgBytesPerSec) * ms / 1000)
        / format_.nBlockAlign * format_.nBlockAlign);
    if (target_ < format_.nBlockAlign) target_ = format_.nBlockAlign;
    dwType = type & (TS_STREAMING | TS_MEMORY);
    if (dwType & TS_STREAMING) {
        source_ = filter;
    } else {
        pcm_ = std::make_shared<std::vector<BYTE> >(size_, format_.wBitsPerSample == 8 ? 128 : 0);
        if (!filter->ReadSegment(0, size_, pcm_->data())) {
            SdlAudioDevice::Log("PCM source read failed; sound skipped");
            ReleaseLocked();
            return;
        }
    }
    scratch_.resize(target_);
    stream_ = Device().Create(format_);
    if (!stream_) {
        Device().LogError("SDL3 stream create failed");
        ReleaseLocked();
        return;
    }
    manager_ = &m;
    m.voices_.push_back(this);
    Device().Gain(stream_, volume_);
}

bool T3SoundBuffer::Duplicate(T3SoundBuffer& original) {
    if (&original == this) return false;
    Release();
    T3SoundManager* m = original.manager_;
    if (!m) return false;
    Guard lock(m->csInternal);
    if (!(m->fFlag & TS_SOUNDDRIVER) || !original.pcm_ || !original.stream_) return false;
    format_ = original.format_;
    size_ = original.size_;
    target_ = original.target_;
    volume_ = original.volume_;
    pcm_ = original.pcm_; // independent playback cursor; shared immutable PCM
    dwType = TS_MEMORY;
    scratch_.resize(target_);
    stream_ = Device().Create(format_);
    if (!stream_) { ReleaseLocked(); return false; }
    manager_ = m;
    m->voices_.push_back(this);
    Device().Gain(stream_, volume_);
    return true;
}

bool T3SoundBuffer::FillLocked() {
    int queued = Device().Queued(stream_);
    if (queued < 0) return false;
    if (static_cast<DWORD>(queued) >= target_) return true;
    DWORD remaining = (target_ - static_cast<DWORD>(queued)) / format_.nBlockAlign * format_.nBlockAlign;
    if (!remaining) return true;
    // Fill an aligned bounded block, including wraparound for a short clip.
    DWORD written = 0;
    while (written < remaining) {
        DWORD count = (std::min)(remaining - written, size_ - position_);
        if (!count) return false;
        if (pcm_) {
            memcpy(scratch_.data() + written, pcm_->data() + position_, count);
        } else {
            memset(scratch_.data() + written, format_.wBitsPerSample == 8 ? 128 : 0, count);
            if (!source_->ReadSegment(position_, position_ + count, scratch_.data() + written)) return false;
        }
        written += count;
        position_ += count;
        if (position_ == size_) position_ = 0;
    }
    return Device().Put(stream_, scratch_.data(), static_cast<int>(written));
}

void T3SoundBuffer::Play(BOOL repeat) {
    T3SoundManager* m = manager_;
    if (!m) return;
    Guard lock(m->csInternal);
    if (!stream_ || !(m->fFlag & TS_SOUNDDRIVER)) return;
    bool wantLoop = repeat || (dwType & TS_STREAMING);
    if (playing_ && wantLoop && loop_) return; // already looping
    StopLocked();
    loop_ = wantLoop;
    bool ok = loop_ ? FillLocked() :
        (pcm_ && Device().Put(stream_, pcm_->data(), static_cast<int>(size_)) && Device().Flush(stream_));
    if (!ok || !Device().Start(stream_)) {
        Device().LogError("SDL3 playback start failed");
        StopLocked();
        return;
    }
    playing_ = true;
    dwType |= TS_PLAYING;
    bool& logged = (dwType & TS_STREAMING) ? m->musicLogged_ : m->effectLogged_;
    if (!logged) {
        logged = true;
        SdlAudioDevice::Log((dwType & TS_STREAMING) ?
            "streaming music queued and playing through SDL3" : "PCM sound effect queued and playing through SDL3");
    }
}

void T3SoundBuffer::TickLocked() {
    if (!playing_ || !stream_) return;
    if (loop_) {
        if (!FillLocked()) {
            Device().LogError("SDL3 audio refill failed");
            StopLocked();
        }
    } else {
        int queued = Device().Queued(stream_), available = Device().Available(stream_);
        if (queued < 0 || available < 0 || (!queued && !available)) StopLocked();
    }
}

void T3SoundBuffer::LoadNextChunck() {
    if (manager_) { Guard lock(manager_->csInternal); TickLocked(); }
}

void T3SoundBuffer::StopLocked() {
    if (stream_) Device().Stop(stream_);
    position_ = 0;
    loop_ = playing_ = false;
    dwType &= ~TS_PLAYING;
}

void T3SoundBuffer::Stop() {
    if (manager_) { Guard lock(manager_->csInternal); StopLocked(); }
}

void T3SoundBuffer::ReleaseLocked() {
    if (stream_) {
        StopLocked();
        Device().Destroy(stream_);
        stream_ = nullptr;
    }
    if (manager_) {
        T3SoundManager* m = manager_;
        if (m->FadeOut == this) m->FadeOut = nullptr;
        m->voices_.erase(std::remove(m->voices_.begin(), m->voices_.end(), this), m->voices_.end());
    }
    manager_ = nullptr;
    source_ = nullptr;
    pcm_.reset();
    std::vector<BYTE>().swap(scratch_);
    dwType = 0;
    size_ = position_ = target_ = 0;
    playing_ = loop_ = false;
}

void T3SoundBuffer::Release() {
    if (manager_) { Guard lock(manager_->csInternal); ReleaseLocked(); }
    else ReleaseLocked();
}

void T3SoundBuffer::SetVolume(DWORD value) {
    if (manager_) {
        Guard lock(manager_->csInternal);
        volume_ = static_cast<LONG>(value);
        if (stream_) Device().Gain(stream_, volume_);
    }
}

bool T3SoundBuffer::IsPlaying() {
    if (!manager_) return false;
    Guard lock(manager_->csInternal);
    return playing_;
}
