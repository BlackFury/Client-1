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
    assert(batch.owners==(std::vector<unsigned char>{2,1,0,255,0,0,0,0}));
    assert(source==(std::vector<unsigned char>{0,0,0,0,0,0xf8,255,255,1,0,2,0,3,0,4,0}));
    assert(batch.draws[1].offsetWords==4 && batch.normal==1 && batch.mirror==1);
    assert(!batch.BeginAttempt() && !batch.Append(b,sizeof(b),0,0,2,1,true));
    batch.Reset(4,2);
    assert(batch.draws.empty() && batch.pixels.empty() && batch.owners.empty() && !batch.owned);
    assert(!batch.Prepare(source,4,2));
    std::puts("Resident NCK ownership, overlap, transparent/opaque black, unknown writer and reset PASS");

    // Interleaving RAW/NCK/RAW is treated as one ordered stream. RAW is kept
    // packed, including odd widths, with independent keyed ranges per draw.
    batch.Reset(6,2);
    const unsigned char rawA[]={0,0xf8,0xe0,7,31,0,0,0,0x34,0x12};
    const unsigned char nck[]={255,255,255,255,0,0,0,255,0,0,0,0};
    const unsigned char rawB[]={31,0,0xef,0x7b,255,255};
    assert(batch.BeginRawAttempt() && batch.AppendRaw(rawA,sizeof(rawA),0,0,5,1,true,0x07e0,0x07e1));
    assert(batch.BeginAttempt() && batch.Append(nck,sizeof(nck),1,0,3,1,false));
    assert(batch.BeginRawAttempt() && batch.AppendRaw(rawB,sizeof(rawB),2,0,3,1,true,31,32));
    assert(!batch.AppendRaw(rawB,sizeof(rawB),2,0,3,1,true,32,31));
    assert(batch.draws[0].format==ResidentSpriteBatch::Raw && batch.draws[1].offsetWords==3 &&
        batch.draws[2].offsetWords==6 && batch.pixels.size()==32 && batch.pixels[10]==0 && batch.pixels[11]==0);
    std::vector<unsigned char> mixed={0,0xf8,255,255,0,0,0xef,0x7b,0x21,0x43,6,0,
        7,0,8,0,9,0,10,0,11,0,12,0};
    assert(batch.Prepare(mixed,6,2));
    assert(batch.owned==4 && batch.nckOwned==2 && batch.rawOwned==2 && batch.conflicts==1 && batch.overlaps==3);
    assert(batch.owners==(std::vector<unsigned char>{1,2,2,3,255,0,0,0,0,0,0,0}));
    assert(mixed==(std::vector<unsigned char>{0,0,0,0,0,0,0,0,0x21,0x43,6,0,7,0,8,0,9,0,10,0,11,0,12,0}));
    // RAW may not exhaust the NCK quota. Keyless black is a real write.
    batch.Reset(2,2);
    const unsigned char black[]={0,0};
    for (unsigned i=0;i<ResidentSpriteBatch::MaxPerKind;++i)
        assert(batch.BeginRawAttempt() && batch.AppendRaw(black,2,0,0,1,1,false,0,0));
    assert(!batch.BeginRawAttempt());
    assert(batch.BeginAttempt() && batch.Append(nck,8,0,0,2,1,false));
    batch.Reset(2,2);
    assert(batch.BeginRawAttempt() && batch.AppendRaw(black,2,0,0,1,1,false,0,0));
    std::vector<unsigned char> zero(8,0);
    assert(batch.Prepare(zero,2,2) && batch.rawOwned==1 && batch.owners[0]==1);
    std::puts("Resident RAW/NCK mixed order, packed odd widths, color-key range, conflicts, independent budgets and black PASS");
}
