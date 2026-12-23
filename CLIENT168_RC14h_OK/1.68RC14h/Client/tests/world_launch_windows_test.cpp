#include "RenderLaunch.h"
#include <cassert>
#include <string>

int main(int argc, char** argv) {
    assert(argc >= 2);
    const auto options = t5c::render::ReadLaunchOptions();
    assert(std::string(options.world.Name()) == argv[1]);
    assert(options.world.explicitArgument == (argc > 2));
    std::string restart;
    t5c::render::PreserveRendererOnRestart(restart);
    assert(restart == std::string("--t5c-wgpu ") + options.world.Flag());
}
