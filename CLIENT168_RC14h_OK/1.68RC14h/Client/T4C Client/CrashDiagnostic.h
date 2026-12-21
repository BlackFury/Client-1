#ifndef T5C_CRASH_DIAGNOSTIC_H
#define T5C_CRASH_DIAGNOSTIC_H

#include <windows.h>
#include <cwchar>
#include <cstring>

namespace t5c { namespace diagnostics {

inline HANDLE& CrashFile() { static HANDLE handle=INVALID_HANDLE_VALUE; return handle; }
inline ULONG_PTR& ExeBase() { static ULONG_PTR base=0; return base; }

// No heap allocation, C stdio, symbols or client locks in the early
// exception marker. The pre-opened file is not truncated on restart.
struct CrashLine {
    char text[512] = {};
    DWORD n=0;
    void Literal(const char* s) {
        while (*s && n < sizeof(text)-1) text[n++]=*s++;
    }
    void Hex(ULONG_PTR v) {
        Literal("0x");
        const char digits[]="0123456789ABCDEF";
        for (int bit=static_cast<int>(sizeof(ULONG_PTR)*8)-4; bit>=0; bit-=4)
            if (n < sizeof(text)-1) text[n++]=digits[(v>>bit)&15];
    }
    void Write() {
        HANDLE f=CrashFile();
        if (f!=INVALID_HANDLE_VALUE) {
            DWORD written=0;
            WriteFile(f,text,n,&written,nullptr);
            FlushFileBuffers(f);
        }
    }
};

inline bool OpenCrashAt(wchar_t* path, size_t prefix) {
    const wchar_t name[]=L"T5C-crash.log";
    if (prefix+sizeof(name)/sizeof(wchar_t)>MAX_PATH) return false;
    memcpy(path+prefix,name,sizeof(name));
    CrashFile()=CreateFileW(path,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr);
    return CrashFile()!=INVALID_HANDLE_VALUE;
}
inline void InitCrashLog() {
    if (CrashFile()!=INVALID_HANDLE_VALUE) return;
    ExeBase()=reinterpret_cast<ULONG_PTR>(GetModuleHandleW(nullptr));
    wchar_t path[MAX_PATH]={};
    DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    if (n>0 && n<MAX_PATH) {
        wchar_t* slash=wcsrchr(path,L'\\');
        if (slash) OpenCrashAt(path,static_cast<size_t>(slash+1-path));
    }
    if (CrashFile()==INVALID_HANDLE_VALUE) {
        n=GetTempPathW(MAX_PATH,path);
        if (n>0 && n<MAX_PATH) OpenCrashAt(path,n);
    }
    CrashLine line;
    line.Literal("startup pid="); line.Hex(GetCurrentProcessId());
    line.Literal(" exe_base="); line.Hex(ExeBase()); line.Literal("\r\n"); line.Write();
}

inline void RecordUnhandledException(LPEXCEPTION_POINTERS lp) {
    if (!lp || !lp->ExceptionRecord) return;
    const EXCEPTION_RECORD& er=*lp->ExceptionRecord;
    const ULONG_PTR address=reinterpret_cast<ULONG_PTR>(er.ExceptionAddress);
    MEMORY_BASIC_INFORMATION memory={};
    const bool queried=VirtualQuery(er.ExceptionAddress,&memory,sizeof(memory))!=0;
    const ULONG_PTR base=queried ? reinterpret_cast<ULONG_PTR>(memory.AllocationBase) : 0;
    CrashLine line;
    line.Literal("unhandled pid="); line.Hex(GetCurrentProcessId());
    line.Literal(" tid="); line.Hex(GetCurrentThreadId());
    line.Literal(" exception="); line.Hex(er.ExceptionCode);
    line.Literal(" address="); line.Hex(address);
    line.Literal(" module_base="); line.Hex(base);
    line.Literal(" rva="); line.Hex(base && address>=base ? address-base : 0);
    line.Literal(" exe_base="); line.Hex(ExeBase());
    if (er.ExceptionCode==EXCEPTION_ACCESS_VIOLATION && er.NumberParameters>=2) {
        line.Literal(" operation="); line.Hex(er.ExceptionInformation[0]);
        line.Literal(" fault_address="); line.Hex(er.ExceptionInformation[1]);
    }
    line.Literal("\r\n"); line.Write();
}
} }
#endif
