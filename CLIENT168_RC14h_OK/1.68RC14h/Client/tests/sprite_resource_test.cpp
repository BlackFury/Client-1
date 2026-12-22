#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <vector>
#include "RustArchive.h"
#include "RustSpriteResource.h"
#include "RustSpriteNck.h"
#include "Zlib/zlib.h"

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

static T5cSpriteHeader LegacyXor(T5cSpriteHeader h)
{
    h.kind ^= 0xaaaa; h.flags ^= 0x1458; h.width ^= 0x1234; h.height ^= 0x6242;
    h.x1 ^= 0x2355; h.y1 ^= 0xf6c3; h.x2 ^= 0xaaf3; h.y2 ^= 0xaaaa;
    h.transparency ^= 0x4321; h.transparent_index ^= 0x1234;
    h.unpacked ^= 0xddccbbaa; h.packed ^= 0xaabbccdd;
    return h;
}

static std::vector<unsigned char> Compress(const std::vector<unsigned char>& input)
{
    std::vector<unsigned char> out(input.size()*2 + 64);
    unsigned long size = static_cast<unsigned long>(out.size());
    if (compress2(out.data(), &size, input.data(), static_cast<unsigned long>(input.size()), 6) != Z_OK)
        return {};
    out.resize(size);
    return out;
}

static int TestCase(const wchar_t* path, uint16_t kind, uint16_t width, uint16_t height,
    const std::vector<unsigned char>& plain, const std::vector<unsigned char>& expectedPixels)
{
    const bool outerZip = width > 180 || height > 180;
    std::vector<unsigned char> packed = outerZip ? Compress(plain) : plain;
    CHECK(!packed.empty());
    T5cSpriteHeader original = {kind, 0x1234, width, height, -32768, -21, 32767, 45, 6, 255,
        static_cast<uint32_t>(plain.size()+8), static_cast<uint32_t>(packed.size())};
    T5cSpriteHeader wire = LegacyXor(original);
    FILE* f = _wfopen(path, L"wb");
    CHECK(f);
    CHECK(fwrite("DDA!", 1, 4, f) == 4);
    CHECK(fwrite("PAD", 1, 3, f) == 3);
    CHECK(fwrite(&wire, 1, sizeof(wire), f) == sizeof(wire));
    CHECK(fwrite(packed.data(), 1, packed.size(), f) == packed.size());
    CHECK(fclose(f) == 0);

    unsigned char sizeStorage[24] = {};
    const size_t off = (4 + 8 - (reinterpret_cast<uintptr_t>(sizeStorage) & 7)) & 7;
    void* a = t5c_archive_open(reinterpret_cast<const uint16_t*>(path), wcslen(path), 0,
        reinterpret_cast<uint64_t*>(sizeStorage + off));
    uint64_t size = 0;
    memcpy(&size, sizeStorage + off, sizeof(size));
    CHECK(a && size == 4+3+sizeof(wire)+packed.size());
    unsigned char bytes[28];
    CHECK(t5c_archive_read(a,3,bytes,sizeof(bytes)));
    T5cSpriteHeader decoded = {};
    CHECK(t5c_sprite_decode_header(bytes,sizeof(bytes),&decoded));
    CHECK(memcmp(&decoded,&original,sizeof(decoded)) == 0);
    CHECK(!t5c_sprite_decode_header(bytes,27,&decoded));
    size_t written = 999;
    std::vector<unsigned char> actual(original.unpacked+8, 0xa6);
    CHECK(t5c_sprite_read_payload(a,3+sizeof(wire),&decoded,actual.data(),original.unpacked,&written));
    CHECK(written == plain.size());
    CHECK(memcmp(actual.data(),plain.data(),written) == 0);
    for (size_t i=written; i<original.unpacked; ++i) CHECK(actual[i] == 0);
    for (size_t i=original.unpacked; i<actual.size(); ++i) CHECK(actual[i] == 0xa6);
    if (outerZip)
    {
        std::vector<unsigned char> reference(original.unpacked);
        unsigned long refSize = original.unpacked;
        CHECK(uncompress(reference.data(),&refSize,packed.data(),static_cast<unsigned long>(packed.size())) == Z_OK);
        CHECK(refSize == written && memcmp(reference.data(),actual.data(),written)==0);
    }
    const size_t payloadLen = written;
    CHECK(!t5c_sprite_read_payload(a,4+sizeof(wire),&decoded,actual.data(),original.unpacked,&written));
    CHECK(written == 0);
    CHECK(!t5c_sprite_read_payload(a,3+sizeof(wire),&decoded,actual.data(),original.unpacked-1,&written));
    CHECK(written == 0);
    if (kind == 9)
    {
        const size_t capacity = t5c_sprite_zip_capacity(actual.data(),payloadLen);
        CHECK(capacity == expectedPixels.size()+4);
        std::vector<unsigned char> output(capacity+5,0xa6);
        CHECK(t5c_sprite_unpack_zip(actual.data(),payloadLen,output.data(),capacity,width,height,&written));
        CHECK(written == expectedPixels.size() && memcmp(output.data(),expectedPixels.data(),written)==0);
        std::vector<unsigned char> reference(capacity);
        unsigned long refSize = static_cast<unsigned long>(capacity);
        CHECK(uncompress(reference.data(),&refSize,plain.data()+4,static_cast<unsigned long>(plain.size()-4))==Z_OK);
        CHECK(refSize == written && memcmp(reference.data(),output.data(),written)==0);
        for(size_t i=capacity; i<output.size(); ++i) CHECK(output[i]==0xa6);
        CHECK(!t5c_sprite_unpack_zip(actual.data(),payloadLen-2,output.data(),capacity,width,height,&written));
        CHECK(written==0);
    }
    if (kind == 2 && !outerZip)
    {
        std::vector<unsigned char> output(expectedPixels.size(),0);
        CHECK(t5c_nck_unpack_indexed(actual.data(),payloadLen,output.data(),output.size(),width,height,255));
        CHECK(output == expectedPixels);
    }
    t5c_archive_close(a);
    CHECK(DeleteFileW(path));
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    CHECK(argc==2);
    CHECK(SetCurrentDirectoryW(argv[1]));
    std::vector<unsigned char> raw(180*2);
    for(size_t i=0;i<raw.size();++i) raw[i]=static_cast<unsigned char>(i%251);
    CHECK(TestCase(L"raw.dda",1,180,2,raw,{})==0);
    raw.resize(181*2,0x33);
    CHECK(TestCase(L"wide.dda",1,181,2,raw,{})==0);
    raw.resize(2*181,0x44);
    CHECK(TestCase(L"tall.dda",1,2,181,raw,{})==0);
    const std::vector<unsigned char> nck={0,0,0,3,0,1,2,3,0};
    const std::vector<unsigned char> pixels={1,2,3,255};
    CHECK(TestCase(L"nck.dda",2,3,1,nck,pixels)==0);
    CHECK(TestCase(L"nck-wide.dda",2,181,1,nck,{})==0);
    for (uint16_t w : {uint16_t(3),uint16_t(181)})
    {
        const size_t stride=(w+3)&~size_t(3);
        std::vector<unsigned char> expected(stride*2);
        for(size_t i=0;i<expected.size();++i) expected[i]=static_cast<unsigned char>(i%251);
        uint32_t cap=static_cast<uint32_t>(expected.size()+4);
        std::vector<unsigned char> inner(4);
        memcpy(inner.data(),&cap,4);
        auto compressed=Compress(expected);
        CHECK(!compressed.empty());
        inner.insert(inner.end(),compressed.begin(),compressed.end());
        CHECK(TestCase(L"zip.dda",9,w,2,inner,expected)==0);
    }
    T5cSpriteHeader absent={3,0,0,0,0,0,0,0,0,0,0,0};
    T5cSpriteHeader wire=LegacyXor(absent), decoded={};
    CHECK(t5c_sprite_decode_header(reinterpret_cast<const unsigned char*>(&wire),sizeof(wire),&decoded));
    CHECK(memcmp(&absent,&decoded,sizeof(absent))==0);
    puts("Rust DDA sprite metadata/payload ABI matches historical XOR and zlib: raw, NCK, ZIP, threshold, signed offsets, padding and bounds OK");
    return 0;
}
