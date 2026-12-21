#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include "Zlib/zlib.h"
#include "RustZlib.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

int main()
{
    // Use the ORIGINAL library for both encoding and reference decoding.
    // It is linked only to this test, never to the game executable.
    std::vector<unsigned char> plain(1024 * 1024 + 17);
    for (size_t i = 0; i < plain.size(); ++i)
        plain[i] = static_cast<unsigned char>((i % 251u) ^ ((i / 317u) % 17u));
    const int levels[] = {0, 1, 6, 9};
    for (int level : levels)
    {
        std::vector<unsigned char> packed(plain.size() * 2);
        unsigned long compressed = static_cast<unsigned long>(packed.size());
        CHECK(compress2(packed.data(), &compressed, plain.data(),
              static_cast<unsigned long>(plain.size()), level) == Z_OK);
        packed.resize(compressed);
        std::vector<unsigned char> legacy(plain.size());
        unsigned long count = static_cast<unsigned long>(legacy.size());
        CHECK(uncompress(legacy.data(), &count, packed.data(), compressed) == Z_OK);
        CHECK(count == plain.size() && legacy == plain);

        std::vector<unsigned char> rust(plain.size() + 16, 0xA6);
        unsigned long rustCount = static_cast<unsigned long>(plain.size());
        CHECK(t5c::resource::Inflate<t5c::resource::Kind::Sprite>(
            rust.data(), &rustCount, packed.data(), compressed) == Z_OK);
        CHECK(rustCount == count && memcmp(rust.data(), legacy.data(), count) == 0);
        for (size_t i = plain.size(); i < rust.size(); ++i) CHECK(rust[i] == 0xA6);

        // A trailing pad is legal under the original uncompress API.
        packed.push_back(0xf0);
        packed.push_back(0xf1);
        rustCount = static_cast<unsigned long>(rust.size());
        CHECK(t5c::resource::Inflate<t5c::resource::Kind::Sprite>(
            rust.data(), &rustCount, packed.data(), compressed + 2) == Z_OK);
        CHECK(rustCount == count && memcmp(rust.data(), legacy.data(), count) == 0);
        rustCount = 100;
        CHECK(t5c::resource::Inflate<t5c::resource::Kind::Sprite>(
            rust.data(), &rustCount, packed.data(), compressed) == Z_BUF_ERROR);
        CHECK(rustCount == 100);
        rustCount = static_cast<unsigned long>(plain.size());
        CHECK(t5c::resource::Inflate<t5c::resource::Kind::Sprite>(
            rust.data(), &rustCount, packed.data(), compressed - 1) != Z_OK);
        packed[compressed - 1] ^= 0x40; // damage the Adler-32
        CHECK(t5c::resource::Inflate<t5c::resource::Kind::Sprite>(
            rust.data(), &rustCount, packed.data(), compressed) == Z_DATA_ERROR);
    }
    puts("Rust zlib matches native legacy zlib: 4 compression levels, trailing pad, error and bounds checks");
    return 0;
}
