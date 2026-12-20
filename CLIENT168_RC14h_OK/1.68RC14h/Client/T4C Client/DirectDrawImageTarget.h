#ifndef T5C_DIRECTDRAW_IMAGE_TARGET_H
#define T5C_DIRECTDRAW_IMAGE_TARGET_H

#include "SurfaceCompat.h"
#include <cstring>
#include "RenderBackend.h"

// Native surface implementation of the portable image upload contract. The caller
// retains ownership of the native surface for the lifetime of the adapter.
class DirectDrawImageTarget final : public t5c::render::ImageTarget {
public:
    explicit DirectDrawImageTarget(LPDIRECTDRAWSURFACE surface) : surface_(surface) {}

    bool DescribeFormat(t5c::render::PixelFormat& format) const override {
        if (!surface_) return false;
        DDPIXELFORMAT native = {};
        native.dwSize = sizeof(native);
        if (FAILED(surface_->GetPixelFormat(&native)) ||
            !(native.dwFlags & DDPF_RGB) || native.dwRGBBitCount != 16)
            return false;
        format = {native.dwRGBBitCount, native.dwRBitMask, native.dwGBitMask,
                  native.dwBBitMask, 0};
        return true;
    }

    bool Upload(const t5c::render::ImageView& image) override {
        if (!surface_ || image.format.bitsPerPixel != 16 ||
            !t5c::render::HasCompleteRows(image))
            return false;

        // Verify the surface layout at upload time as well.
        t5c::render::PixelFormat current = {};
        if (!DescribeFormat(current) || current.bitsPerPixel != image.format.bitsPerPixel ||
            current.redMask != image.format.redMask || current.greenMask != image.format.greenMask ||
            current.blueMask != image.format.blueMask || current.alphaMask != image.format.alphaMask)
            return false;

        DDSURFACEDESC desc = {};
        desc.dwSize = sizeof(desc);
        if (FAILED(surface_->Lock(NULL, &desc, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)))
            return false;

        const std::size_t rowBytes = image.width * 2;
        const bool fits = desc.lpSurface && desc.lPitch > 0 &&
            static_cast<std::size_t>(desc.lPitch) >= rowBytes &&
            desc.dwWidth >= image.width && desc.dwHeight >= image.height &&
            image.height - 1 <= (static_cast<std::size_t>(-1) - rowBytes) /
                static_cast<std::size_t>(desc.lPitch);
        if (fits) {
            auto* destination = static_cast<unsigned char*>(desc.lpSurface);
            for (std::size_t row = 0; row < image.height; ++row) {
                std::memcpy(destination + row * static_cast<std::size_t>(desc.lPitch),
                            image.pixels + row * image.pitch, rowBytes);
            }
        }

        const HRESULT unlocked = surface_->Unlock(desc.lpSurface);
        return fits && SUCCEEDED(unlocked);
    }

private:
    LPDIRECTDRAWSURFACE surface_;
};

#endif
