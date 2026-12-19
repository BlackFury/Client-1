#include "pch.h"
#include "IDirectXPcx.H"
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

extern "C" int __cdecl t5c_pcx_blit_rgb16(
    const unsigned char* input, size_t inputSize, unsigned char* output, size_t outputSize,
    size_t width, size_t height, size_t pitch, unsigned short red, unsigned short green, unsigned short blue);

HRESULT IDirectXPcx::LoadPcxImage(LPCSTR filename, int width, int height)
{
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096)
        return FALSE;

    LPDIRECTDRAWSURFACE surface = ImageSurface();
    if (!surface)
        return FALSE;

    DDPIXELFORMAT format = {};
    format.dwSize = sizeof(format);
    if (FAILED(surface->GetPixelFormat(&format)) || !(format.dwFlags & DDPF_RGB) ||
        format.dwRGBBitCount != 16)
        return FALSE;

    std::unique_ptr<FILE, decltype(&fclose)> file(fopen(filename, "rb"), fclose);
    if (!file || fseek(file.get(), 0, SEEK_END) != 0)
        return FALSE;

    const long length = ftell(file.get());
    if (length <= 0 || length > 32 * 1024 * 1024 || fseek(file.get(), 0, SEEK_SET) != 0)
        return FALSE;

    std::vector<unsigned char> encoded(static_cast<size_t>(length));
    if (fread(encoded.data(), 1, encoded.size(), file.get()) != encoded.size())
        return FALSE;

    const size_t rowBytes = static_cast<size_t>(width) * 2;
    std::vector<unsigned char> pixels(rowBytes * height);
    if (!t5c_pcx_blit_rgb16(encoded.data(), encoded.size(), pixels.data(), pixels.size(),
                           width, height, rowBytes, static_cast<unsigned short>(format.dwRBitMask),
                           static_cast<unsigned short>(format.dwGBitMask),
                           static_cast<unsigned short>(format.dwBBitMask)))
        return FALSE;

    DDSURFACEDESC desc = {};
    desc.dwSize = sizeof(desc);
    if (FAILED(surface->Lock(NULL, &desc, DDLOCK_WAIT | DDLOCK_SURFACEMEMORYPTR, NULL)))
        return FALSE;

    const bool fits = desc.lpSurface && desc.lPitch > 0 && static_cast<size_t>(desc.lPitch) >= rowBytes &&
                      desc.dwWidth >= static_cast<DWORD>(width) && desc.dwHeight >= static_cast<DWORD>(height);
    if (fits) {
        auto* destination = static_cast<unsigned char*>(desc.lpSurface);
        const auto* source = pixels.data();
        for (int row = 0; row < height; ++row) {
            memcpy(destination + row * static_cast<size_t>(desc.lPitch), source + row * rowBytes, rowBytes);
        }
    }

    const HRESULT unlocked = surface->Unlock(desc.lpSurface);
    return fits && SUCCEEDED(unlocked);
}
