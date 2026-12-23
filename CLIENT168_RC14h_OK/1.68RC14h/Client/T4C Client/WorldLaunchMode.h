#ifndef T5C_WORLD_LAUNCH_MODE_H
#define T5C_WORLD_LAUNCH_MODE_H

#include <cwchar>
#include <string>

namespace t5c {
namespace render {

struct WorldLaunchMode {
    bool live;
    bool capture;
    bool explicitArgument;

    void Apply(const wchar_t* arg) {
        if (std::wcscmp(arg, L"--t5c-world-live") == 0) {
            live = true; capture = false;
        } else if (std::wcscmp(arg, L"--t5c-world-diagnostic") == 0) {
            live = false; capture = true;
        } else if (std::wcscmp(arg, L"--t5c-world-cpu") == 0) {
            live = false; capture = false;
        } else if (std::wcscmp(arg, L"--t5c-world-live-diagnostic") == 0) {
            live = true; capture = true;
        } else {
            return;
        }
        explicitArgument = true;
    }

    const char* Name() const {
        return live ? (capture ? "live+diagnostic" : "live") : (capture ? "diagnostic" : "cpu");
    }

    const char* Flag() const {
        return live ? (capture ? "--t5c-world-live-diagnostic" : "--t5c-world-live")
                    : (capture ? "--t5c-world-diagnostic" : "--t5c-world-cpu");
    }

    // Last explicit switch wins. Preserve the effective choice even if the
    // restart goes through a shell that drops the inherited environment.
    void AppendRestartFlag(std::string& params) const {
        const std::string flag = Flag();
        const std::size_t end = params.find_last_not_of(" \t");
        if (end != std::string::npos && end + 1 >= flag.size()) {
            const std::size_t start = end + 1 - flag.size();
            if ((start == 0 || params[start-1] == ' ' || params[start-1] == '\t') &&
                params.compare(start, flag.size(), flag) == 0) return;
        }
        if (!params.empty()) params += " ";
        params += flag;
    }
};

}
}
#endif
