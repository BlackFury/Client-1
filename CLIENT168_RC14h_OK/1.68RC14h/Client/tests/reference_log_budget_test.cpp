#include "ReferenceLogBudget.h"
#include <cassert>
#include <cstdio>
int main() {
    using namespace t5c::reference_log;
    WindowBudget<8> p;
    // Alternating colliding old hash-cache slots: neither may evict the other.
    for(unsigned i=0;i<10000;++i) {
        const auto key=(i%2)?129u:1u;
        assert(p.Accept(i/100,key)==(i<2));
    }
    for(unsigned i=0;i<6;++i) assert(p.Accept(100,300+i));
    assert(!p.Accept(100,999));
    assert(!p.Accept(4999,1));
    assert(p.Accept(5000,1));
    assert(!p.Accept(5000,1));
    assert(p.Accept(5001,129));
    assert(p.Accept(0,1)); // defensive tick rollback
    UniqueBudget<32> b;
    for(unsigned i=0;i<32;++i) assert(b.Accept(i));
    for(unsigned i=0;i<1000;++i) assert(!b.Accept(i%32));
    assert(!b.Accept(400));
    b.Reset();assert(b.Accept(400));
    std::puts("Reference diagnostic: no collision spam, bounded samples, reset and once-per-session PASS");
}
