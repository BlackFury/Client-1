#ifndef T5C_RENDER_LAUNCH_H
#define T5C_RENDER_LAUNCH_H

#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include "WorldLaunchMode.h"

namespace t5c {
namespace render {

struct LaunchOptions {
    bool wgpu;
    bool borderless;
    bool explicitArgument;
    WorldLaunchMode world;
    bool debugOverlay;
    bool nativeView;
    bool hd,hdInventory,v10Diagnostics;
    // 0: environment/default; 1: independent contours; 2: classic.
    unsigned v11Mode;
};

inline bool EnvEquals(const char* key, const char* value) {
    char buffer[32] = {};
    DWORD length = GetEnvironmentVariableA(key, buffer, sizeof(buffer));
    return length > 0 && length < sizeof(buffer) && _stricmp(buffer, value) == 0;
}

// Explicit switches take precedence over the environment. This survives
// launches through Explorer, elevation and the legacy client's own restart.
inline LaunchOptions ReadLaunchOptions() {
    LaunchOptions options = {true, false, false,
        {EnvEquals("T5C_WORLD_GPU_LIVE", "1"), EnvEquals("T5C_WORLD_CAPTURE", "1"), false},EnvEquals("T5C_DEBUG_OVERLAY","1"), EnvEquals("T5C_NATIVE_VIEW","1"),
        EnvEquals("T5C_WORLD_HD","1"), EnvEquals("T5C_WORLD_HD_INVENTORY","1"),
        EnvEquals("T5C_WORLD_HD_V10_DIAGNOSTICS","1"), EnvEquals("T5C_WORLD_HD_V11_CONTOURS","1")?1u:
          (EnvEquals("T5C_WORLD_HD_V11_DIAGNOSTICS","1")?2u:0u)};
    int count = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (args) {
        for (int i = 1; i < count; ++i) {
            options.world.Apply(args[i]);
            if (wcscmp(args[i],L"--t5c-hd")==0) options.hd=true;
            if (wcscmp(args[i],L"--t5c-hd-inventory")==0) options.hdInventory=true;
            if (wcscmp(args[i],L"--t5c-hd-v10-diagnostics")==0) options.v10Diagnostics=true;
            if (wcscmp(args[i],L"--t5c-hd-v11-contours")==0) {options.hd=true;options.v11Mode=1;}
            if (wcscmp(args[i],L"--t5c-hd-v11-classique")==0) {options.hd=true;options.v11Mode=2;}
            if (wcscmp(args[i],L"--t5c-native-view")==0) options.nativeView=true;
            if (wcscmp(args[i],L"--t5c-debug-overlay")==0) options.debugOverlay=true;
            if (wcscmp(args[i], L"--t5c-wgpu") == 0) {
                options.wgpu = true;
                options.explicitArgument = true;
            } else if (wcscmp(args[i], L"--t5c-wgpu-borderless") == 0) {
                options.wgpu = true;
                options.borderless = true;
                options.explicitArgument = true;
            }
        }
        LocalFree(args);
    }
    if (!options.explicitArgument) {
        options.borderless = options.wgpu && EnvEquals("T5C_WGPU_BORDERLESS", "1");
    }
    return options;
}

inline FILE* OpenRenderLog() {
    // Match the executable rather than the mutable process working directory.
    const wchar_t name[] = L"T5C-render.log";
    wchar_t path[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        wchar_t* slash = wcsrchr(path, L'\\');
        if (slash) {
            size_t prefix = static_cast<size_t>(slash + 1 - path);
            if (prefix + sizeof(name) / sizeof(name[0]) <= MAX_PATH) {
                memcpy(path + prefix, name, sizeof(name));
                FILE* log = _wfopen(path, L"a");
                if (log) return log;
            }
        }
    }
    // A read-only installation can still report selection in the user's TEMP.
    n = GetTempPathW(MAX_PATH, path);
    if (n > 0 && n < MAX_PATH && n + sizeof(name) / sizeof(name[0]) <= MAX_PATH) {
        memcpy(path + n, name, sizeof(name));
        return _wfopen(path, L"a");
    }
    return NULL;
}

inline void TraceRenderLaunch(const char* stage, const char* message) {
    FILE* log = OpenRenderLog();
    if (log) {
        fprintf(log, "%s [pid=%lu]: %s\n", stage, static_cast<unsigned long>(GetCurrentProcessId()), message);
        fclose(log);
    } else {
        OutputDebugStringA("T5C: cannot create T5C-render.log in game directory or TEMP");
    }
}

// WinMain calls this before any world renderer/pack initialization. Apply
// explicit selections inside the elevated process, so native consumers
// (including Rust) observe the same mode as the launcher.
inline void ApplyHdLaunchOptions(const LaunchOptions& options) {
    if(options.hd) SetEnvironmentVariableA("T5C_WORLD_HD","1");
    if(options.hdInventory) SetEnvironmentVariableA("T5C_WORLD_HD_INVENTORY","1");
    if(options.v10Diagnostics) SetEnvironmentVariableA("T5C_WORLD_HD_V10_DIAGNOSTICS","1");
    if(options.v11Mode) {
        SetEnvironmentVariableA("T5C_WORLD_HD_V11_CONTOURS",options.v11Mode==1?"1":"0");
        SetEnvironmentVariableA("T5C_WORLD_HD_V11_DIAGNOSTICS","1");
    }
}
inline void TraceStartupRenderer() {
    const LaunchOptions options = ReadLaunchOptions();
    ApplyHdLaunchOptions(options);

        const char* mode = options.borderless ? "wgpu borderless" : "wgpu windowed";
        char message[128] = {};
        sprintf_s(message, sizeof(message), "renderer diagnostic v4: %s (%s); native surfaces", mode,
            options.explicitArgument ? "explicit command line" : "default/environment");
        TraceRenderLaunch("startup", message);
        sprintf_s(message, sizeof(message), "mode=%s; source=%s; env_live=%d env_capture=%d",
            options.world.Name(), options.world.explicitArgument ? "explicit command line" : "default/environment",
            EnvEquals("T5C_WORLD_GPU_LIVE", "1") ? 1 : 0, EnvEquals("T5C_WORLD_CAPTURE", "1") ? 1 : 0);
        TraceRenderLaunch("world-launch", message);
        sprintf_s(message,sizeof(message),"hd=%u inventory=%u v10_diagnostics=%u v11=%s v11_diagnostics=%u",
            EnvEquals("T5C_WORLD_HD","1")?1u:0u,EnvEquals("T5C_WORLD_HD_INVENTORY","1")?1u:0u,
            EnvEquals("T5C_WORLD_HD_V10_DIAGNOSTICS","1")?1u:0u,
            EnvEquals("T5C_WORLD_HD_V11_CONTOURS","1")?"contours":"classique",
            EnvEquals("T5C_WORLD_HD_V11_DIAGNOSTICS","1")?1u:0u);
        TraceRenderLaunch("hd-launch",message);
}

inline void PreserveRendererOnRestart(std::string& params) {
    const LaunchOptions options = ReadLaunchOptions();
    if (!options.wgpu) return;
    const char* flag = options.borderless ? "--t5c-wgpu-borderless" : "--t5c-wgpu";
    // The historical restart path normally uses an empty parameter string.
    // Append renderer and world selection, preserving other parameters unchanged.
    if (params.find(flag) == std::string::npos) {
        if (!params.empty()) params += " ";
        params += flag;
    }
    options.world.AppendRestartFlag(params);
    if (options.nativeView && params.find("--t5c-native-view")==std::string::npos) params+=" --t5c-native-view";
    if (options.debugOverlay && params.find("--t5c-debug-overlay")==std::string::npos) params+=" --t5c-debug-overlay";
    if(options.hd && params.find("--t5c-hd ")==std::string::npos && 
        (params.size()<8 || params.substr(params.size()-8)!="--t5c-hd")) params+=" --t5c-hd";
    if(options.hdInventory && params.find("--t5c-hd-inventory")==std::string::npos) params+=" --t5c-hd-inventory";
    if(options.v10Diagnostics && params.find("--t5c-hd-v10-diagnostics")==std::string::npos) params+=" --t5c-hd-v10-diagnostics";
    if(options.v11Mode) {
        const char* mode=options.v11Mode==1?"--t5c-hd-v11-contours":"--t5c-hd-v11-classique";
        if(params.find(mode)==std::string::npos) {params+=" ";params+=mode;}
    }
}

}
}
#endif
