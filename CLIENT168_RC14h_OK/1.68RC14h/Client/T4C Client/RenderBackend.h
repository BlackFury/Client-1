#ifndef T5C_RENDER_BACKEND_H
#define T5C_RENDER_BACKEND_H

#include <cstddef>
#include <cstdint>
#include <string>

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

// The historical rasterizer works on little-endian 16-bit words, not
// desktop-native pixels. Keep this format stable when using a modern presenter.
inline PixelFormat Rgb565Format() {
    return {16, 0xf800, 0x07e0, 0x001f, 0};
}
inline bool IsRgb565(const PixelFormat& f) {
    const PixelFormat expected = Rgb565Format();
    return f.bitsPerPixel == expected.bitsPerPixel &&
        f.redMask == expected.redMask && f.greenMask == expected.greenMask &&
        f.blueMask == expected.blueMask && f.alphaMask == 0;
}

// A Windows DIB has DWORD-aligned scanlines; a locked game surface may
// have a different pitch. Bound the calculation before using either.
struct Rgb565DibLayout {
    std::size_t rowBytes;
    std::size_t pitch;
    std::size_t byteCount;
    std::size_t sourceBytes;
};
inline bool DescribeRgb565Dib(std::size_t width, std::size_t height,
    std::size_t sourcePitch, Rgb565DibLayout& result) {
    if (!width || !height || width > 8192 || height > 8192) return false;
    const std::size_t rowBytes = width * 2;
    if (sourcePitch < rowBytes ||
        height - 1 > (static_cast<std::size_t>(-1) - rowBytes) / sourcePitch)
        return false;
    const std::size_t pitch = (rowBytes + 3) & ~static_cast<std::size_t>(3);
    result = {rowBytes, pitch, pitch * height, sourcePitch * (height - 1) + rowBytes};
    return true;
}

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

// Exact aspect ratio helper used by initial logical resolution selection.
inline bool SameAspect(int sourceWidth, int sourceHeight, int targetWidth, int targetHeight) {
    return sourceWidth > 0 && sourceHeight > 0 && targetWidth > 0 && targetHeight > 0 &&
        static_cast<std::int64_t>(targetWidth) * sourceHeight ==
        static_cast<std::int64_t>(targetHeight) * sourceWidth;
}

// The wgpu presenter always works over the windowed RGB565 rasterizer.
// The launcher's old exclusive flag must not select a 16-bit desktop mode.
inline bool EffectiveWindowedMode(bool launcherWindowed, bool useWgpu) {
    return launcherWindowed || useWgpu;
}

struct FrameSize {
    int width;
    int height;
};

// Keep the logical game frame unchanged when the window changes size.
struct OutputViewport {
    int x, y, width, height;
    bool Contains(int px, int py) const {
        return px >= x && py >= y && px < x + width && py < y + height;
    }
};

// Integer fit/centering. Match Rust's fit_viewport exactly, including odd
// pixels: the spare pixel goes on the right/bottom. No projection distortion.
inline OutputViewport FitOutputViewport(int sw, int sh, int dw, int dh) {
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return {0,0,0,0};
    int w = dw, h = dh;
    if (static_cast<std::int64_t>(dw) * sh > static_cast<std::int64_t>(dh) * sw) {
        w = static_cast<int>(static_cast<std::int64_t>(dh) * sw / sh);
        if (w < 1) w = 1;
    } else {
        h = static_cast<int>(static_cast<std::int64_t>(dw) * sh / sw);
        if (h < 1) h = 1;
    }
    return {(dw-w)/2, (dh-h)/2, w, h};
}

// Full output coverage when the mismatch is only tile rounding (at most
// 2% in aspect ratio). Materially different aspect ratios still letterbox.
// Keep the presentation and input paths on the same integer policy.
inline OutputViewport PresentOutputViewport(int sw, int sh, int dw, int dh) {
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return {0,0,0,0};
    const auto a=static_cast<std::int64_t>(sw)*dh;
    const auto b=static_cast<std::int64_t>(dw)*sh;
    const auto lo=a<b?a:b, hi=a<b?b:a;
    if (hi-lo<=lo/50) return {0,0,dw,dh};
    return FitOutputViewport(sw,sh,dw,dh);
}

// Match the GPU's pixel-center UV sampling. Reject outside positions in
// the letterboxed case instead of clamping clicks.
inline bool MapOutputPoint(const OutputViewport& v, int sw, int sh,
                           int px, int py, int& x, int& y) {
    if (sw <= 0 || sh <= 0 || !v.Contains(px,py)) return false;
    x = static_cast<int>(((static_cast<std::int64_t>(px-v.x)*2+1)*sw)/(static_cast<std::int64_t>(v.width)*2));
    y = static_cast<int>(((static_cast<std::int64_t>(py-v.y)*2+1)*sh)/(static_cast<std::int64_t>(v.height)*2));
    return true;
}

// Select only resolutions the legacy launcher already supports. The windowed
// path and non-wgpu modes retain the selected resolution unchanged.
inline FrameSize BorderlessFrameSize(FrameSize requested, int monitorWidth, int monitorHeight) {
    if (SameAspect(requested.width, requested.height, monitorWidth, monitorHeight))
        return requested;
    const FrameSize supported[] = {{1280, 720}, {1280, 800}, {1024, 768}};
    for (const auto& candidate : supported) {
        if (SameAspect(candidate.width, candidate.height, monitorWidth, monitorHeight))
            return candidate;
    }
    return requested; // the output viewport preserves proportions on other ratios
}

// Try the exact logical-height asset first, then the common legacy variants.
// Assets may be absent from an installation, so success means an actual load.
template<class TryLoad>
int LoadBackgroundVariant(int preferred, TryLoad tryLoad) {
    if (preferred > 0 && tryLoad(preferred)) return preferred;
    const int fallback[] = {800, 720, 768, 1024, 640};
    for (int height : fallback) {
        if (height != preferred && tryLoad(height)) return height;
    }
    return 0;
}

// Experimental native field-of-view budget. Keep terrain (logical+96),
// legacy signed-char tile counts and the 2048-pixel GPU world limit safe.
// Logical and display dimensions must be identical and whole tile multiples.
inline FrameSize NativeViewFrameSize(FrameSize requested, int availableWidth, int availableHeight) {
    if (availableWidth <= 0 || availableHeight <= 0) return requested;
    const int maxWidth = 1920, maxHeight = 1200;
    const int budgetWidth = availableWidth < maxWidth ? availableWidth : maxWidth;
    const int budgetHeight = availableHeight < maxHeight ? availableHeight : maxHeight;
    const auto fit = FitOutputViewport(availableWidth, availableHeight, budgetWidth, budgetHeight);
    const FrameSize native = {fit.width / 32 * 32, fit.height / 16 * 16};
    // This opt-in must not unexpectedly reduce the player's existing view.
    if (native.width < requested.width || native.height < requested.height ||
        native.width < 1024 || native.height < 640) return requested;
    return native;
}

// Live logical frame budget. The legacy HUD needs at least 1280x720;
// smaller windows continue to scale that minimum. Stay below the validated
// resident GPU/terrain limits, and quantize to full isometric tiles.
constexpr int NativeViewMaxW = 1920;
constexpr int NativeViewMaxH = 1200;
constexpr int NativeGridCapacity = (NativeViewMaxW/32+1)*(NativeViewMaxH/16+1);
inline FrameSize DynamicViewFrameSize(int width,int height,int widthBudget=NativeViewMaxW) {
    if (width <= 0 || height <= 0) return {0,0};
    // A lower performance budget must still fit the ratio at the 720 px
    // minimum height, otherwise it would introduce the former side bars.
    const std::int64_t minForHeight=(static_cast<std::int64_t>(width)*720+height-1)/height;
    const auto ratioFloor=(minForHeight+31)/32*32;
    const int minimumW=ratioFloor>NativeViewMaxW?NativeViewMaxW:
        (ratioFloor<1280?1280:static_cast<int>(ratioFloor));
    const int cap=widthBudget>NativeViewMaxW?NativeViewMaxW:
        (widthBudget<minimumW?minimumW:widthBudget/32*32);
    const int maxW=width<cap?width:cap;
    const int maxH=height<NativeViewMaxH?height:NativeViewMaxH;
    const auto fit=FitOutputViewport(width,height,maxW,maxH);
    // If the window is smaller than the HUD minimum, scale the desired
    // geometry up at its own ratio instead of clamping each axis separately.
    std::int64_t desiredW=fit.width;
    if (fit.width<1280 || fit.height<720) {
        desiredW=minForHeight>1280?minForHeight:1280;
    }
    const auto roundTile=[](std::int64_t value,int tile,int minimum,int maximum) {
        if(value<=minimum) return minimum;
        if(value>=maximum) return maximum;
        return static_cast<int>((value+(tile-1)/2)/tile*tile);
    };
    const int w=roundTile(desiredW,32,1280,cap);
    // Derive the second axis from the quantized first axis to avoid two
    // independent rounding errors. Tie goes down, keeping the previous cap.
    const std::int64_t h=(static_cast<std::int64_t>(w)*height+width/2)/width;
    return {w,roundTile(h,16,720,NativeViewMaxH)};
}
inline bool SameFrameSize(FrameSize a,FrameSize b) {
    return a.width==b.width && a.height==b.height;
}
// Reduce only after a sustained over-budget world pass. Retain the best
// session cap: no continual resize/upscale/downscale oscillation in play.
// The existing idle/debounce gate still owns actual geometry changes.
class ViewPerformanceBudget {
    int widthBudget_=NativeViewMaxW;
    unsigned samples_=0;
    std::uint64_t accumulated_=0;
    FrameSize observed_={0,0};
public:
    int WidthBudget() const {return widthBudget_;}
    void ResetSamples() {samples_=0;accumulated_=0;observed_={0,0};}
    bool Observe(int clientW,int clientH,FrameSize current,std::uint64_t frameUs,
                 unsigned legacyWaitMs,FrameSize& reduced,std::uint64_t& averageUs) {
        const auto requested=DynamicViewFrameSize(clientW,clientH,widthBudget_);
        // Wait for the previous window/guard target to be committed.
        if (!SameFrameSize(current,requested) || !current.width || !legacyWaitMs) {
            ResetSamples();return false;
        }
        if(!SameFrameSize(current,observed_)) {ResetSamples();observed_=current;}
        // Ignore exceptionally long stalls (loading, OS interruption) as
        // samples of steady render cost.
        if(frameUs>250000) {ResetSamples();return false;}
        accumulated_+=frameUs;++samples_;
        if(samples_<32) return false;
        averageUs=accumulated_/samples_;
        ResetSamples();
        // Preserve the historical 16/32 Hz setting; allow small jitter.
        const std::uint64_t deadline=static_cast<std::uint64_t>(legacyWaitMs)*1000+6000;
        if(averageUs<=deadline || current.width<=1280) return false;
        int candidate=(current.width*7/8)/32*32;
        if(candidate<1280) candidate=1280;
        reduced=DynamicViewFrameSize(clientW,clientH,candidate);
        if(reduced.width>=current.width || reduced.height>current.height) return false;
        widthBudget_=candidate;
        return true;
    }
};

// Observe the *quantized* client size and commit only after the user stops
// changing it. The unsigned clock delta also tolerates tick-count wrap.
class DynamicViewDebounce {
    FrameSize pending_={0,0};
    std::uint32_t changed_=0;
public:
    bool Ready(FrameSize candidate,FrameSize current,std::uint32_t now) {
        if (!candidate.width || !candidate.height || SameFrameSize(candidate,current)) {
            pending_={0,0}; return false;
        }
        if (!SameFrameSize(candidate,pending_)) {
            pending_=candidate; changed_=now; return false;
        }
        return now-changed_>=220;
    }
    void Reset() { pending_={0,0}; }
};

// The cached map consists of four 128x128 blocks; the loader rounds its
// origin to a block boundary. The outer look-ahead padding may extend
// beyond it, particularly with a large viewport. Never index a foreign row.
inline unsigned short VirtualMapTile(const unsigned short* tiles, int width, int height,
    int x, int y, unsigned short outside) {
    return tiles && x >= 0 && y >= 0 && x < width && y < height ?
        tiles[static_cast<std::size_t>(y) * width + x] : outside;
}

// Keep reload thresholds just inside the alignment range (center +/- 64
// for the 256x256 cache), otherwise an aligned reload can repeat every step.
inline int VirtualMapReloadMargin(int cacheSide, int viewTiles, int padding) {
    const int legacy = viewTiles + 2;
    const int lookAhead = viewTiles / 2 + padding + 2;
    const int desired = legacy > lookAhead ? legacy : lookAhead;
    const int maxMargin = cacheSide / 4 - 1;
    return desired < maxMargin ? desired : maxMargin;
}

enum class LoadingScreenKind { Startup, World };

// Historical installations name initial and world loading artwork ISP*.PCX
// and LOAD*.PCX respectively. Numeric-only names are retained as a fallback
// for custom installations; never substitute one phase's artwork for the other.
template<class TryLoad>
std::string LoadPcxScreenVariant(LoadingScreenKind kind, int preferred, TryLoad tryLoad) {
    std::string filename;
    const char* prefixes[] = {kind == LoadingScreenKind::Startup ? "ISP" : "LOAD", ""};
    for (const char* prefix : prefixes) {
        const int chosen = LoadBackgroundVariant(preferred, [&](int height) {
            filename = std::string(prefix) + std::to_string(height) + ".PCX";
            return tryLoad(filename.c_str());
        });
        if (chosen) return filename;
    }
    return {};
}

struct CropRect { int left, top, right, bottom; };

// Center crop for a full-frame background: preserve proportions, no distortion.
inline CropRect CoverCrop(int sw, int sh, int dw, int dh) {
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return {0, 0, 0, 0};
    int cw = sw, ch = sh;
    if (static_cast<std::int64_t>(sw) * dh > static_cast<std::int64_t>(sh) * dw) {
        cw = static_cast<int>(static_cast<std::int64_t>(sh) * dw / dh);
        if (cw < 1) cw = 1;
    } else {
        ch = static_cast<int>(static_cast<std::int64_t>(sw) * dh / dw);
        if (ch < 1) ch = 1;
    }
    const int x = (sw - cw) / 2, y = (sh - ch) / 2;
    return {x, y, x + cw, y + ch};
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
