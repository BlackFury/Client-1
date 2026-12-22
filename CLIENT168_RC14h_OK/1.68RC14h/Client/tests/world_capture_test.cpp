#include "WorldCaptureAbi.h"
#include <cassert>
#include <cstdio>
using namespace t5c::world_capture;
static Command Sprite(unsigned comp,unsigned tag) {
    Command c={};
    c.comp=comp;c.width=32;c.height=48;c.alpha=255;c.target=PreLight;
    c.geometryFlags=HasClip;c.clip[2]=640;c.clip[3]=480;c.nameTag=tag;
    return c;
}
int main() {
    assert(!t5c_world_capture_begin(0,480));
    auto* f=t5c_world_capture_begin(640,480);
    assert(f && t5c_world_capture_phase(f,Animated)==1);
    auto a=Sprite(1,1),b=Sprite(2,2);
    assert(t5c_world_capture_record(f,&a)==1);
    assert(t5c_world_capture_record(f,&b)==1);
    // Mutate the caller's command after submitting: Rust owns the old values.
    a.comp=9;
    assert(t5c_world_capture_phase(f,Objects)==1);
    b.fx=1;
    assert(t5c_world_capture_record(f,&b)==1);
    assert(t5c_world_capture_phase(f,Lighting)==1);
    assert(t5c_world_capture_phase(f,PostLight)==1);
    Summary s={};
    assert(t5c_world_capture_finish(f,1,&s)==1);
    assert(s.width==640 && s.height==480 && s.completed==1 && s.seen==3 && s.retained==3);
    assert(s.raw==1 && s.nck==2 && s.other==0 && s.basicRaw==1 && s.basicNck==1);
    assert(s.preLight==3 && s.mirrored==1 && s.special==1 && s.dropped==0);
    assert(s.phaseCounts[Animated]==2 && s.phaseCounts[Objects]==1 && s.phaseCounts[PostLight]==0);
    assert(s.badPhases==0 && s.digest!=0);
    auto* rev=t5c_world_capture_begin(640,480);
    assert(rev && t5c_world_capture_phase(rev,Animated)==1);
    a=Sprite(1,1);b=Sprite(2,2);
    assert(t5c_world_capture_record(rev,&b)==1 && t5c_world_capture_record(rev,&a)==1);
    assert(t5c_world_capture_phase(rev,Objects)==1);b.fx=1;
    assert(t5c_world_capture_record(rev,&b)==1);
    Summary r={};assert(t5c_world_capture_finish(rev,0,&r)==1);
    assert(r.completed==0 && r.seen==3 && r.digest!=s.digest);
    auto* cap=t5c_world_capture_begin(640,480);
    assert(cap);
    for(unsigned i=0;i<8192;++i) assert(t5c_world_capture_record(cap,&a)==1);
    assert(t5c_world_capture_record(cap,&a)==0);
    assert(t5c_world_capture_finish(cap,1,&s)==1);
    assert(s.retained==8192 && s.dropped==1 && s.seen==8193);
    assert(t5c_world_capture_record(nullptr,&a)==0);
    std::puts("World capture C++ -> Rust ABI: ordered value snapshots, phases, overflow and incomplete frames OK");
}
