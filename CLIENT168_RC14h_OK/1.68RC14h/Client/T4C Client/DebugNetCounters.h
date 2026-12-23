#ifndef T5C_DEBUG_NET_COUNTERS_H
#define T5C_DEBUG_NET_COUNTERS_H
#include <windows.h>
#include <cstdint>

namespace t5c { namespace debug {
// Shared client-only UDP payload counters. Atomic 32-bit wrap is deliberate;
// a one-second sample uses unsigned modular subtraction (no packet contents).
struct NetCounters {
    volatile LONG enabled=0, received=0, sent=0;
};
inline NetCounters& Net() {static NetCounters counters;return counters;}
inline std::uint32_t ReadCounter(volatile LONG& counter) {
    return static_cast<std::uint32_t>(InterlockedCompareExchange(&counter,0,0));
}
inline void CountUdp(bool outgoing,int count) {
    auto& n=Net();
    if (count>0 && ReadCounter(n.enabled))
        InterlockedExchangeAdd(outgoing?&n.sent:&n.received,count);
}
}}
#endif
