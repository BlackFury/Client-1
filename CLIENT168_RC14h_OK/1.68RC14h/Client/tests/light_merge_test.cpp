#include "Rgb565Lighting.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
#include <algorithm>
using namespace t5c::render;
static uint16_t historical(uint16_t a,uint16_t b) {
    const unsigned r=std::max(a&0x7c00,b&0x7c00);
    const unsigned g=std::max(a&0x03e0,b&0x03e0);
    const unsigned bl=std::max(a&0x001f,b&0x001f);
    return static_cast<uint16_t>(r+g+bl);
}
int main() {
    uint32_t rng=0x5c123456u;
    for(unsigned n=0;n<1026;++n) {
        std::vector<uint16_t> src(n+3),actual(n+3),scalar(n+3),expected(n+3);
        for(unsigned i=0;i<n+3;++i) {
            rng=rng*1664525u+1013904223u;src[i]=static_cast<uint16_t>(rng>>11);
            rng=rng*1664525u+1013904223u;actual[i]=static_cast<uint16_t>(rng>>13);
            scalar[i]=expected[i]=actual[i];
        }
        for(unsigned i=1;i<=n;++i) expected[i]=historical(src[i],actual[i]);
        MergeRgb555LightRow(src.data()+1,actual.data()+1,n,true);
        MergeRgb555LightRow(src.data()+1,scalar.data()+1,n,false);
        assert(actual==expected && scalar==expected);
    }
    for(unsigned a=0;a<65536;++a) {
      for(unsigned b: {0u,0x7fffu,0x8000u,0xffffu,0x03e0u,0x001fu,0x7c00u})
        assert(MergeRgb555Light(static_cast<uint16_t>(a),static_cast<uint16_t>(b))==historical(static_cast<uint16_t>(a),static_cast<uint16_t>(b)));
    }
    std::puts("RGB555 light merge parity: unaligned rows, tails, bit 15 and untouched borders PASS");
}
