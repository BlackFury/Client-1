#include "RenderLaunch.h"
#include <cassert>
#include <string>

int main(int argc, char** argv) {
    assert(argc >= 2);
    const auto options = t5c::render::ReadLaunchOptions();
    assert(std::string(options.world.Name()) == argv[1]);
    const bool hdTest=argc>3 && std::string(argv[2])=="--t5c-world-live";
    assert(options.world.explicitArgument == (argc > 2));
    std::string restart;
    t5c::render::PreserveRendererOnRestart(restart);
    if(!hdTest) {
        assert(restart == std::string("--t5c-wgpu ") + options.world.Flag());
    } else {
        const std::string mode=argv[3];
        const bool contours=mode=="--t5c-hd-v11-contours";
        assert(options.hd && options.v11Mode==(contours?1u:2u));
        t5c::render::ApplyHdLaunchOptions(options);
        assert(t5c::render::EnvEquals("T5C_WORLD_HD","1"));
        assert(t5c::render::EnvEquals("T5C_WORLD_HD_V11_DIAGNOSTICS","1"));
        assert(t5c::render::EnvEquals("T5C_WORLD_HD_V11_CONTOURS",contours?"1":"0"));
        assert(restart.find(mode)!=std::string::npos);
        assert(restart.find("--t5c-hd")!=std::string::npos);
        assert(options.hdInventory && restart.find("--t5c-hd-inventory")!=std::string::npos);
    }
}
