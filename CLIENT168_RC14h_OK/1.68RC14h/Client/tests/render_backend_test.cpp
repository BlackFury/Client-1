#include "RenderBackend.h"
#include "Rgb565Lighting.h"
#include "WorldLoadingVisibility.h"
#include "SpriteOverlayGeometry.h"
#include "OrderedOverlayQueue.h"
#include "IDirectXPcx.H"
#include "RustAssetPacks.h"
#include "NewInterface/HudMath.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace t5c::render;

namespace {
int calls = 0;
int fitCalls = 0;
bool decodeSucceeds = true;

struct FakeFrame final : FrameBackend {
    int clearCount = 0;
    int presentCount = 0;
    bool clearResult = true;

    bool ClearBlack() override { ++clearCount; return clearResult; }
    void Present() override { ++presentCount; }
};

struct FakeImage final : ImageTarget {
    PixelFormat layout = {16, 0xf800, 0x07e0, 0x001f, 0};
    mutable int describeCount = 0;
    int uploadCount = 0;
    bool describeSucceeds = true;
    bool uploadSucceeds = true;

    bool DescribeFormat(PixelFormat& format) const override {
        ++describeCount;
        format = layout;
        return describeSucceeds;
    }
    bool Upload(const ImageView& image) override {
        ++uploadCount;
        assert(HasCompleteRows(image));
        assert(image.width == 2 && image.height == 2 && image.pitch == 4);
        assert(image.byteCount == 8);
        assert(image.format.bitsPerPixel == 16);
        const unsigned char expected[] = {0, 248, 224, 7, 31, 0, 255, 255};
        assert(std::memcmp(image.pixels, expected, sizeof(expected)) == 0);
        return uploadSucceeds;
    }
};
}

#if defined(_WIN32)
#define T5C_RUST_CALL __cdecl
#else
#define T5C_RUST_CALL
#endif
// Test double for the Rust decoder: exercises the actual portable C++ loader,
// argument forwarding and upload/error propagation; actual pixel decoding is
// separately covered by the Rust unit tests.
extern "C" int T5C_RUST_CALL t5c_pcx_blit_rgb16(
    const unsigned char* input, std::size_t inputSize, unsigned char* output,
    std::size_t outputSize, std::size_t width, std::size_t height, std::size_t pitch,
    unsigned short red, unsigned short green, unsigned short blue) {
    ++calls;
    assert(inputSize == 4 && std::memcmp(input, "test", 4) == 0);
    assert(outputSize == 8 && width == 2 && height == 2 && pitch == 4);
    assert(red == 0xf800 && green == 0x07e0 && blue == 0x001f);
    if (!decodeSucceeds) return 0;
    const unsigned char decoded[] = {0, 248, 224, 7, 31, 0, 255, 255};
    std::memcpy(output, decoded, sizeof(decoded));
    return 1;
}

extern "C" int T5C_RUST_CALL t5c_pcx_fit_rgb16(
    const unsigned char* input, std::size_t inputSize, unsigned char* output,
    std::size_t outputSize, std::size_t width, std::size_t height, std::size_t pitch,
    unsigned short red, unsigned short green, unsigned short blue) {
    ++fitCalls;
    return t5c_pcx_blit_rgb16(input, inputSize, output, outputSize, width, height, pitch, red, green, blue);
}

// The portable contract has no Rust static library. The actual pack and PNG
// integration is covered separately on Win32 with the real Rust ABI.
extern "C" int T5C_RUST_CALL t5c_asset_candidate(
    unsigned int, const unsigned char*, std::size_t, std::size_t,
    unsigned char*, std::size_t) { return 0; }
extern "C" int T5C_RUST_CALL t5c_png_fit_rgb16(
    const unsigned char*, std::size_t, unsigned char*, std::size_t,
    std::size_t, std::size_t, std::size_t, unsigned short, unsigned short, unsigned short) { return 0; }

int main(int argc, char** argv) {
    assert(argc == 2);
    const auto viewport=FitOutputViewport(1280,800,2560,1440);
    assert(viewport.x==128 && viewport.y==0 && viewport.width==2304 && viewport.height==1440);
    int vx=0,vy=0;
    assert(!MapOutputPoint(viewport,1280,800,127,720,vx,vy));
    assert(!MapOutputPoint(viewport,1280,800,2432,720,vx,vy));
    assert(MapOutputPoint(viewport,1280,800,128,0,vx,vy) && vx==0 && vy==0);
    assert(MapOutputPoint(viewport,1280,800,2431,1439,vx,vy) && vx==1279 && vy==799);
    const auto square=FitOutputViewport(1280,800,800,800);
    assert(square.x==0 && square.y==150 && square.width==800 && square.height==500);
    assert(!MapOutputPoint(square,1280,800,400,149,vx,vy));
    assert(MapOutputPoint(square,1280,800,400,400,vx,vy) && vx==640 && vy==400);
    const auto exact=FitOutputViewport(1280,720,2560,1440);
    assert(exact.x==0 && exact.y==0 && exact.width==2560 && exact.height==1440);
    assert(FitOutputViewport(1280,800,1281,800).x==0);
    assert(FitOutputViewport(0,800,100,100).width==0);
    assert(FitOutputViewport(1280,800,1,1).height==1);
    // The output fills the actual window for tile-rounding differences;
    // pick coordinates on both formerly black edges use the same viewport.
    const auto filled=PresentOutputViewport(1920,1072,2560,1440);
    assert(filled.x==0 && filled.y==0 && filled.width==2560 && filled.height==1440);
    assert(MapOutputPoint(filled,1920,1072,0,0,vx,vy) && vx==0 && vy==0);
    assert(MapOutputPoint(filled,1920,1072,2559,1439,vx,vy) && vx==1919 && vy==1071);
    assert(PresentOutputViewport(1280,800,2560,1440).x==128);
    assert(PresentOutputViewport(1280,800,1281,800).width==1281);
    assert(PresentOutputViewport(100,100,102,100).width==102);
    assert(PresentOutputViewport(100,100,103,100).width==100);
    assert(PresentOutputViewport(1280,800,0,800).width==0);
    // Initial world loading: missing art has no delay, a redraw or second
    // phase does not restart the timer, and only the initial world frame ends it.
    WorldLoadingVisibility visibility;
    assert(visibility.RemainingMs(10) == 0);
    assert(!visibility.Finish());
    visibility.MarkPresented(0);
    assert(visibility.RemainingMs(0) == 1000);
    visibility.MarkPresented(300);
    assert(visibility.RemainingMs(300) == 700);
    assert(visibility.RemainingMs(999) == 1);
    assert(visibility.RemainingMs(1000) == 0);
    assert(visibility.RemainingMs(6000) == 0);
    assert(visibility.Finish());
    assert(!visibility.Finish());
    assert(visibility.RemainingMs(6100) == 0);
    visibility.MarkPresented(7000);
    assert(visibility.RemainingMs(6999) == 1000);
    assert(visibility.RemainingMs(7200) == 800);
    visibility.Reset();
    assert(visibility.RemainingMs(7200) == 0);
    visibility.MarkPresented(8000);
    assert(visibility.RemainingMs(8500) == 500);
    assert(visibility.RemainingMs(10000) == 0);
    std::puts("World loading first-frame visibility contracts passed.");
    // Source and destination remain one-to-one when clipped at either edge.
    OverlayGeometry overlay = {};
    assert(ClipStaticOverlay(-2,6,4,3,{0,0,10,8},overlay));
    assert(overlay.originX == -2 && overlay.originY == 6);
    assert(overlay.source.left == 2 && overlay.source.top == 0 &&
           overlay.source.right == 4 && overlay.source.bottom == 2);
    assert(overlay.destination.left == 0 && overlay.destination.top == 6 &&
           overlay.destination.right == 2 && overlay.destination.bottom == 8);
    assert(ClipStaticOverlay(8,-1,4,3,{0,0,10,8},overlay));
    assert(overlay.source.left == 0 && overlay.source.top == 1 &&
           overlay.source.right == 2 && overlay.source.bottom == 3);
    assert(overlay.destination.left == 8 && overlay.destination.top == 0 &&
           overlay.destination.right == 10 && overlay.destination.bottom == 2);
    assert(!ClipStaticOverlay(10,0,4,3,{0,0,10,8},overlay));
    assert(!ClipStaticOverlay(0,0,513,3,{0,0,10,8},overlay));
    assert(!ClipStaticOverlay(-2147483647,0,4,3,{0,0,10,8},overlay));
    assert(!ClipStaticOverlay(2147483647,0,4,3,{0,0,10,8},overlay));
    assert(!ClipStaticOverlay(0,0,4,3,{0,0,0,8},overlay));
    std::puts("Static sprite clipping and CPU replay geometry contracts passed.");
    struct TestCommand {
        int value = 0;
        void Reset() { value = 0; }
    };
    OrderedOverlayQueue<TestCommand,2> ordered;
    assert(ordered.Append([](TestCommand& v) { v.value=1; return true; }));
    assert(!ordered.Append([](TestCommand&) { return false; }));
    assert(ordered.Append([](TestCommand& v) { v.value=2; return true; }));
    assert(!ordered.Append([](TestCommand&) { assert(false); return true; }));
    assert(ordered.Size()==2 && ordered.At(0).value==1 && ordered.At(1).value==2);
    int seen=0;
    // A CPU-only operation must replay the queue first, in order, even if a
    // retained blit fails; later commands must not be lost or repeated.
    assert(!ordered.Flush([&](const TestCommand& v) { assert(v.value==++seen); return v.value!=1; }));
    assert(seen==2 && ordered.Size()==0);
    assert(ordered.Flush([](const TestCommand&) { assert(false); return false; }));
    assert(ordered.Append([](TestCommand& v) { assert(v.value==0); v.value=3; return true; }));
    assert(ordered.Flush([&](const TestCommand& v) { assert(v.value==++seen); return true; }));
    assert(seen==3 && ordered.Size()==0);
    std::puts("Ordered overlay capacity, rejection, CPU replay and reset contracts passed.");


    const auto rgb565 = Rgb565Format();
    assert(IsRgb565(rgb565));
    assert(!IsRgb565({16, 0x7c00, 0x03e0, 0x001f, 0}));
    assert(!IsRgb565({32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0}));
    assert(!IsRgb565({16, 0xf800, 0x07e0, 0x001f, 1}));
    Rgb565DibLayout dib = {};
    assert(DescribeRgb565Dib(3, 2, 10, dib));
    assert(dib.rowBytes == 6 && dib.pitch == 8 && dib.byteCount == 16 && dib.sourceBytes == 16);
    assert(DescribeRgb565Dib(1280, 720, 2560, dib));
    assert(dib.rowBytes == 2560 && dib.pitch == 2560 && dib.byteCount == 1843200);
    assert(!DescribeRgb565Dib(3, 2, 5, dib));
    assert(!DescribeRgb565Dib(0, 2, 8, dib));
    assert(!DescribeRgb565Dib(8193, 2, 20000, dib));
    assert(!DescribeRgb565Dib(2, 3, static_cast<std::size_t>(-1), dib));
    assert(SameAspect(1280, 720, 2560, 1440));
    assert(SameAspect(1280, 800, 1920, 1200));
    assert(!SameAspect(1280, 800, 2560, 1440));
    assert(!SameAspect(1280, 720, 0, 1440));
    // The launcher checkbox is ignored only for the opt-in modern renderer.
    assert(!EffectiveWindowedMode(false, false));
    assert(EffectiveWindowedMode(true, false));
    assert(EffectiveWindowedMode(false, true));
    assert(EffectiveWindowedMode(true, true));
    auto frame = BorderlessFrameSize({1280, 800}, 2560, 1440);
    assert(frame.width == 1280 && frame.height == 720);
    frame = BorderlessFrameSize({1280, 720}, 1920, 1200);
    assert(frame.width == 1280 && frame.height == 800);
    frame = BorderlessFrameSize({1280, 800}, 1600, 1200);
    assert(frame.width == 1024 && frame.height == 768);
    frame = BorderlessFrameSize({1280, 800}, 3440, 1440);
    assert(frame.width == 1280 && frame.height == 800);
    frame = BorderlessFrameSize({1024, 768}, 0, 0);
    assert(frame.width == 1024 && frame.height == 768);
    // Native logical view grows the terrain, not just output pixels.
    frame = NativeViewFrameSize({1280,800},2560,1440);
    assert(frame.width == 1920 && frame.height == 1072);
    frame = NativeViewFrameSize({1280,800},1920,1200);
    assert(frame.width == 1920 && frame.height == 1200);
    frame = NativeViewFrameSize({1280,800},1600,900);
    assert(frame.width == 1600 && frame.height == 896);
    frame = NativeViewFrameSize({1280,800},1024,768);
    assert(frame.width == 1280 && frame.height == 800);
    frame = NativeViewFrameSize({1280,800},0,0);
    assert(frame.width == 1280 && frame.height == 800);
    frame = NativeViewFrameSize({1280,800},7680,4320);
    assert(frame.width == 1920 && frame.height == 1072);
    assert(frame.width+96 <= 2048 && frame.height+48 <= 2048);
    const unsigned short virtualMap[] = {1,2,3,4,5,6};
    assert(VirtualMapTile(virtualMap,3,2,2,1,20)==6);
    assert(VirtualMapTile(virtualMap,3,2,3,0,20)==20);
    assert(VirtualMapTile(virtualMap,3,2,-1,1,20)==20);
    assert(VirtualMapTile(virtualMap,3,2,0,2,20)==20);
    assert(VirtualMapTile(nullptr,3,2,0,0,20)==20);
    assert(VirtualMapReloadMargin(256,41,36)==58);
    assert(VirtualMapReloadMargin(256,68,36)==63);
    // Dynamic resizing preserves full tiles, caps GPU geometry, and keeps
    // a usable HUD on small windows. Different dimensions change logical
    // geometry rather than just the output viewport.
    auto live=DynamicViewFrameSize(1600,900);
    assert(live.width==1600 && live.height==896);
    live=DynamicViewFrameSize(2560,1440);
    assert(live.width==1920 && live.height==1072);
    live=DynamicViewFrameSize(1280,800);
    assert(live.width==1280 && live.height==800);
    live=DynamicViewFrameSize(640,400);
    assert(live.width==1280 && live.height==800);
    live=DynamicViewFrameSize(1024,768);
    assert(live.width==1280 && live.height==960);
    live=DynamicViewFrameSize(3440,1440);
    assert(live.width==1920 && live.height==800);
    const int common[][2]={{1280,720},{1280,800},{1281,800},{1366,768},
        {1600,900},{1920,1080},{1920,1200},{2560,1440},{3440,1440},
        {3840,2160},{640,400},{1024,768},{1000,700}};
    for(const auto& client:common) {
        const auto f=DynamicViewFrameSize(client[0],client[1]);
        const auto v=PresentOutputViewport(f.width,f.height,client[0],client[1]);
        assert(v.x==0 && v.y==0 && v.width==client[0] && v.height==client[1]);
        assert(f.width%32==0 && f.height%16==0);
        assert(f.width>=1280 && f.height>=720 && f.width<=NativeViewMaxW && f.height<=NativeViewMaxH);
    }
    assert(DynamicViewFrameSize(0,0).width==0);
    assert(NativeGridCapacity==61*76);
    // Expensive full world frames reduce the session budget without bars,
    // repeated resize bouncing, or overriding player-selected world cadence.
    ViewPerformanceBudget budget;
    FrameSize reduced={};
    std::uint64_t average=0;
    const auto full=DynamicViewFrameSize(2560,1440);
    for(int i=0;i<32;++i) assert(!budget.Observe(2560,1440,full,30000,31,reduced,average));
    assert(budget.WidthBudget()==NativeViewMaxW);
    for(int i=0;i<31;++i) assert(!budget.Observe(2560,1440,full,61000,31,reduced,average));
    assert(budget.Observe(2560,1440,full,61000,31,reduced,average));
    assert(average==61000 && reduced.width<full.width && reduced.height<full.height);
    auto guarded=PresentOutputViewport(reduced.width,reduced.height,2560,1440);
    assert(guarded.width==2560 && guarded.height==1440);
    const auto cap=budget.WidthBudget();
    for(int i=0;i<100;++i) assert(!budget.Observe(2560,1440,full,61000,31,reduced,average));
    assert(budget.WidthBudget()==cap);
    assert(PresentOutputViewport(DynamicViewFrameSize(3440,1440,1280).width,
        DynamicViewFrameSize(3440,1440,1280).height,3440,1440).width==3440);

    // Independent historical packed-channel formula: validate exact SSE2
    // pixels including odd vector tails, padding, and per-2x2 light cells.
#if defined(T5C_LIGHT_SSE2)
    for(unsigned w:{2u,10u,32u,1280u,1920u}) {
        const unsigned h=14,pitch=w*2+10;
        std::vector<unsigned char> original(static_cast<size_t>(pitch)*h,0x33),
            lit(static_cast<size_t>(pitch)*h,0x99);
        std::vector<std::uint16_t> lights(static_cast<size_t>(w/2)*(h/2));
        unsigned state=1234567;
        for(auto& l:lights) {state=state*1664525u+1013904223u;l=static_cast<std::uint16_t>(state>>16);}
        for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
            state=state*1664525u+1013904223u;
            const auto v=static_cast<std::uint16_t>(state>>16);
            std::memcpy(&original[static_cast<size_t>(y)*pitch+x*2],&v,2);
        }
        assert(FastRgb565Lighting(original.data(),lit.data(),pitch,pitch,lights.data(),w,h));
        for(unsigned y=0;y<h;++y) {
            for(unsigned x=0;x<w;++x) {
                std::uint16_t p=0,actual=0;const auto at=static_cast<size_t>(y)*pitch+x*2;
                std::memcpy(&p,&original[at],2);std::memcpy(&actual,&lit[at],2);
                const std::uint32_t l=lights[static_cast<size_t>(y/2)*(w/2)+x/2];
                const auto expected=(((p&0xf800u)*(l&0x7c00u)>>15)&0xf800u) |
                    (((p&0x07e0u)*(l&0x03e0u)>>10)&0x07e0u) |
                    (((p&0x001fu)*(l&0x001fu)>>5)&0x001fu);
                assert(actual==expected);
            }
            for(unsigned x=w*2;x<pitch;++x) assert(lit[static_cast<size_t>(y)*pitch+x]==0x99);
        }
    }
#endif
    DynamicViewDebounce resize;
    const FrameSize oldView={1280,800}, nextView={1600,896}, finalView={1920,1072};
    assert(!resize.Ready(nextView,oldView,1000));
    assert(!resize.Ready(nextView,oldView,1219));
    assert(resize.Ready(nextView,oldView,1220));
    assert(!resize.Ready(finalView,oldView,1221));
    assert(!resize.Ready(finalView,oldView,1440));
    assert(resize.Ready(finalView,oldView,1441));
    assert(!resize.Ready(finalView,finalView,1442));
    assert(!resize.Ready(nextView,finalView,0xfffffff0u));
    assert(resize.Ready(nextView,finalView,0xd0u));
    std::puts("Modern launch, dynamic native view, virtual map bounds and borderless resolution contracts passed.");
    int trials = 0;
    assert(LoadBackgroundVariant(720, [&](int h) { ++trials; return h == 800; }) == 800);
    assert(trials == 2);
    trials = 0;
    assert(LoadBackgroundVariant(800, [&](int h) { ++trials; return h == 800; }) == 800);
    assert(trials == 1);
    trials = 0;
    assert(LoadBackgroundVariant(720, [&](int) { ++trials; return false; }) == 0);
    assert(trials == 5); // preferred never tried twice
    auto crop = CoverCrop(1280, 800, 1280, 720);
    assert(crop.left == 0 && crop.top == 40 && crop.right == 1280 && crop.bottom == 760);
    crop = CoverCrop(1024, 768, 1280, 720);
    assert(crop.left == 0 && crop.top == 96 && crop.right == 1024 && crop.bottom == 672);
    crop = CoverCrop(1920, 1080, 1280, 800);
    assert(crop.left == 96 && crop.top == 0 && crop.right == 1824 && crop.bottom == 1080);
    crop = CoverCrop(0, 800, 1280, 720);
    assert(crop.right == 0 && crop.bottom == 0);
    std::puts("Background fallback and centered crop contracts passed.");
    int pcxTrials = 0;
    assert(LoadPcxScreenVariant(LoadingScreenKind::Startup, 720, [&](const char* name) {
        ++pcxTrials;
        return std::strcmp(name, "ISP800.PCX") == 0;
    }) == "ISP800.PCX");
    assert(pcxTrials == 2);
    pcxTrials = 0;
    assert(LoadPcxScreenVariant(LoadingScreenKind::World, 720, [&](const char* name) {
        ++pcxTrials;
        assert(std::strncmp(name, "ISP", 3) != 0);
        return std::strcmp(name, "LOAD800.PCX") == 0;
    }) == "LOAD800.PCX");
    assert(pcxTrials == 2);
    assert(LoadPcxScreenVariant(LoadingScreenKind::Startup, 720, [](const char* name) {
        return std::strcmp(name, "720.PCX") == 0 || std::strcmp(name, "ISP800.PCX") == 0;
    }) == "ISP800.PCX"); // prefer phase-specific resources
    assert(LoadPcxScreenVariant(LoadingScreenKind::World, 720, [](const char* name) {
        return std::strcmp(name, "800.PCX") == 0;
    }) == "800.PCX"); // numeric custom installation still works
    assert(LoadPcxScreenVariant(LoadingScreenKind::Startup, 720, [](const char*) {
        return false;
    }).empty());
    std::puts("Startup/world PCX name contracts passed.");
    const auto compact = HudMath::CharacterSheet(576, 368);
    assert(!compact.extended && compact.width == 576 && compact.height == 368);
    assert(compact.titleX == 237 && compact.xpLabelY == 281 && compact.xpValueY == 301);
    const auto extended = HudMath::CharacterSheet(700, 408);
    assert(extended.extended && extended.width == 700 && extended.height == 408);
    assert(extended.titleX == 300 && extended.xpLabelY == 321 && extended.xpValueY == 342);
    assert(!HudMath::CharacterSheet(700, 368).extended);
    assert(!HudMath::CharacterSheet(0, 0).extended);

    // HUD geometry and XP values are independent of graphics and the wire protocol.
    assert(HudMath::ChatWidth(1016) == 1024);
    assert(HudMath::ChatWidth(1024) == 1024);
    assert(HudMath::ChatWidth(1272) == 1280);
    assert(HudMath::ChatWidth(1280) == 1280);
    assert(HudMath::ChatRight(1280, 1024) == 1024);
    assert(HudMath::ChatRight(800, 1024) == 800);
    assert(HudMath::XPPercent(1, 144, 1000, 1000) == 14);
    assert(HudMath::XPPercent(1, 0, 0, 1000) == 0);
    assert(HudMath::XPPercent(1, 1000, 0, 1000) == 100);
    assert(HudMath::XPPercent(2, 2500, 1000, 4000) == 50);
    assert(HudMath::XPPercent(2, 1000, 4000, 4000) == 0);
    assert(HudMath::XPPercent(2, 500, 1000, 4000) == 0);
    assert(HudMath::XPPercent(2, 5000, 1000, 4000) == 100);
    assert(HudMath::XPPercent(2, 10000000000LL, 5000000000LL, 15000000000LL) == 50);
    assert(HudMath::XPPercent(2, INT64_MAX - 1, INT64_MAX - 100, INT64_MAX) == 99);

    FakeFrame a, b;
    auto& frames = Frames();
    assert(!frames.ClearBlack());
    frames.Present();
    frames.Attach(a);
    assert(frames.ClearBlack());
    frames.Present();
    assert(a.clearCount == 1 && a.presentCount == 1);
    a.clearResult = false;
    assert(!frames.ClearBlack());
    frames.Attach(b);
    frames.Detach(a);
    frames.Present();
    assert(a.presentCount == 1 && b.presentCount == 1);
    frames.Detach(b);
    frames.Present();
    assert(!frames.ClearBlack() && b.presentCount == 1);

    // Independent source stride and last-row length.
    unsigned char bytes[10] = {};
    ImageView view = {bytes, sizeof(bytes), 2, 2, 6, {16, 0xf800, 0x07e0, 0x001f, 0}};
    assert(HasCompleteRows(view));
    view.byteCount = 9;
    assert(!HasCompleteRows(view));
    view.byteCount = sizeof(bytes);
    view.pitch = 3;
    assert(!HasCompleteRows(view));
    view.pitch = 6;
    view.width = static_cast<std::size_t>(-1);
    assert(!HasCompleteRows(view));
    view.width = 2;
    view.height = 0;
    assert(!HasCompleteRows(view));

    FILE* file = std::fopen(argv[1], "wb");
    assert(file);
    assert(std::fwrite("test", 1, 4, file) == 4);
    assert(std::fclose(file) == 0);
    IDirectXPcx loader;
    FakeImage target;
    assert(loader.LoadPcxImage(argv[1], 2, 2, target));
    assert(calls == 1 && target.uploadCount == 1);
    target.uploadSucceeds = false;
    assert(!loader.LoadPcxImage(argv[1], 2, 2, target));
    assert(calls == 2 && target.uploadCount == 2);
    decodeSucceeds = false;
    assert(!loader.LoadPcxImage(argv[1], 2, 2, target));
    assert(calls == 3 && target.uploadCount == 2);
    target.layout.bitsPerPixel = 32;
    assert(!loader.LoadPcxImage(argv[1], 2, 2, target));
    target.layout.bitsPerPixel = 16;
    target.describeSucceeds = false;
    assert(!loader.LoadPcxImage(argv[1], 2, 2, target));
    assert(!loader.LoadPcxImage(argv[1], -1, 2, target));
    assert(calls == 3 && target.uploadCount == 2);
    target.describeSucceeds = true;
    target.uploadSucceeds = true;
    target.layout.bitsPerPixel = 16;
    decodeSucceeds = true;
    assert(loader.LoadPcxImage(argv[1], 2, 2, target, true));
    assert(fitCalls == 1 && calls == 4 && target.uploadCount == 3);
    assert(std::remove(argv[1]) == 0);
    assert(!loader.LoadPcxImage(argv[1], 2, 2, target, true));
    assert(fitCalls == 1 && calls == 4 && target.uploadCount == 3);
    std::puts("Portable rendering contracts passed.");
}
