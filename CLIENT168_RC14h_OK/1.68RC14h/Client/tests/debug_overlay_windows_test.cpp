#include "DebugOverlay.h"
#include <cassert>
#include <cstdio>
using namespace t5c::debug;
int main() {
    const auto launch=t5c::render::ReadLaunchOptions();
    assert(launch.debugOverlay);
    std::string restart; t5c::render::PreserveRendererOnRestart(restart);
    assert(restart.find("--t5c-debug-overlay")!=std::string::npos);
    Overlay overlay;
    assert(!overlay.Active());
    const auto rx=ReadCounter(Net().received);
    const auto tx=ReadCounter(Net().sent);
    CountUdp(false,32);CountUdp(true,64);
    assert(ReadCounter(Net().received)==rx && ReadCounter(Net().sent)==tx);
    assert(overlay.Start());
    assert(overlay.Active());
    CountUdp(false,1024);CountUdp(true,512);CountUdp(true,-1);
    assert(ReadCounter(Net().received)==rx+1024 && ReadCounter(Net().sent)==tx+512);
    bool drawn=false;
    const auto start=GetTickCount64();
    while (!drawn && GetTickCount64()-start<15000) {
        overlay.Presented(60);
        assert(overlay.Update(1280,800,[&](const unsigned char* pixels,size_t len,unsigned w,unsigned h) {
            assert(w==Overlay::Width && h==Overlay::Height && len==size_t(w)*h*4);
            unsigned fg=0,bg=0;
            for(size_t i=3;i<len;i+=4){if(pixels[i]==255)++fg;else if(pixels[i]==205)++bg;}
            assert(fg>0 && bg>0);
            drawn=true;return true;
        }));
        Sleep(25);
    }
    assert(drawn);
    // Geometry changes re-stage the complete cached bitmap.
    bool resized=false;
    const auto resizeStart=GetTickCount64();
    while (!resized && GetTickCount64()-resizeStart<1000) {
        assert(overlay.Update(640,480,[&](const unsigned char*,size_t,unsigned,unsigned){resized=true;return true;}));
        Sleep(10);
    }
    assert(resized);
    overlay.Stop();
    assert(!overlay.Active());
    CountUdp(false,4);
    assert(ReadCounter(Net().received)==rx+1024);
    std::puts("Win32 asynchronous debug sample, RGBA text bitmap, UDP counting, resize and stop PASS");
}
