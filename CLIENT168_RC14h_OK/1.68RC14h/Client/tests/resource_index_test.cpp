#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
#include <vector>
#include <string>
#include "Random.h"
#include "RustArchive.h"
#include "RustResourceIndex.h"
#include "RustResourceCache.h"
#include <thread>
#include <atomic>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

// These mirror the original fixed-layout C++ disk records, not the new ABI.
struct LegacySprite {
    char name[64], path[256];
    uint32_t offset, file, position;
};
struct LegacyPalette {
    char name[64];
    unsigned char colors[768];
};
static_assert(sizeof(LegacySprite) == 332, "old sprite record");
static_assert(sizeof(LegacyPalette) == 832, "old palette record");

template<typename T>
static std::vector<unsigned char> Obfuscate(const std::vector<T>& records, unsigned char key)
{
    const unsigned char* p = reinterpret_cast<const unsigned char*>(records.data());
    std::vector<unsigned char> data(p, p + records.size() * sizeof(T));
    for (auto& b : data) b ^= key;
    return data;
}

static void Append32(std::vector<unsigned char>& b, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) b.push_back(static_cast<unsigned char>(value >> (i * 8)));
}

static bool WriteVSB(const wchar_t* path, std::vector<unsigned char> data)
{
    // Encrypt exactly as the original client's DecriptVSB/RandomTable.
    RandomTable<4096> keys;
    keys.CreateRandom(0, 255, 666666);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] ^= static_cast<unsigned char>(keys(static_cast<unsigned int>(i / 4096)));
    FILE* f = _wfopen(path, L"wb");
    if (!f) return false;
    const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && ok;
}

static void* OpenVSB(const wchar_t* path)
{
    uint64_t size = 0;
    return t5c_archive_open(reinterpret_cast<const uint16_t*>(path), wcslen(path), 1, &size);
}

// A real native allocation crosses the ABI as an opaque address and is
// destroyed only after Rust returns it. This mirrors sprite and VSB objects.
struct NativeFixture {
    int value;
    int* destroyed;
    NativeFixture(int n, int* count) : value(n), destroyed(count) {}
    ~NativeFixture() { ++*destroyed; }
};

static int TestNativeCache()
{
    T5cResourceCache cache(3);
    CHECK(cache.Valid());
    int destroyed = 0;
    void* current = reinterpret_cast<void*>(1);
    CHECK(!cache.Acquire(3, current) && !current);
    CHECK(cache.Acquire(0, current) && !current);
    NativeFixture* a = new NativeFixture(11, &destroyed);
    CHECK(cache.Publish(0, a));
    CHECK(cache.Acquire(0, current) && current == a);
    CHECK(static_cast<NativeFixture*>(current)->value == 11);
    // Simulate a change in sprite representation while an old user lives.
    NativeFixture* b = new NativeFixture(22, &destroyed);
    CHECK(cache.Publish(0, b));
    CHECK(cache.Acquire(0, current) && current == b);
    cache.Cancel(0); // failed load after acquisition
    CHECK(!cache.Release(0));
    CHECK(!cache.Take(0) && destroyed == 0 && a->value == 11 && b->value == 22);
    CHECK(cache.Release(0));
    CHECK(cache.Take(0) == b);
    delete b;
    CHECK(cache.Take(0) == a);
    delete a;
    CHECK(!cache.Take(0) && destroyed == 2);
    CHECK(cache.Release(0) && !cache.Take(0)); // excess release

    // Model simultaneous sound references: object is first published under
    // the database lock, then several consumers acquire and release it.
    NativeFixture* sound = new NativeFixture(33, &destroyed);
    CHECK(cache.Acquire(1, current) && !current && cache.Publish(1, sound));
    std::atomic<bool> parity(true);
    std::vector<std::thread> consumers;
    for (int i = 0; i < 4; ++i)
        consumers.emplace_back([&] {
            for (int n = 0; n < 100; ++n)
            {
                void* ptr = NULL;
                if (!cache.Acquire(1, ptr) || ptr != sound || cache.Release(1))
                    parity = false;
            }
        });
    for (auto& worker : consumers) worker.join();
    CHECK(parity && !cache.Take(1) && sound->value == 33);
    CHECK(cache.Release(1) && cache.Take(1) == sound);
    delete sound;

    // Ordered shutdown can drain a still-referenced resource exactly once.
    NativeFixture* shutdown = new NativeFixture(44, &destroyed);
    CHECK(cache.Acquire(2, current) && cache.Publish(2, shutdown));
    CHECK(!cache.Take(2) && cache.Take(2, true) == shutdown);
    delete shutdown;
    CHECK(!cache.Take(2, true) && destroyed == 4);
    T5cCacheStats stats = {};
    CHECK(cache.Stats(stats));
    CHECK(stats.references == 0 && stats.resident == 0);
    CHECK(stats.acquisitions == 405 && stats.cancellations == 1 &&
          stats.releases == 403 && stats.publications == 4 && stats.evictions == 4);
    T5cResourceCache invalid;
    CHECK(!invalid.Acquire(0, current) && !invalid.Stats(stats));
    // Win32 C++ stack slots for u64 fields may be four-byte aligned.
    // Exercise that exact ABI case without dereferencing the unaligned pointer.
    void* raw = t5c_cache_create(1);
    CHECK(raw);
    CHECK(t5c_cache_acquire(raw, 0, &current));
    unsigned char storage[sizeof(T5cCacheStats) + 16];
    memset(storage, 0xa6, sizeof(storage));
    const size_t off = (4 + 8 - (reinterpret_cast<uintptr_t>(storage) & 7)) & 7;
    // Keep at least one unused guard byte in front.
    const size_t shift = off ? off : 8;
    CHECK((reinterpret_cast<uintptr_t>(storage + shift) & 7) == 4);
    CHECK(t5c_cache_stats(raw, reinterpret_cast<T5cCacheStats*>(storage + shift)));
    memcpy(&stats, storage + shift, sizeof(stats));
    CHECK(stats.acquisitions == 1 && stats.references == 1);
    CHECK(storage[shift-1] == 0xa6 && storage[shift+sizeof(stats)] == 0xa6);
    t5c_cache_free(raw);
    puts("Rust cache stats ABI accepts Win32 four-byte-aligned output");
    puts("Rust native resource cache ABI: shared references, variant lifetime, failed load, concurrent sound references, shutdown, exactly-once native destruction OK");
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    CHECK(argc == 2);
    CHECK(TestNativeCache() == 0);
    CHECK(SetCurrentDirectoryW(argv[1]));

    std::vector<LegacySprite> old(4);
    strcpy_s(old[0].name, "Sample");
    strcpy_s(old[1].name, "sample"); // Rust preserves both; C++ keeps the last.
    old[0].offset = 0x12345678; old[0].file = 2;
    old[1].offset = 0xabcdef; old[1].file = 19;
    memset(old[2].name, 'X', sizeof(old[2].name));
    strcpy_s(old[3].name, "Invalid"); old[3].file = 20;
    auto dda = Obfuscate(old, 0x99);
    {
        T5cResourceIndex index(t5c_index_parse(dda.data(), dda.size(), 0));
        CHECK(index.Valid() && index.Count() == 2 && index.Skipped() == 2);
        CHECK(index.Find("sample") == static_cast<size_t>(-1));
        CHECK(index.PrepareLookup());
        CHECK(index.Unique() == 1);
        CHECK(index.Find("sAmPlE") == 1);
        CHECK(index.Find("SAMPLE") == 1);
        CHECK(index.Find("missing") == static_cast<size_t>(-1));
        T5cSpriteIndexEntry entry;
        for (size_t i = 0; i < 2; ++i)
        {
            CHECK(index.Get(i, entry));
            CHECK(strcmp(reinterpret_cast<const char*>(entry.name), old[i].name) == 0);
            CHECK(entry.offset == old[i].offset && entry.file == old[i].file);
        }
        CHECK(!index.Get(2, entry));
        T5cPaletteIndexEntry wrong;
        CHECK(!index.Get(0, wrong));
    }
    CHECK(!t5c_index_parse(dda.data(), dda.size() - 1, 0));
    CHECK(!t5c_index_parse(dda.data(), dda.size(), 9));

    std::vector<LegacyPalette> palettes(3);
    strcpy_s(palettes[0].name, "Bright1P");
    strcpy_s(palettes[1].name, "Bright2p");
    // Reserve deterministic bytes across every RGB channel.
    for (size_t i = 0; i < 768; ++i)
    {
        palettes[0].colors[i] = static_cast<unsigned char>(i % 251);
        palettes[1].colors[i] = static_cast<unsigned char>(255 - i % 251);
    }
    auto dpd = Obfuscate(palettes, 0x66);
    {
        T5cResourceIndex index(t5c_index_parse(dpd.data(), dpd.size(), 1));
        CHECK(index.Valid() && index.Count() == 2 && index.Skipped() == 1);
        CHECK(index.PrepareLookup());
        CHECK(index.FindPalette("BRIGHT1asset", 1) == 0);
        CHECK(index.FindPalette("bright2Passet", 1) == 1);
        CHECK(index.FindPalette("missing", 1) == static_cast<size_t>(-1));
        T5cPaletteIndexEntry entry;
        CHECK(index.Get(0, entry));
        CHECK(strcmp(reinterpret_cast<const char*>(entry.name), "Bright1") == 0);
        CHECK(memcmp(entry.colors, palettes[0].colors, 768) == 0);
        CHECK(index.Get(1, entry));
        CHECK(strcmp(reinterpret_cast<const char*>(entry.name), "Bright2p") == 0);
        CHECK(memcmp(entry.colors, palettes[1].colors, 768) == 0);
    }
    CHECK(!t5c_index_parse(dpd.data(), dpd.size() - 1, 1));

    // Differential test against the previous GetPal reverse loop.
    // Includes ties, a shorter prefix, numbered palettes and misses.
    const std::vector<std::string> paletteNames = {"A", "Arm", "arm", "Arm2",
        "Arm12", "A2", "12", "Other", "ArM2", "A0", "Other99"};
    std::vector<LegacyPalette> paletteRecords(paletteNames.size());
    for (size_t i = 0; i < paletteNames.size(); ++i)
        strcpy_s(paletteRecords[i].name, paletteNames[i].c_str());
    auto paletteData = Obfuscate(paletteRecords, 0x66);
    {
        T5cResourceIndex index(t5c_index_parse(paletteData.data(), paletteData.size(), 1));
        CHECK(index.Valid() && index.PrepareLookup());
        const char* queries[] = {"ARMour", "Ar", "A", "ARM2", "Other", "other99", "zzz", ""};
        const int nums[] = {0, 1, 2, 9, 10, 12, 99, 100};
        for (const char* q : queries) for (int num : nums)
        {
            size_t best = static_cast<size_t>(-1), bestLen = 0;
            for (size_t i = paletteNames.size(); i-- > 0;)
            {
                std::string prefix = paletteNames[i];
                if (num == 1) {}
                else if (num < 10 && prefix.back() == num + '0')
                    prefix.resize(prefix.size()-1);
                else if (num >= 10 && prefix.size() >= 2 &&
                         atoi(prefix.substr(prefix.size()-2).c_str()) == num)
                    prefix.resize(prefix.size()-2);
                else continue;
                if (prefix.size() > bestLen && !_strnicmp(prefix.c_str(), q, prefix.size()))
                {
                    best = i;
                    bestLen = prefix.size();
                }
            }
            CHECK(index.FindPalette(q, num) == best);
        }
    }

    // Generate a genuine XOR-encrypted VSB index spanning multiple 4 KiB
    // pages. Variable name lengths, duplicate names, and a 255-byte name.
    std::vector<std::string> names;
    for (int i = 0; i < 180; ++i)
        names.push_back("Fixture sound with padding " + std::to_string(i));
    names[1] = names[0];
    names.back() = std::string(255, 'Q');
    uint32_t end = 4;
    for (const auto& name : names) end += static_cast<uint32_t>(name.size() + 12);
    CHECK(end > 4096);
    std::vector<unsigned char> vsb;
    Append32(vsb, static_cast<uint32_t>(names.size()));
    for (size_t i = 0; i < names.size(); ++i)
    {
        vsb.push_back(static_cast<unsigned char>(names[i].size()));
        vsb.insert(vsb.end(), names[i].begin(), names[i].end());
        Append32(vsb, end + static_cast<uint32_t>(i * 4));
        Append32(vsb, 4);
        vsb.push_back(0x22); vsb.push_back(0x56); // 22050 Hz
        vsb.push_back(16);
    }
    CHECK(vsb.size() == end);
    for (size_t i = 0; i < names.size() * 4; ++i)
        vsb.push_back(static_cast<unsigned char>(i % 251));
    const wchar_t* path = L"T5C-index-test.vsb";
    CHECK(WriteVSB(path, vsb));
    void* reader = OpenVSB(path);
    CHECK(reader);
    {
        T5cResourceIndex index(t5c_index_read_vsb(reader));
        CHECK(index.Valid() && index.Count() == names.size() && index.VsbEnd() == end);
        CHECK(index.PrepareLookup());
        CHECK(index.Unique() == names.size() - 1);
        CHECK(index.Find("FIXTURE SOUND WITH PADDING 0") == 0);
        CHECK(index.Find("missing") == static_cast<size_t>(-1));
        for (size_t i = 0; i < names.size(); ++i)
        {
            std::string query = names[i];
            for (char& ch : query) ch = static_cast<char>(tolower(static_cast<unsigned char>(ch)));
            size_t expected = 0;
            while (expected < names.size() && _stricmp(names[expected].c_str(), query.c_str()))
                ++expected;
            CHECK(index.Find(query.c_str()) == expected);
        }
        T5cSoundIndexEntry entry;
        unsigned char pcm[4];
        for (size_t i = 0; i < names.size(); ++i)
        {
            CHECK(index.Get(i, entry));
            CHECK(strcmp(reinterpret_cast<const char*>(entry.name), names[i].c_str()) == 0);
            CHECK(entry.offset == end + i * 4 && entry.size == 4 && entry.rate == 22050 && entry.bits == 16);
            CHECK(t5c_archive_read(reader, entry.offset, pcm, sizeof(pcm)));
            CHECK(memcmp(pcm, vsb.data() + entry.offset, sizeof(pcm)) == 0);
        }
        CHECK(!index.Get(names.size(), entry));
    }
    t5c_archive_close(reader);

    // Every payload range must be checked before publishing the sound index.
    vsb.pop_back();
    CHECK(WriteVSB(path, vsb));
    reader = OpenVSB(path);
    CHECK(reader && !t5c_index_read_vsb(reader));
    t5c_archive_close(reader);
    CHECK(DeleteFileW(path));
    puts("Rust resource index ABI: DDA offsets/order; palette RGB/name; encrypted VSB multi-page metadata/payload; invalid ranges; Rust name and palette lookup parity OK");
    return 0;
}
