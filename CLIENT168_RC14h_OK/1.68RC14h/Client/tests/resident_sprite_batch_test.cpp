#include "ResidentSpriteBatch.h"
#include <cassert>
#include <cstdio>

int main() {
    using t5c::render::ResidentSpriteBatch;
    ResidentSpriteBatch batch;
    batch.Reset(4,2);
    // Red, opaque black, transparent, green. Later sprite overwrites red
    // with blue; an unobserved writer overwrites green with white.
    const unsigned char a[]={255,0,0,255,0,0,0,255,0,0,0,0,0,255,0,255};
    const unsigned char b[]={0,0,255,255,255,255,255,0};
    assert(batch.BeginAttempt() && batch.Append(a,sizeof(a),0,0,4,1,false));
    assert(batch.BeginAttempt() && batch.Append(b,sizeof(b),0,0,2,1,true));
    assert(!batch.Append(a,sizeof(a),1,0,4,1,false));
    std::vector<unsigned char> source={31,0,0,0,0,0xf8,255,255, 1,0,2,0,3,0,4,0};
    assert(batch.Prepare(source,4,2));
    assert(batch.owned==2 && batch.conflicts==1 && batch.overlaps==1);
    assert(batch.owners==(std::vector<unsigned char>{2,1,0,0,0,0,0,0}));
    assert(source==(std::vector<unsigned char>{0,0,0,0,0,0xf8,255,255,1,0,2,0,3,0,4,0}));
    assert(batch.draws[1].offsetWords==4 && batch.normal==1 && batch.mirror==1);
    assert(!batch.BeginAttempt() && !batch.Append(b,sizeof(b),0,0,2,1,true));
    batch.Reset(4,2);
    assert(batch.draws.empty() && batch.pixels.empty() && batch.owners.empty() && !batch.owned);
    assert(!batch.Prepare(source,4,2));
    std::puts("Resident NCK ownership, overlap, transparent/opaque black, unknown writer and reset PASS");
}
