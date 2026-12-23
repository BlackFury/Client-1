#ifndef T5C_DEBUG_TELEMETRY_MATH_H
#define T5C_DEBUG_TELEMETRY_MATH_H
#include <cstdint>
#include <algorithm>
namespace t5c { namespace debug {
inline double PerSecond(std::uint32_t now,std::uint32_t before,std::uint64_t elapsedMs) {
    return elapsedMs ? static_cast<double>(static_cast<std::uint32_t>(now-before))*1000.0/elapsedMs : 0.0;
}
inline double ProcessCpu(std::uint64_t now,std::uint64_t before,std::uint64_t elapsedMs,unsigned logicalCpus) {
    if (!elapsedMs || !logicalCpus || now<before) return -1.0;
    const double percent=static_cast<double>(now-before)/(100.0*elapsedMs*logicalCpus);
    return percent>100.0?100.0:percent;
}
}}
#endif
