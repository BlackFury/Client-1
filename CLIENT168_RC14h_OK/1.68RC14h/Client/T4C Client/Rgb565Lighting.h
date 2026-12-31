#ifndef T5C_RGB565_LIGHTING_H
#define T5C_RGB565_LIGHTING_H
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#if defined(_M_IX86) || defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define T5C_LIGHT_SSE2 1
#endif

namespace t5c { namespace render {
// The historical RGB555 light sample multiplies each RGB565 channel by
// its 5-bit intensity and truncates at 1/32. A single sample covers 2x2
// world pixels. No color conversion, gamma or rounding change.
inline std::uint16_t LightRgb565(std::uint16_t p,std::uint16_t l) {
    const unsigned r=((p>>11)*((l>>10)&31u))>>5;
    const unsigned g=(((p>>5)&63u)*((l>>5)&31u))>>5;
    const unsigned b=((p&31u)*(l&31u))>>5;
    return static_cast<std::uint16_t>((r<<11)|(g<<5)|b);
}
#if defined(T5C_LIGHT_SSE2)
inline __m128i LightRgb565x8(__m128i pixels,__m128i light) {
    const auto mask5=_mm_set1_epi16(31);
    const auto mask6=_mm_set1_epi16(63);
    const auto r=_mm_srli_epi16(_mm_mullo_epi16(_mm_srli_epi16(pixels,11),
        _mm_and_si128(_mm_srli_epi16(light,10),mask5)),5);
    const auto g=_mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(_mm_srli_epi16(pixels,5),mask6),
        _mm_and_si128(_mm_srli_epi16(light,5),mask5)),5);
    const auto b=_mm_srli_epi16(_mm_mullo_epi16(_mm_and_si128(pixels,mask5),
        _mm_and_si128(light,mask5)),5);
    return _mm_or_si128(_mm_or_si128(_mm_slli_epi16(r,11),_mm_slli_epi16(g,5)),b);
}
#endif
// The old MergeLightMap assembly independently selects the stronger R, G
// and B RGB555 torch sample. Each channel fits signed 16-bit SIMD max;
// bit 15 is deliberately discarded, just as in the assembly.
inline std::uint16_t MergeRgb555Light(std::uint16_t a,std::uint16_t b) {
    unsigned out=0;
    for(unsigned mask : {0x7c00u,0x03e0u,0x001fu}) {
        const unsigned x=a&mask,y=b&mask;
        out|=x>y?x:y;
    }
    return static_cast<std::uint16_t>(out);
}
inline void MergeRgb555LightRow(const std::uint16_t* src,std::uint16_t* dst,std::size_t count,bool simd) {
    std::size_t i=0;
#if defined(T5C_LIGHT_SSE2)
    if(simd) {
        const auto r=_mm_set1_epi16(0x7c00),g=_mm_set1_epi16(0x03e0),b=_mm_set1_epi16(0x001f);
        for(;i+8<=count;i+=8) {
            const auto a=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src+i));
            const auto d=_mm_loadu_si128(reinterpret_cast<const __m128i*>(dst+i));
            const auto rr=_mm_max_epi16(_mm_and_si128(a,r),_mm_and_si128(d,r));
            const auto gg=_mm_max_epi16(_mm_and_si128(a,g),_mm_and_si128(d,g));
            const auto bb=_mm_max_epi16(_mm_and_si128(a,b),_mm_and_si128(d,b));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst+i),_mm_or_si128(_mm_or_si128(rr,gg),bb));
        }
    }
#else
    (void)simd;
#endif
    for(;i<count;++i) dst[i]=MergeRgb555Light(src[i],dst[i]);
}
// Caller checks SSE2 hardware support on 32-bit Windows. Only valid full
// even-sized surfaces with an independent destination and lightmap enter.
inline bool FastRgb565Lighting(const unsigned char* source,unsigned char* dest,
    std::size_t sourcePitch,std::size_t destPitch,const std::uint16_t* light,
    unsigned width,unsigned height) {
#if defined(T5C_LIGHT_SSE2)
    if(!source || !dest || !light || source==dest || width<2 || height<2 ||
        width>2048 || height>2048 || (width&1) || (height&1) ||
        sourcePitch<static_cast<std::size_t>(width)*2 || destPitch<static_cast<std::size_t>(width)*2 ||
        (sourcePitch&1) || (destPitch&1)) return false;
    for(unsigned y=0;y<height;y+=2) {
        const auto* l=light+static_cast<std::size_t>(y/2)*(width/2);
        const auto* src0=source+static_cast<std::size_t>(y)*sourcePitch;
        const auto* src1=src0+sourcePitch;
        auto* dst0=dest+static_cast<std::size_t>(y)*destPitch;
        auto* dst1=dst0+destPitch;
        unsigned x=0;
        for(;x+8<=width;x+=8) {
            const auto v=_mm_loadl_epi64(reinterpret_cast<const __m128i*>(l+x/2));
            const auto repeated=_mm_unpacklo_epi16(v,v);
            const auto p0=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src0+x*2));
            const auto p1=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src1+x*2));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst0+x*2),LightRgb565x8(p0,repeated));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst1+x*2),LightRgb565x8(p1,repeated));
        }
        // Unaligned widths are still supported and every padding byte stays untouched.
        for(;x<width;++x) {
            std::uint16_t p0,p1;
            std::memcpy(&p0,src0+x*2,2);std::memcpy(&p1,src1+x*2,2);
            p0=LightRgb565(p0,l[x/2]);p1=LightRgb565(p1,l[x/2]);
            std::memcpy(dst0+x*2,&p0,2);std::memcpy(dst1+x*2,&p1,2);
        }
    }
    return true;
#else
    (void)source;(void)dest;(void)sourcePitch;(void)destPitch;(void)light;(void)width;(void)height;
    return false;
#endif
}
}}
#endif
