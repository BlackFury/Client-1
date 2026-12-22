#ifndef T5C_VORBIS_AUDIO_SOURCE_H
#define T5C_VORBIS_AUDIO_SOURCE_H

#include "T3Sound.h"
#include "RenderLaunch.h"
#include "RustAssetPacks.h"
#include <cstdint>

// Rust owns the opaque decoder and its compressed input. The surrounding
// client source has a PCM byte-range interface shared with VSB and WAV.
struct T5CVorbisDecoder;
struct T5CVorbisInfo {
    uint32_t sample_rate, channels, pcm_bytes;
};
static_assert(sizeof(T5CVorbisInfo) == 12, "Rust Vorbis ABI layout");
extern "C" {
    T5CVorbisDecoder* __cdecl t5c_vorbis_open(const uint8_t*, uint32_t, T5CVorbisInfo*);
    int32_t __cdecl t5c_vorbis_read(T5CVorbisDecoder*, uint32_t, uint8_t*, uint32_t);
    void __cdecl t5c_vorbis_close(T5CVorbisDecoder*);
}

namespace t5c { namespace audio {
// Match legacy ASCII case-insensitive sound ids. An escaping prefix keeps
// relative names free of separators, reserved device names, and collisions.
inline std::string VorbisPath(const char* id) {
    if (!id || !*id) return {};
    std::string path = "gamefiles\\audio\\s-";
    const char hex[] = "0123456789abcdef";
    size_t count = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(id); *p; ++p) {
        if (++count > 80) return {};
        unsigned char c = *p;
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + 'a' - 'A');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == ' ' || c == '_' || c == '-') {
            path.push_back(static_cast<char>(c));
        } else {
            path.push_back('~');
            path.push_back(hex[c >> 4]);
            path.push_back(hex[c & 15]);
        }
    }
    path += ".ogg";
    if (path.size() >= MAX_PATH) return {};
    return path;
}

class VorbisAudioSource : public T3Filter {
public:
    enum class OpenResult { Missing, Invalid, Ready };
    VorbisAudioSource() : decoder_(nullptr), format_(), length_(0), readLogged_(false) {}
    ~VorbisAudioSource() override { Release(); }
    VorbisAudioSource(const VorbisAudioSource&) = delete;
    VorbisAudioSource& operator=(const VorbisAudioSource&) = delete;

    OpenResult OpenForSoundId(const char* id) {
        auto path = VorbisPath(id);
        Release();
        if (path.empty()) return OpenResult::Missing;
        // The resolver uses the same escaped sound identifier as the existing
        // converter, but checks explicitly enabled packs and native assets first.
        const std::string name = path.substr(sizeof("gamefiles\\audio\\") - 1,
            path.size() - (sizeof("gamefiles\\audio\\") - 1) - 4);
        char candidate[512] = {};
        bool rejected = false;
        for (size_t i = 0; t5c::assets::Candidate(t5c::assets::Kind::Audio, name.c_str(), i, candidate, sizeof(candidate)); ++i)
        {
            const OpenResult result = OpenPath(candidate);
            if (result == OpenResult::Ready)
            {
                t5c::render::TraceRenderLaunch("asset-pack", (std::string("Ogg sound selected: ") + candidate).c_str());
                return result;
            }
            if (result == OpenResult::Invalid)
            {
                rejected = true;
                t5c::render::TraceRenderLaunch("asset-pack", (std::string("Ogg sound rejected: ") + candidate).c_str());
            }
        }
        const OpenResult legacy = OpenPath(path.c_str());
        return legacy == OpenResult::Missing && rejected ? OpenResult::Invalid : legacy;
    }

    OpenResult OpenPath(const char* path) {
        Release();
        if (!path) return OpenResult::Invalid;
        struct FileHandle {
            HANDLE value;
            ~FileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
        } file{CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr)};
        if (file.value == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ?
                OpenResult::Missing : OpenResult::Invalid;
        }
        LARGE_INTEGER size = {};
        if (!GetFileSizeEx(file.value, &size) || size.QuadPart <= 0 ||
            size.QuadPart > 32ll * 1024 * 1024) return OpenResult::Invalid;
        std::vector<uint8_t> bytes(static_cast<size_t>(size.QuadPart));
        DWORD n = 0;
        if (!ReadFile(file.value, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) ||
            n != bytes.size()) return OpenResult::Invalid;
        T5CVorbisInfo info = {};
        decoder_ = t5c_vorbis_open(bytes.data(), static_cast<uint32_t>(bytes.size()), &info);
        if (!decoder_ || (info.channels != 1 && info.channels != 2) ||
            info.sample_rate < 8000 || info.sample_rate > 192000 ||
            !info.pcm_bytes || info.pcm_bytes % (info.channels * 2)) {
            Release();
            return OpenResult::Invalid;
        }
        // Validate that the codec produces an actual frame before choosing
        // this source. Playback's first offset-zero read resets the cursor.
        uint8_t frame[4] = {};
        if (!t5c_vorbis_read(decoder_, 0, frame, info.channels * 2)) {
            Release();
            return OpenResult::Invalid;
        }
        format_.wFormatTag = WAVE_FORMAT_PCM;
        format_.nChannels = static_cast<WORD>(info.channels);
        format_.nSamplesPerSec = info.sample_rate;
        format_.wBitsPerSample = 16;
        format_.nBlockAlign = static_cast<WORD>(info.channels * 2);
        format_.nAvgBytesPerSec = info.sample_rate * format_.nBlockAlign;
        format_.cbSize = 0;
        length_ = info.pcm_bytes;
        path_ = path;
        t5c::render::TraceRenderLaunch("audio", ("Rust Ogg Vorbis source selected: " + path_).c_str());
        return OpenResult::Ready;
    }

    void Release() {
        t5c_vorbis_close(decoder_);
        decoder_ = nullptr;
        format_ = {};
        length_ = 0;
        readLogged_ = false;
        path_.clear();
    }
    bool Ready() const { return decoder_ != nullptr; }
    DWORD GetSize() override { return length_; }
    LPWAVEFORMATEX GetWaveFormatEx() override { return Ready() ? &format_ : nullptr; }
    void LoadSegment(DWORD start, DWORD end, LPBYTE out) override { ReadSegment(start, end, out); }
    bool ReadSegment(DWORD start, DWORD end, LPBYTE out) override {
        if (!decoder_ || !out || start > end || end > length_) return false;
        if (!t5c_vorbis_read(decoder_, start, out, end - start)) {
            t5c::render::TraceRenderLaunch("audio", ("Rust Ogg Vorbis decode failed: " + path_).c_str());
            return false;
        }
        if (!readLogged_) {
            readLogged_ = true;
            t5c::render::TraceRenderLaunch("audio", ("Rust Ogg Vorbis PCM supplied: " + path_).c_str());
        }
        return true;
    }

private:
    T5CVorbisDecoder* decoder_;
    WAVEFORMATEX format_;
    DWORD length_;
    bool readLogged_;
    std::string path_;
};
} }
#endif
