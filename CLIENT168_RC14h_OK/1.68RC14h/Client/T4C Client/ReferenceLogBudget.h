#ifndef T5C_REFERENCE_LOG_BUDGET_H
#define T5C_REFERENCE_LOG_BUDGET_H
#include <array>
#include <cstddef>
#include <cstdint>

namespace t5c { namespace reference_log {
// Bounded unique samples. Unlike a direct-mapped hash cache, alternating
// colliding geometries cannot evict each other and flood the log.
template<std::size_t Limit> class UniqueBudget {
public:
    bool Accept(std::uint32_t key) {
        for(std::size_t i=0;i<count_;++i) if(keys_[i]==key) return false;
        if(count_==Limit) return false;
        keys_[count_++]=key;return true;
    }
    void Reset() {count_=0;}
private:
    std::array<std::uint32_t,Limit> keys_{};
    std::size_t count_=0;
};

template<std::size_t Limit> class WindowBudget {
public:
    bool Accept(std::uint64_t now,std::uint32_t key) {
        if(!started_ || now<start_ || now-start_>=5000) {
            start_=now;started_=true;keys_.Reset();
        }
        return keys_.Accept(key);
    }
private:
    bool started_=false;
    std::uint64_t start_=0;
    UniqueBudget<Limit> keys_;
};

inline std::uint32_t Mix(std::uint32_t hash,std::uint32_t value) {
    return (hash^value)*16777619u;
}
inline std::uint32_t Text(std::uint32_t hash,const char* s) {
    while(*s) hash=Mix(hash,static_cast<unsigned char>(*s++));
    return hash;
}
}}
#endif
