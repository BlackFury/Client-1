#include "IDirectXPcx.H"
#include <cstdio>
#include <memory>
#include <vector>

#if defined(_WIN32)
#define T5C_RUST_CALL __cdecl
#else
#define T5C_RUST_CALL
#endif

namespace {
struct FileCloser {
    void operator()(std::FILE* file) const noexcept { std::fclose(file); }
};
}

extern "C" int T5C_RUST_CALL t5c_pcx_blit_rgb16(
    const unsigned char* input, std::size_t inputSize,
    unsigned char* output, std::size_t outputSize,
    std::size_t width, std::size_t height, std::size_t pitch,
    unsigned short red, unsigned short green, unsigned short blue);

extern "C" int T5C_RUST_CALL t5c_pcx_fit_rgb16(
    const unsigned char* input, std::size_t inputSize,
    unsigned char* output, std::size_t outputSize,
    std::size_t width, std::size_t height, std::size_t pitch,
    unsigned short red, unsigned short green, unsigned short blue);

bool IDirectXPcx::LoadPcxImage(const char* filename, int width, int height,
                              t5c::render::ImageTarget& target, bool fitBackground)
{
    if (!filename || width <= 0 || height <= 0 || width > 4096 || height > 4096)
        return false;

    t5c::render::PixelFormat format = {};
    if (!target.DescribeFormat(format) || format.bitsPerPixel != 16 ||
        format.redMask > 0xffff || format.greenMask > 0xffff || format.blueMask > 0xffff)
        return false;

    std::unique_ptr<std::FILE, FileCloser> file(std::fopen(filename, "rb"));
    if (!file || std::fseek(file.get(), 0, SEEK_END) != 0)
        return false;

    const long length = std::ftell(file.get());
    if (length <= 0 || length > 32 * 1024 * 1024 || std::fseek(file.get(), 0, SEEK_SET) != 0)
        return false;

    std::vector<unsigned char> encoded(static_cast<std::size_t>(length));
    if (std::fread(encoded.data(), 1, encoded.size(), file.get()) != encoded.size())
        return false;

    const std::size_t rowBytes = static_cast<std::size_t>(width) * 2;
    std::vector<unsigned char> pixels(rowBytes * height);
    const auto decode = fitBackground ? t5c_pcx_fit_rgb16 : t5c_pcx_blit_rgb16;
    if (!decode(encoded.data(), encoded.size(), pixels.data(), pixels.size(),
                           width, height, rowBytes, static_cast<unsigned short>(format.redMask),
                           static_cast<unsigned short>(format.greenMask),
                           static_cast<unsigned short>(format.blueMask)))
        return false;

    const t5c::render::ImageView image = {
        pixels.data(), pixels.size(), static_cast<std::size_t>(width),
        static_cast<std::size_t>(height), rowBytes, format
    };
    return target.Upload(image);
}
