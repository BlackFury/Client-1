#ifndef T5C_RENDER_BACKEND_H
#define T5C_RENDER_BACKEND_H

#include <cstddef>
#include <cstdint>

namespace t5c {
namespace render {

// No Win32, COM or DirectDraw types in this contract. The layout describes
// packed little-endian pixels; future backends may use 32-bit RGBA.
struct PixelFormat {
    std::uint32_t bitsPerPixel;
    std::uint32_t redMask;
    std::uint32_t greenMask;
    std::uint32_t blueMask;
    std::uint32_t alphaMask;
};

struct ImageView {
    const std::uint8_t* pixels;
    std::size_t byteCount;
    std::size_t width;
    std::size_t height;
    std::size_t pitch;
    PixelFormat format;
};

inline bool HasCompleteRows(const ImageView& image) {
    if (!image.pixels || !image.width || !image.height ||
        !image.format.bitsPerPixel || image.format.bitsPerPixel % 8 != 0)
        return false;
    const std::size_t bytesPerPixel = image.format.bitsPerPixel / 8;
    if (image.width > static_cast<std::size_t>(-1) / bytesPerPixel)
        return false;
    const std::size_t rowBytes = image.width * bytesPerPixel;
    if (image.pitch < rowBytes || image.byteCount < rowBytes)
        return false;
    return image.height - 1 <= (image.byteCount - rowBytes) / image.pitch;
}

// The first borderless adapter scales the legacy frame but cannot change the
// input coordinate model yet. Do not select borderless for a mismatched ratio.
inline bool SameAspect(int sourceWidth, int sourceHeight, int targetWidth, int targetHeight) {
    return sourceWidth > 0 && sourceHeight > 0 && targetWidth > 0 && targetHeight > 0 &&
        static_cast<std::int64_t>(targetWidth) * sourceHeight ==
        static_cast<std::int64_t>(targetHeight) * sourceWidth;
}

class ImageTarget {
public:
    virtual ~ImageTarget() = default;
    virtual bool DescribeFormat(PixelFormat& format) const = 0;
    // The target copies the visible pixels synchronously; it never owns the input.
    virtual bool Upload(const ImageView& image) = 0;
};

class FrameBackend {
public:
    virtual ~FrameBackend() = default;
    virtual bool ClearBlack() = 0;
    virtual void Present() = 0;
};

// One selected backend for the legacy render thread. Selection is non-owning:
// the backend must detach before destruction and not be replaced while drawing.
class FrameRouter {
public:
    void Attach(FrameBackend& backend) { backend_ = &backend; }
    void Detach(FrameBackend& backend) {
        if (backend_ == &backend) backend_ = nullptr;
    }
    bool ClearBlack() { return backend_ && backend_->ClearBlack(); }
    void Present() { if (backend_) backend_->Present(); }

private:
    FrameBackend* backend_ = nullptr;
};

inline FrameRouter& Frames() {
    static FrameRouter frames;
    return frames;
}

} // namespace render
} // namespace t5c

#endif
