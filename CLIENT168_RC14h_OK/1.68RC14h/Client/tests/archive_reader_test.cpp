#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <vector>
#include "Random.h"
#include "RustArchive.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static bool WriteFileBytes(const wchar_t* path, const std::vector<unsigned char>& bytes)
{
    FILE* f = _wfopen(path, L"wb");
    if (!f) return false;
    const bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    return fclose(f) == 0 && ok;
}

static void* Open(const wchar_t* path, int xorMode, uint64_t* size)
{
    return t5c_archive_open(reinterpret_cast<const uint16_t*>(path), wcslen(path),
        xorMode, size);
}

int wmain(int argc, wchar_t** argv)
{
    CHECK(argc == 2);
    CHECK(SetCurrentDirectoryW(argv[1]));
    const wchar_t* dda = L"T5C-archive-dda-test.dda";
    const wchar_t* vsb = L"T5C-archive-vsb-test.vsb";
    const wchar_t* missing = L"T5C-missing-archive.vsb";
    std::vector<unsigned char> plain(4096u * 4096u + 129u);
    for (size_t i = 0; i < plain.size(); ++i)
        plain[i] = static_cast<unsigned char>(i % 251u);

    // Independent encoder: actual historical C++ RandomTable used by
    // MemMapFile and DecriptVSB, including every page in its full period.
    RandomTable<4096> keys;
    keys.CreateRandom(0, 255, 666666);
    std::vector<unsigned char> encrypted(plain);
    for (size_t i = 0; i < encrypted.size(); i += 4096)
    {
        const unsigned char key = static_cast<unsigned char>(keys(static_cast<unsigned int>(i / 4096)));
        const size_t end = (i + 4096 < encrypted.size()) ? i + 4096 : encrypted.size();
        for (size_t j = i; j < end; ++j)
            encrypted[j] ^= key;
    }
    CHECK(WriteFileBytes(vsb, encrypted));

    uint64_t size = 0;
    void* file = Open(vsb, 1, &size);
    CHECK(file && size == encrypted.size());
    std::vector<unsigned char> decoded(plain.size());
    CHECK(t5c_archive_read(file, 0, decoded.data(), decoded.size()) != 0);
    CHECK(decoded == plain);
    unsigned char out[64];
    const uint64_t offsets[] = {4090, 4096, 4096u * 4096u - 3u, 100, 0, 64};
    for (uint64_t offset : offsets)
    {
        CHECK(t5c_archive_read(file, offset, out, sizeof(out)) != 0);
        CHECK(memcmp(out, plain.data() + static_cast<size_t>(offset), sizeof(out)) == 0);
    }
    memset(out, 0xab, sizeof(out));
    CHECK(!t5c_archive_read(file, size - 1, out, sizeof(out)));
    CHECK(out[0] == 0xab);
    CHECK(!t5c_archive_read(file, UINT64_MAX, out, 1));
    CHECK(t5c_archive_read(file, size, NULL, 0) != 0);
    CHECK(!t5c_archive_read(file, size + 1, NULL, 0));
    CHECK(!t5c_archive_read(file, 0, NULL, 1));
    t5c_archive_close(file);

    std::vector<unsigned char> prefixed(4, 0xfa);
    prefixed.insert(prefixed.end(), plain.begin(), plain.begin() + 8192);
    CHECK(WriteFileBytes(dda, prefixed));
    file = Open(dda, 0, &size);
    CHECK(file && size == prefixed.size());
    CHECK(t5c_archive_read(file, 0, out, sizeof(out)));
    CHECK(memcmp(out, plain.data(), sizeof(out)) == 0);
    CHECK(t5c_archive_read(file, 64, out, sizeof(out)));
    CHECK(memcmp(out, plain.data() + 64, sizeof(out)) == 0);
    CHECK(t5c_archive_read(file, 4090, out, sizeof(out)));
    CHECK(memcmp(out, plain.data() + 4090, sizeof(out)) == 0);
    CHECK(t5c_archive_read(file, 8192 - sizeof(out), out, sizeof(out)));
    CHECK(memcmp(out, plain.data() + 8192 - sizeof(out), sizeof(out)) == 0);
    CHECK(!t5c_archive_read(file, 8192 - sizeof(out) + 1, out, sizeof(out)));
    t5c_archive_close(file);

    CHECK(!Open(missing, 1, &size));
    CHECK(!Open(vsb, 2, &size));
    CHECK(!t5c_archive_read(NULL, 0, out, sizeof(out)));
    t5c_archive_close(NULL);
    // Verify read-only operation and that handles have actually been closed.
    FILE* verify = _wfopen(vsb, L"rb");
    CHECK(verify);
    CHECK(fread(decoded.data(), 1, decoded.size(), verify) == decoded.size());
    CHECK(fclose(verify) == 0 && decoded == encrypted);
    CHECK(DeleteFileW(vsb) && DeleteFileW(dda));
    puts("Rust archive C ABI: DDA prefix, native C++ XOR (all pages), wrap, bounds, read-only OK");
    return 0;
}
