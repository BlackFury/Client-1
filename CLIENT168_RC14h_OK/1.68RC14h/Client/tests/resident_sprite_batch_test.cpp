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
    assert(batch.owners==(std::vector<std::uint16_t>{2,1,0,65535,0,0,0,0}));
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
    assert(batch.owners==(std::vector<std::uint16_t>{1,2,2,3,65535,0,0,0,0,0,0,0}));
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

    // Full shadow coverage includes both the black legacy write and the gap.
    // Later shadow over earlier shadow recovers the first real underlay;
    // an opaque sprite and a changed CPU pixel take precedence.
    batch.Reset(6,2);
    const unsigned char oldShadow[]={0,0xf8,0,129, 0xe0,7,0,128, 31,0,0,129, 0xff,0xff,0,128};
    const unsigned char newShadow[]={0,0,0,128, 0xe0,7,0,129};
    const unsigned char blue[]={0,0,255,255};
    assert(batch.BeginAttempt() && batch.Append(oldShadow,sizeof(oldShadow),0,0,4,1,false));
    assert(batch.BeginAttempt() && batch.Append(newShadow,sizeof(newShadow),0,0,2,1,false));
    assert(batch.BeginAttempt() && batch.Append(blue,sizeof(blue),2,0,1,1,false));
    std::vector<unsigned char> shadowSource={0,0,0,0,31,0,0x21,0x43,0x34,0x12,6,0,
        7,0,8,0,9,0,10,0,11,0,12,0};
    assert(batch.Prepare(shadowSource,6,2));
    assert(batch.shadowOwned==2 && batch.owned==3 && batch.conflicts==1 && batch.overlaps==3);
    assert(batch.owners==(std::vector<std::uint16_t>{2,2,3,65535,0,0,0,0,0,0,0,0}));
    assert(batch.pixels[16]==0 && batch.pixels[17]==0xf8 && batch.pixels[19]==128);
    assert(batch.pixels[20]==0xe0 && batch.pixels[21]==7 && batch.pixels[23]==129);
    assert(shadowSource[6]==0x21 && shadowSource[7]==0x43);

    // An intervening black opaque sprite must not reveal an older shadow's
    // background when a later shadow overlaps it.
    batch.Reset(2,2);
    const unsigned char dark[]={0,0,0,255};
    const unsigned char latest[]={0,0,0,129};
    assert(batch.Append(oldShadow,4,0,0,1,1,false));
    assert(batch.Append(dark,4,0,0,1,1,false));
    assert(batch.Append(latest,4,0,0,1,1,false));
    std::vector<unsigned char> blackSource(8,0);
    assert(batch.Prepare(blackSource,2,2));
    assert(batch.owners[0]==3 && batch.shadowOwned==1 && batch.pixels[8]==0 && batch.pixels[9]==0 && batch.pixels[10]==1);
    std::puts("Resident alpha shadows: coverage, union, opaque occlusion and CPU conflict PASS");

    // Actor metadata is parallel to successfully appended records, not
    // attempts, and resets with new draw indices after a frame reset.
    batch.Reset(4,2);
    assert(batch.Append(blue,sizeof(blue),0,0,1,1,false,{123,4}));
    batch.SetLastAsset("example",4,3,2,1,true);
    assert(batch.drawAssets[0].name=="example" && batch.drawAssets[0].cropX==2 && batch.drawAssets[0].mirror==1);
    assert(!batch.Append(blue,sizeof(blue),4,0,1,1,false,{999,9}));
    assert(batch.AppendRaw(black,2,1,0,1,1,false,0,0,{456,7}));
    assert(batch.drawActors[0].id==123 && batch.drawActors[0].kind==4);
    assert(batch.drawActors[1].id==456 && batch.drawActors[1].kind==7);
    batch.Reset(2,2);
    assert(batch.Append(blue,sizeof(blue),0,0,1,1,false));
    assert(batch.drawActors[0].id==0 && batch.drawActors[0].kind==0);
    assert(batch.drawAssets[0].name.empty());
    batch.SetLastAsset("bad",2,2,2,0,false);assert(batch.drawAssets[0].name.empty());
    std::puts("Resident parallel actor keys: RAW/NCK order, rejected draw, reset PASS");
    // Actual before-draw samples must agree with the captured backdrop.
    // Earlier opaque overlap invalidates the independent layer without
    // changing the legacy selected draw or its ordered reconstruction.
    batch.Reset(6,2);
    batch.backdrop.assign(6*2*2,0x21);batch.MarkBackdrop();
    const unsigned char before[]={0x21,0x21, 0x21,0x21, 0x12,0x34};
    const unsigned char rawLayer[]={0x1f,0, 0x1f,0, 0x1f,0};
    const unsigned char shadowLayer[]={0x21,0x21,0,129, 0x21,0x21,0,128};
    assert(batch.AppendRaw(rawLayer,6,0,0,3,1,false,0,0,{1,1},before,6));
    assert(batch.Append(shadowLayer,8,3,0,2,1,false,{2,1}));
    auto layerSource=batch.backdrop;
    for(unsigned x=0;x<3;++x) {layerSource[x*2]=0x1f;layerSource[x*2+1]=0;}
    layerSource[6]=layerSource[7]=0; // painted shadow, gap at x4 stays backdrop
    assert(batch.Prepare(layerSource,6,2));
    assert(batch.layerActors==2 && batch.layerShadows==2 && batch.owned==5);
    assert(batch.owners[0]==16385 && batch.owners[1]==16385 && batch.owners[2]==1);
    assert(batch.owners[3]==16386 && batch.owners[4]==16386 && batch.owners[5]==16384);
    assert(layerSource[0]==0x21 && layerSource[1]==0x21 && layerSource[4]==0 && layerSource[5]==0);
    batch.Reset(4,2);batch.backdrop.assign(16,0x21);batch.MarkBackdrop();
    const unsigned char same[]={0x21,0x21};
    assert(batch.AppendRaw(same,2,0,0,1,1,false,0,0,{3,1},same,2));
    assert(batch.AppendRaw(black,2,0,0,1,1,false,0,0,{4,1},same,2));
    auto overlapped=batch.backdrop;overlapped[0]=overlapped[1]=0;
    assert(batch.Prepare(overlapped,4,2));
    assert(batch.owners[0]==2 && batch.layerActors==0 && batch.owned==1);
    assert(batch.owners[1]==16384);
    std::puts("Scene layers: exact actor/shadow underlay, bare backdrop, unknown color and overlap fallback PASS");

    // Separate common shadow texture does not alter the legacy reference.
    t5c::render::CommonShadowLayer shadow;
    assert(shadow.Begin(4,2));
    shadow.Record(0,0,0xffff,0x7bef,128,false);
    shadow.Record(0,0,0x7bef,0,160,false);
    shadow.Record(1,0,0xffff,0x7bef,128,false);
    shadow.Record(2,0,0xffff,0,128,false);
    shadow.Occlude(2,0,1,1); // real opaque black, despite same RGB565
    shadow.Record(3,0,0xffff,0x7bef,128,false);
    std::vector<unsigned char> original={0,0,0xef,0x7b,0,0,0xff,0xff,0,0,0,0,0,0,0,0};
    auto unchanged=original;
    shadow.Finish(original,4,2);
    assert(original==unchanged && shadow.visible==2 && shadow.conflicts==1);
    assert(shadow.packed[0]==255 && shadow.packed[1]==255 && shadow.packed[2]==160);
    assert(shadow.packed[6]==128 && shadow.packed[10]==0 && shadow.packed[14]==0);
    assert(t5c::render::CommonShadowLayer::SoftOpacity(0xffff,0x7bef,0,160)==160);
    shadow.Reset();assert(!shadow.Active()&&shadow.packed.empty()&&shadow.View().cells==nullptr);
    // Retained allocation must not retain previous-frame shadow pixels.
    assert(shadow.Begin(4,2));
    shadow.Finish(original,4,2);
    assert(shadow.visible==0&&shadow.packed.empty());
    // Direct Rust writes use the same cell ABI, including a partial final group.
    assert(shadow.Begin(9,1));
    auto direct=shadow.View();
    direct.cells[8].base=0xabcd;direct.cells[8].expected=0x1234;
    direct.cells[8].opacity=128;direct.cells[8].staticOpacity=64;direct.cells[8].pad[0]=1;
    std::vector<unsigned char> sparseShadow(18,0);sparseShadow[16]=0x34;sparseShadow[17]=0x12;
    shadow.Finish(sparseShadow,9,1);
    assert(shadow.visible==1&&shadow.nckPixels==1&&shadow.packed[32]==0xcd&&shadow.packed[33]==0xab&&shadow.packed[34]==128);
    assert(shadow.Begin(9,1));shadow.Finish(sparseShadow,9,1);
    assert(shadow.visible==0&&shadow.packed.empty());
    std::puts("Common shadow layer: maximum opacity, original base, opaque black, conflict and reset PASS");

    // Actual producer/worker handoff: the dense 1920x1024 scratch
    // stays at the producer address, and immutable snapshots can finish
    // after the next frame has begun without stale coverage or a race.
    {
        using t5c::render::CommonShadowLayer;
        constexpr unsigned w=1920,h=1024;
        CommonShadowLayer producer,packet;
        assert(producer.Begin(w,h));
        const auto start=producer.ViewRect(31,31,34,34);
        auto* const allocation=start.cells;
        const unsigned a=32*w+32,b=33*w+33;
        start.cells[a].base=0xabcd;start.cells[a].expected=0x1234;start.cells[a].opacity=128;
        producer.Record(33,33,0xffff,0x7bef,160,false);
        producer.Seal();
        std::swap(producer,packet);packet.ReturnScratchTo(producer);
        assert(producer.Begin(w,h));
        const auto next=producer.ViewRect(1000,700,1001,701);
        assert(next.cells==allocation && !next.cells[a].opacity && !next.cells[b].opacity);
        producer.Record(1000,700,0xffff,0x7bef,128,true);
        std::vector<unsigned char> original(static_cast<size_t>(w)*h*2,0);
        original[a*2]=0x34;original[a*2+1]=0x12;original[b*2]=0xef;original[b*2+1]=0x7b;
        packet.Finish(original,w,h);
        assert(packet.visible==2 && packet.packed[a*4+2]==128 && packet.packed[b*4+2]==160);
        const unsigned c=700*w+1000;
        assert(packet.packed[c*4+2]==0);
        producer.Seal();std::swap(producer,packet);packet.ReturnScratchTo(producer);
        assert(producer.Begin(w,h));
        assert(producer.ViewRect(1000,700,1001,701).cells==allocation);
        assert(!producer.Intersects(1000,700,1,1));
        original[c*2]=0xef;original[c*2+1]=0x7b;
        packet.Finish(original,w,h);
        assert(packet.visible==1 && packet.packed[c*4+2]==128 && packet.packed[a*4+2]==0);
        // Same pixel count with different geometry must not reuse old tiles.
        assert(producer.Begin(1024,1920));
        assert(!producer.Intersects(32,32,1,1));
        producer.Record(1023,1919,0xffff,0x7bef,128,false);
        producer.Seal();
        original.assign(static_cast<size_t>(w)*h*2,0);
        original[original.size()-2]=0xef;original[original.size()-1]=0x7b;
        producer.Finish(original,1024,1920);
        assert(producer.visible==1 && producer.packed[producer.packed.size()-2]==128);
    }
    // A preserved backdrop buffer cannot certify an uncaptured frame.
    batch.Reset(4,2);
    batch.backdrop.assign(16,0x21);batch.MarkBackdrop();assert(batch.BackdropReady());
    batch.Reset(4,2);assert(batch.backdrop.size()==16 && !batch.BackdropReady());
    std::puts("Sparse shadow snapshot: stable producer scratch, independent in-flight data, resize, empty/dirty tiles and backdrop generation PASS");

    // HD object records retain the original legacy result and true backdrop.
    // Only the nearest matching opaque actor is eligible for reveal.
    const unsigned char actor[]={31,0,31,0};
    const unsigned char door[]={0,248,0,248,0,248,255,255};
    const unsigned char behind[]={31,0,31,0,224,7,0,0};
    const unsigned char finalDoor[]={0,248,0,248,0,248,0,0};
    batch.Reset(4,2);
    assert(batch.AppendRaw(actor,4,0,0,2,1,false,0,0,{42,1}));
    const unsigned char barrier[]={31,0};
    assert(batch.AppendRaw(barrier,2,1,0,1,1,false,0,0));
    assert(batch.AppendHdRaw(door,behind,finalDoor,8,0,0,4,1,true,65535,65535,false,255));
    batch.SetLastAsset("test",4,1,0,0,false);
    std::vector<unsigned char> hdSource(finalDoor,finalDoor+8);hdSource.resize(16,0);
    assert(batch.Prepare(hdSource,4,2));
    const auto at=4u*batch.draws[2].offsetWords;
    assert(batch.hdOccluded==1 && batch.owners[0]==3 && batch.owners[1]==3);
    assert(batch.pixels[at+6]==140 && batch.pixels[at+8+6]==255);
    assert(batch.pixels[at+2]==31 && batch.pixels[at+4]==ResidentSpriteBatch::HdInk);
    assert(batch.pixels[at+24+4]==0); // key hole
    // Surrounded selected ink stays HD; the exact CPU contour gets no replacement.
    const unsigned char outlineSrc[]={255,255,0,248,0,248,0,248,255,255,255,255};
    const unsigned char outlineBefore[]={31,0,31,0,31,0,31,0,31,0,31,0};
    const unsigned char outlineAfter[]={255,255,0,248,0,248,0,248,31,0,255,255};
    batch.Reset(6,2);
    assert(batch.AppendHdRaw(outlineSrc,outlineBefore,outlineAfter,12,0,0,6,1,true,65535,65535,true,255));
    assert(batch.hdEffects==1 && batch.pixels[4]==ResidentSpriteBatch::HdContour &&
        batch.pixels[12]==ResidentSpriteBatch::HdInk && batch.pixels[44]==ResidentSpriteBatch::HdContour);
    std::vector<unsigned char> focusSource(outlineAfter,outlineAfter+12);focusSource.resize(24,0);
    assert(batch.Prepare(focusSource,6,2));
    assert(batch.owners[0]==1 && batch.owners[1]==1 && batch.owners[4]==0 && batch.owners[5]==1);
    batch.Reset(6,2);assert(batch.hdEffects==0 && batch.hdOccluded==0);
    std::puts("HD focus contour, truthful actor underlay, nearest-writer barrier and reset PASS");

    // V11: reverse exact same-actor layers down to the captured backdrop.
    // Red body, green clothing on top. Blue backdrop is preserved.
    const unsigned char blueBackdrop[]={31,0,31,0};
    const unsigned char redLayer[]={0,248,255,255};
    const unsigned char greenLayer[]={224,7,255,255};
    const unsigned char redBefore[]={0,248,31,0};
    auto chain=[&](unsigned actor2,bool corrupt,bool enable) {
        batch.Reset(4,2);
        batch.backdrop.assign(16,0);
        std::copy(blueBackdrop,blueBackdrop+4,batch.backdrop.data());
        batch.MarkBackdrop();
        assert(batch.BeginRawAttempt() && batch.AppendRaw(redLayer,4,0,0,2,1,true,65535,65535,{7,1},blueBackdrop,4));
        batch.SetLastAsset("body",2,1,0,0,false);
        const unsigned char wrong[]={0,0,31,0};
        assert(batch.BeginRawAttempt() && batch.AppendRaw(greenLayer,4,0,0,2,1,true,65535,65535,{actor2,1},corrupt?wrong:redBefore,4));
        batch.SetLastAsset("clothing",2,1,0,0,false);
        std::vector<unsigned char> live(16,0);live[0]=224;live[1]=7;live[2]=31;
        assert(batch.Prepare(live,4,2,enable));
        assert(batch.owners[1]==ResidentSpriteBatch::CleanLayer);
        if(actor2==7 && !corrupt && enable) {
            assert(batch.owners[0]==(2|ResidentSpriteBatch::ActorLayer));
            assert(live[0]==31 && live[1]==0 && batch.actorChainPixels==1);
        } else {
            assert(batch.owners[0]==2 && live[0]==0 && live[1]==0 && batch.actorChainPixels==0);
        }
    };
    chain(7,false,true);chain(8,false,true);chain(7,true,true);chain(7,false,false);
    std::puts("V11 exact same-actor chain, foreign writer, mismatch and opt-out PASS");

}
