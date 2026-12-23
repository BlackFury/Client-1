#include "WorldLaunchMode.h"
#include <cassert>
#include <string>
using t5c::render::WorldLaunchMode;

int main() {
    WorldLaunchMode mode{false, true, false}; // stale diagnostic environment
    mode.Apply(L"--t5c-wgpu");
    assert(!mode.live && mode.capture && !mode.explicitArgument);
    mode.Apply(L"--t5c-world-live");
    assert(mode.live && !mode.capture && mode.explicitArgument);
    assert(std::string(mode.Name()) == "live");
    std::string params = "--t5c-wgpu --t5c-world-diagnostic";
    mode.AppendRestartFlag(params);
    assert(params == "--t5c-wgpu --t5c-world-diagnostic --t5c-world-live");
    mode.AppendRestartFlag(params);
    assert(params == "--t5c-wgpu --t5c-world-diagnostic --t5c-world-live");
    mode.Apply(L"--t5c-world-diagnostic");
    assert(!mode.live && mode.capture);
    mode.Apply(L"--t5c-world-live-diagnostic");
    assert(mode.live && mode.capture);
    assert(std::string(mode.Flag()) == "--t5c-world-live-diagnostic");
    mode.Apply(L"--t5c-world-cpu");
    assert(!mode.live && !mode.capture);
    assert(std::string(mode.Flag()) == "--t5c-world-cpu");
    WorldLaunchMode fallback{true, true, false};
    std::string rest;
    fallback.AppendRestartFlag(rest);
    assert(rest == "--t5c-world-live-diagnostic");
    mode.Apply(L"--t5c-world-live-invalid");
    assert(!mode.live && !mode.capture);
}
