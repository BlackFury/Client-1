#ifndef T5C_DEBUG_OVERLAY_H
#define T5C_DEBUG_OVERLAY_H

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <process.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cmath>
#include <memory>
#include <vector>
#include <array>
#include "DebugNetCounters.h"
#include "DebugTelemetryMath.h"
#include "RenderLaunch.h"

namespace t5c { namespace debug {

// Windows GPU Engine is a process-scoped performance counter. Report the
// busiest of this PID's engines, not the sum of overlapping engine times.
// All potentially slow PDH operations run outside the render thread.
class GpuSampler {
    using OpenFn=PDH_STATUS (WINAPI*)(LPCWSTR,DWORD_PTR,PDH_HQUERY*);
    using AddFn=PDH_STATUS (WINAPI*)(PDH_HQUERY,LPCWSTR,DWORD_PTR,PDH_HCOUNTER*);
    using CollectFn=PDH_STATUS (WINAPI*)(PDH_HQUERY);
    using ArrayFn=PDH_STATUS (WINAPI*)(PDH_HCOUNTER,DWORD,LPDWORD,LPDWORD,PDH_FMT_COUNTERVALUE_ITEM_W*);
    using CloseFn=PDH_STATUS (WINAPI*)(PDH_HQUERY);
    HMODULE module_=nullptr;
    PDH_HQUERY query_=nullptr;
    PDH_HCOUNTER counter_=nullptr;
    CollectFn collect_=nullptr;
    ArrayFn array_=nullptr;
    CloseFn close_=nullptr;
    wchar_t prefix_[40]={};
    std::vector<PDH_FMT_COUNTERVALUE_ITEM_W> data_;
public:
    GpuSampler() {
        wchar_t path[MAX_PATH]={};
        const UINT n=GetSystemDirectoryW(path,MAX_PATH);
        if (!n || n>=MAX_PATH || wcscat_s(path,L"\\pdh.dll")) return;
        module_=LoadLibraryW(path);
        if (!module_) return;
        auto open=reinterpret_cast<OpenFn>(GetProcAddress(module_,"PdhOpenQueryW"));
        auto add=reinterpret_cast<AddFn>(GetProcAddress(module_,"PdhAddEnglishCounterW"));
        collect_=reinterpret_cast<CollectFn>(GetProcAddress(module_,"PdhCollectQueryData"));
        array_=reinterpret_cast<ArrayFn>(GetProcAddress(module_,"PdhGetFormattedCounterArrayW"));
        close_=reinterpret_cast<CloseFn>(GetProcAddress(module_,"PdhCloseQuery"));
        if (!open || !add || !collect_ || !array_ || !close_) return;
        if (open(nullptr,0,&query_)!=ERROR_SUCCESS) return;
        swprintf_s(prefix_,L"pid_%lu_",static_cast<unsigned long>(GetCurrentProcessId()));
        wchar_t counterPath[160]={};
        swprintf_s(counterPath,L"\\GPU Engine(%ls*)\\Utilization Percentage",prefix_);
        if (add(query_,counterPath,0,&counter_)!=ERROR_SUCCESS) return;
        collect_(query_); // first rate sample only primes the counter
    }
    ~GpuSampler() {
        if (query_ && close_) close_(query_);
        if (module_) FreeLibrary(module_);
    }
    GpuSampler(const GpuSampler&)=delete;
    GpuSampler& operator=(const GpuSampler&)=delete;
    double Sample() {
        if (!counter_ || collect_(query_)!=ERROR_SUCCESS) return -1.0;
        DWORD bytes=0,count=0;
        if (array_(counter_,PDH_FMT_DOUBLE,&bytes,&count,nullptr)!=PDH_MORE_DATA ||
            !bytes || bytes>1024*1024) return -1.0;
        data_.resize((bytes+sizeof(PDH_FMT_COUNTERVALUE_ITEM_W)-1)/sizeof(PDH_FMT_COUNTERVALUE_ITEM_W));
        if (array_(counter_,PDH_FMT_DOUBLE,&bytes,&count,data_.data())!=ERROR_SUCCESS || count>data_.size()) return -1.0;
        double maxValue=-1.0;
        for (DWORD i=0;i<count;++i) {
            const auto& item=data_[i];
            if (!item.szName || wcsncmp(item.szName,prefix_,wcslen(prefix_))) continue;
            const auto& value=item.FmtValue;
            if (value.CStatus!=PDH_CSTATUS_VALID_DATA && value.CStatus!=PDH_CSTATUS_NEW_DATA) continue;
            if (!std::isfinite(value.doubleValue) || value.doubleValue<0) continue;
            if (value.doubleValue>maxValue) maxValue=value.doubleValue;
        }
        return maxValue>100.0?100.0:maxValue;
    }
};

inline bool CpuTicks(std::uint64_t& ticks) {
    FILETIME created={},exit={},kernel={},user={};
    if (!GetProcessTimes(GetCurrentProcess(),&created,&exit,&kernel,&user)) return false;
    const auto to64=[](FILETIME f)->std::uint64_t {
        return (static_cast<std::uint64_t>(f.dwHighDateTime)<<32)|f.dwLowDateTime;
    };
    ticks=to64(kernel)+to64(user);return true;
}
inline bool WorkingMiB(double& mib) {
    PROCESS_MEMORY_COUNTERS_EX memory={};memory.cb=sizeof(memory);
    using Fn=BOOL (WINAPI*)(HANDLE,PPROCESS_MEMORY_COUNTERS,DWORD);
    HMODULE kernel=GetModuleHandleW(L"kernel32.dll");
    auto f=kernel?reinterpret_cast<Fn>(GetProcAddress(kernel,"K32GetProcessMemoryInfo")):nullptr;
    if (!f || !f(GetCurrentProcess(),reinterpret_cast<PPROCESS_MEMORY_COUNTERS>(&memory),sizeof(memory))) return false;
    mib=static_cast<double>(memory.WorkingSetSize)/(1024.0*1024);return true;
}

// The worker creates a tiny, cached RGBA image at 1 Hz. The renderer never
// calls PDH/GDI or waits on it. It uploads only a changed complete snapshot.
inline volatile LONG& WorldTicks() {static volatile LONG ticks=0;return ticks;}
inline void CountWorldTick() {InterlockedIncrement(&WorldTicks());}
inline volatile LONG& ExtraPresents() {static volatile LONG frames=0;return frames;}
inline void CountExtraPresent() {InterlockedIncrement(&ExtraPresents());}

class Overlay {
public:
    enum : unsigned { Width=288,Height=106 };
private:
    using Pixels=std::array<unsigned char,Width*Height*4>;
    struct State {
        HANDLE stop=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        CRITICAL_SECTION mutex;
        volatile LONG presented=0;
        Pixels pixels={};
        unsigned generation=0;
        State() {InitializeCriticalSection(&mutex);}
        ~State() {DeleteCriticalSection(&mutex);if(stop)CloseHandle(stop);}
    };
    std::shared_ptr<State> state_;
    HANDLE worker_=nullptr;
    unsigned lastGeneration_=0,lastW_=0,lastH_=0;

    static bool Raster(Pixels& output,const char lines[6][80]) {
        HDC dc=CreateCompatibleDC(nullptr);
        if (!dc) return false;
        BITMAPINFO info={};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=Width;
        info.bmiHeader.biHeight=-static_cast<LONG>(Height);
        info.bmiHeader.biPlanes=1;
        info.bmiHeader.biBitCount=32;
        info.bmiHeader.biCompression=BI_RGB;
        void* bits=nullptr;
        HBITMAP dib=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        HFONT font=CreateFontA(-14,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,ANSI_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,NONANTIALIASED_QUALITY,FIXED_PITCH|FF_MODERN,"Consolas");
        bool ok=false;
        if (dib && bits && font) {
            HGDIOBJ oldBitmap=SelectObject(dc,dib),oldFont=SelectObject(dc,font);
            if (oldBitmap && oldBitmap!=HGDI_ERROR && oldFont && oldFont!=HGDI_ERROR) {
                auto* pixels=static_cast<unsigned char*>(bits);
                for (size_t i=0;i<output.size();i+=4) {pixels[i]=20;pixels[i+1]=15;pixels[i+2]=12;pixels[i+3]=0;}
                SetBkMode(dc,TRANSPARENT);
                ok=true;
                for (unsigned i=0;i<6;++i) {
                    SetTextColor(dc,i==0?RGB(105,225,172):RGB(240,240,240));
                    if (!TextOutA(dc,8,5+static_cast<int>(i)*16,lines[i],static_cast<int>(strlen(lines[i])))) ok=false;
                }
                GdiFlush();
                if (ok) for (size_t i=0;i<output.size();i+=4) {
                    const bool bg=pixels[i]==20 && pixels[i+1]==15 && pixels[i+2]==12;
                    output[i]=pixels[i+2];output[i+1]=pixels[i+1];output[i+2]=pixels[i];
                    output[i+3]=bg?205:255;
                }
            }
            if (oldFont && oldFont!=HGDI_ERROR) SelectObject(dc,oldFont);
            if (oldBitmap && oldBitmap!=HGDI_ERROR) SelectObject(dc,oldBitmap);
        }
        // Destroy the DC before deleting objects even on an incomplete select.
        DeleteDC(dc);
        if (font) DeleteObject(font);
        if (dib) DeleteObject(dib);
        return ok;
    }

    static unsigned __stdcall Worker(void* argument) {
        std::unique_ptr<std::shared_ptr<State>> passed(static_cast<std::shared_ptr<State>*>(argument));
        auto state=*passed;
        passed.reset();
        try {
            GpuSampler gpu;
            SYSTEM_INFO system={};GetSystemInfo(&system);
            unsigned cpus=system.dwNumberOfProcessors;
            using ProcessorCountFn=DWORD (WINAPI*)(WORD);
            HMODULE kernel=GetModuleHandleW(L"kernel32.dll");
            auto allCpus=kernel?reinterpret_cast<ProcessorCountFn>(GetProcAddress(kernel,"GetActiveProcessorCount")):nullptr;
            if (allCpus) {const DWORD count=allCpus(0xffff);if(count) cpus=count;}
            std::uint64_t oldCpu=0;bool oldOk=CpuTicks(oldCpu);
            auto& net=Net();
            std::uint32_t oldFrames=ReadCounter(state->presented),oldRx=ReadCounter(net.received),oldTx=ReadCounter(net.sent);
            auto oldWorld=ReadCounter(WorldTicks()),oldExtra=ReadCounter(ExtraPresents());
            auto oldTime=GetTickCount64();
            Pixels bitmap={};
            unsigned samples=0;
            while (WaitForSingleObject(state->stop,1000)==WAIT_TIMEOUT) {
                const auto now=GetTickCount64(),elapsed=now-oldTime;
                if (!elapsed) continue;
                auto frames=ReadCounter(state->presented),rx=ReadCounter(net.received),tx=ReadCounter(net.sent);
                const double fps=PerSecond(frames,oldFrames,elapsed);
                auto world=ReadCounter(WorldTicks()),extra=ReadCounter(ExtraPresents());
                const double worldHz=PerSecond(world,oldWorld,elapsed),refreshHz=PerSecond(extra,oldExtra,elapsed);
                oldWorld=world;oldExtra=extra;
                const double down=PerSecond(rx,oldRx,elapsed)/1024.0,up=PerSecond(tx,oldTx,elapsed)/1024.0;
                std::uint64_t cpu=0;const bool cpuOk=CpuTicks(cpu);
                const double cpuPct=cpuOk&&oldOk?ProcessCpu(cpu,oldCpu,elapsed,cpus):-1.0;
                double ram=0;const bool ramOk=WorkingMiB(ram);
                const double gpuPct=gpu.Sample();
                if (WaitForSingleObject(state->stop,0)!=WAIT_TIMEOUT) break;
                oldTime=now;oldFrames=frames;oldRx=rx;oldTx=tx;oldCpu=cpu;oldOk=cpuOk;
                char lines[6][80]={};
                strcpy_s(lines[0],"T5C DEBUG");
                if (fps>0) sprintf_s(lines[1],"FPS %5.1f | World %5.1f Hz",fps,worldHz);
                else strcpy_s(lines[1],"FPS   0.0   |       - ms");
                char cpuText[20]={},ramText[20]={};
                if(cpuPct>=0) sprintf_s(cpuText,"%.1f%%",cpuPct);else strcpy_s(cpuText,"N/A");
                if(ramOk) sprintf_s(ramText,"%.0f MiB",ram);else strcpy_s(ramText,"N/A");
                sprintf_s(lines[2],"CPU %s   |   RAM %s",cpuText,ramText);
                if(gpuPct>=0) sprintf_s(lines[3],"GPU %5.1f%% (max engine)",gpuPct);
                else strcpy_s(lines[3],"GPU N/A (Windows counter)");
                sprintf_s(lines[4],"UDP RX %8.2f KiB/s",down);
                sprintf_s(lines[5],"UDP TX %8.2f KiB/s",up);
                if (Raster(bitmap,lines)) {
                    EnterCriticalSection(&state->mutex);
                    state->pixels=bitmap;++state->generation;
                    LeaveCriticalSection(&state->mutex);
                }
                // Sparse telemetry for comparison with in-game reports.
                if (++samples==1 || samples%30==0) {
                    char msg[320]={};
                    sprintf_s(msg,"fps=%.1f interval_ms=%.2f world_hz=%.1f refresh_hz=%.1f cpu_pct=%.2f gpu_engine_max_pct=%.2f working_mib=%.2f udp_rx_kib_s=%.3f udp_tx_kib_s=%.3f",
                        fps,fps>0?1000.0/fps:0.0,worldHz,refreshHz,cpuPct,gpuPct,ramOk?ram:-1.0,down,up);
                    t5c::render::TraceRenderLaunch("debug-overlay",msg);
                }
            }
        } catch (...) {
            t5c::render::TraceRenderLaunch("debug-overlay","sampler stopped; gameplay unaffected");
        }
        return 0;
    }
public:
    ~Overlay() {Stop();}
    bool Start() {
        if (state_) return true;
        try {
            auto state=std::make_shared<State>();
            if (!state->stop) return false;
            auto passed=std::make_unique<std::shared_ptr<State>>(state);
            // Publish ownership before the new worker can read the pointer.
            auto* argument=passed.release();
            const auto thread=_beginthreadex(nullptr,0,&Worker,argument,0,nullptr);
            if (!thread) {delete argument;return false;}
            worker_=reinterpret_cast<HANDLE>(thread); // worker owns its state
            state_=state;
            lastGeneration_=lastW_=lastH_=0;
            InterlockedExchange(&Net().enabled,1);
            return true;
        } catch (...) {return false;}
    }
    void Stop() {
        if (!state_) return;
        InterlockedExchange(&Net().enabled,0);
        SetEvent(state_->stop);
        // Normal exit lets the worker release PDH promptly. A slow Windows
        // counter cannot hold up shutdown: the detached worker owns its state.
        if (worker_) {WaitForSingleObject(worker_,100);CloseHandle(worker_);worker_=nullptr;}
        state_.reset();
        lastGeneration_=lastW_=lastH_=0;
    }
    bool Active() const {return static_cast<bool>(state_);}
    void Presented(std::uint32_t count) {
        if (state_) InterlockedExchange(&state_->presented,static_cast<LONG>(count));
    }
    template<class Upload> bool Update(unsigned w,unsigned h,Upload upload) {
        if (!state_ || !TryEnterCriticalSection(&state_->mutex)) return true;
        const auto generation=state_->generation;
        bool ok=true;
        if (generation && (generation!=lastGeneration_ || w!=lastW_ || h!=lastH_)) {
            ok=upload(state_->pixels.data(),state_->pixels.size(),Width,Height);
            if(ok) {lastGeneration_=generation;lastW_=w;lastH_=h;}
        }
        LeaveCriticalSection(&state_->mutex);
        return ok;
    }
};
}}
#endif
