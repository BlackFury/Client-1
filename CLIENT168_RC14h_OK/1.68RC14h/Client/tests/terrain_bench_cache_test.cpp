#include "TerrainBenchCache.h"
#include "ResidentSpriteBatch.h"
#include "terrain_scene_fixture.h"
#include <cassert>
#include <vector>
#include <iostream>
using namespace t5c::terrain_bench;
constexpr int Width=84,Height=60;
static void Set(std::vector<unsigned char>& a,int w,int x,int y,unsigned char alpha) {
    auto* p=a.data()+4*(y*w+x);p[0]=248;p[1]=0;p[2]=0;p[3]=alpha;
}
static void TestParvis() {
    using namespace terrain_fixture;
    using Batch=t5c::render::ResidentSpriteBatch;
    const unsigned W=522,H=350; // even surface, fixture is 521x349
    Cache cache,smooth;
    std::vector<unsigned char> original(W*H*2,0),expected(W*H,0);
    // Progressive activation, preserving the writes of SD-only sprites.
    for(unsigned stage=0;stage<5;++stage) {
        cache.Reset();std::fill(expected.begin(),expected.end(),0);
        std::fill(original.begin(),original.end(),0);
        unsigned ordinal=0;
        for(const auto& p:placements) {
            ++ordinal;const auto* shape=masks[p.mask];
            const unsigned color=0x1000+ordinal;
            std::vector<unsigned char> raw(p.w*p.h*2,0),art(p.w*p.h*64,0);
            for(unsigned y=0;y<p.h;++y) for(unsigned x=0;x<p.w;++x) if(shape[y*p.w+x]=='1') {
                const auto n=y*p.w+x,at=(p.y+y)*W+p.x+x;
                raw[n*2]=color&255;raw[n*2+1]=color>>8;
                original[at*2]=color&255;original[at*2+1]=color>>8;
                expected[at]=ordinal;
                for(unsigned dy=0;dy<4;++dy) for(unsigned dx=0;dx<4;++dx)
                    art[((y*4+dy)*p.w*4+x*4+dx)*4+3]=255;
            }
            // Stage 0: all native. Then bench, wall, corner, and full scene.
            const bool enabled=stage==4 || (stage>=1 && p.mask==4) || (stage>=2 && p.mask==0) ||
                               (stage>=3 && p.mask==3);
            // Exercise exact RGB565 writes, including absent HD resources.
            const Rect src={0,0,int(p.w),int(p.h)},dst={int(p.x),int(p.y),int(p.x+p.w),int(p.y+p.h)};
            const auto result=cache.RecordRaw(p.name,p.w,p.h,src,dst,false,raw.data(),raw.size(),true,0,0,
                                              enabled?art.data():nullptr,enabled?4:0);
            assert(result.valid && !result.mismatches);
        }
        smooth.Reset();smooth.CopyFrom(cache,{0,0,256,int(H)},{0,0,256,int(H)});
        smooth.CopyFrom(cache,{256,0,int(W),int(H)},{256,0,int(W),int(H)});
        Batch batch;batch.Reset(W,H);
        std::vector<unsigned> ordinals;
        for(const auto& p:smooth.Patches()) {
            assert(batch.AppendTerrain(p.rgba.data(),p.rgba.size(),p.x,p.y,p.width,p.height));
            unsigned ord=0;
            for(const auto& placement:placements) {++ord;if(placement.x==unsigned(p.x)&&placement.y==unsigned(p.y)&&p.name==placement.name)break;}
            ordinals.push_back(ord);
        }
        auto reference=original;
        const bool prepared=batch.Prepare(reference,W,H);
        assert(prepared==(stage!=0));
        unsigned actual[17]={};
        for(unsigned i=0;i<expected.size();++i) if(expected[i]) {
            const unsigned ord=expected[i];const auto& p=placements[ord-1];
            const bool enabled=stage==4 || (stage>=1 && p.mask==4) || (stage>=2 && p.mask==0) || (stage>=3 && p.mask==3);
            if(enabled) {assert(batch.owners[i] && batch.owners[i]!=Batch::Conflict && ordinals[batch.owners[i]-1]==ord);++actual[ord];}
            else if(prepared) assert(batch.owners[i]==0);
        }
        if(stage==4) for(unsigned i=1;i<=16;++i) assert(actual[i]==placements[i-1].visible);
        std::cout<<"parvis stage "<<stage<<": "<<batch.draws.size()<<" records, "<<batch.owned<<" owned pixels\n";
    }
}
int main() {
    TestParvis();
    // A non-symmetric alpha shape; transparent margin and two opaque pixels.
    std::vector<unsigned char> texture(Width*Height*16*4,0);
    for(int y=4;y<8;++y) for(int x=8;x<16;++x) Set(texture,Width*4,x,y,255);
    std::vector<unsigned char> mask(Width*Height*4,0);
    Set(mask,Width,2,1,255);Set(mask,Width,3,1,255);
    Cache fractal,smooth,frame;
    assert(fractal.Record("Any bench",Width,Height,100,50,false,{100,50,184,110},mask.data(),texture.data(),4)==0);
    assert(fractal.Patches().size()==1 && fractal.Patches()[0].count==2);
    // Two physical copies of wrapped fragments reconstruct the same UVs.
    smooth.CopyFrom(fractal,{0,0,103,200},{0,0,103,200});
    smooth.CopyFrom(fractal,{103,0,200,200},{103,0,200,200});
    assert(smooth.Patches().size()==1 && smooth.Patches()[0].count==2);
    frame.CopyFrom(smooth,{101,50,180,110},{0,0,79,60});
    assert(frame.Patches().size()==1 && frame.Patches()[0].x==-1);
    assert(frame.Patches()[0].Pixel(1,1)[3]==255 && frame.Patches()[0].Pixel(2,1)[3]==255);
    frame.Occlude({1,1,3,2},[](int x,int){return x==1;});
    assert(frame.Patches()[0].count==1 && frame.Patches()[0].Pixel(2,1)[3]==255);
    frame.Erase({2,1,3,2});assert(frame.Patches().empty());
    // Actual mirrored runs should point back to the same full-source texels.
    std::fill(mask.begin(),mask.end(),0);
    Set(mask,Width,Width-3,1,255);Set(mask,Width,Width-4,1,255);
    assert(fractal.Record("Any bench",Width,Height,200,20,true,{200,20,284,80},mask.data(),texture.data(),4)==0);
    assert(fractal.Patches().size()==2 && fractal.Patches()[1].mirror);
    // One opaque source cell has been lost in the live mask: no fabrication.
    Set(mask,Width,Width-3,1,0);Set(mask,Width,5,1,255);
    Cache rejected;
    assert(rejected.Record("Any bench",Width,Height,0,0,true,{0,0,84,60},mask.data(),texture.data(),4)==2);
    assert(rejected.Patches().size()==1 && rejected.Patches()[0].count==1);
    // Record a split crossing a physical wrap seam and assemble it on screen.
    Cache ring,stitched;
    const unsigned char red[]={248,0,0,255};
    assert(ring.Record("Any bench",Width,Height,97,10,false,{99,11,100,12},red,texture.data(),4)==0);
    assert(ring.Record("Any bench",Width,Height,-3,10,false,{0,11,1,12},red,texture.data(),4)==0);
    stitched.CopyFrom(ring,{98,0,100,50},{0,0,2,50});
    stitched.CopyFrom(ring,{0,0,98,50},{2,0,100,50});
    assert(stitched.Patches().size()==1 && stitched.Patches()[0].count==2 && stitched.Patches()[0].x==-1);
    // A failed/clipped copy must remove stale ownership in the destination.
    stitched.CopyFrom(ring,{0,0,2,3},{0,0,100,50});
    assert(stitched.Patches().empty());
    // Load140 expands the actual bench into keyed RGB565. A black pixel is
    // opaque when the runtime key is magenta, not when RGB merely equals zero.
    const unsigned key=0xf81f;
    std::vector<unsigned char> packed(Width*Height*2);
    for(std::size_t i=0;i<packed.size();i+=2) {packed[i]=0x1f;packed[i+1]=0xf8;}
    const unsigned char pair[]={0,0,0xb7,0x4a};
    std::copy(pair,pair+4,packed.data()+2*(Width+2));
    Cache rawCache;
    auto rawResult=rawCache.RecordRaw("Any bench",Width,Height,{0,0,Width,Height},{100,50,184,110},false,
        packed.data(),packed.size(),true,key,key,texture.data(),4);
    assert(rawResult.valid && rawResult.opaque==2 && rawResult.mismatches==0);
    assert(rawCache.Patches().size()==1 && rawCache.Patches()[0].count==2);
    const auto* black=rawCache.Patches()[0].Pixel(102,51);
    assert(black[0]==0 && black[1]==0 && black[2]==0 && black[3]==255);
    const auto* color=rawCache.Patches()[0].Pixel(103,51);
    assert(((color[0]>>3)<<11 | (color[1]>>2)<<5 | (color[2]>>3))==0x4ab7);
    Cache rawCrop;
    rawResult=rawCrop.RecordRaw("Any bench",Width,Height,{2,1,4,2},{30,40,32,41},false,
        pair,sizeof(pair),true,key,key,texture.data(),4);
    assert(rawResult.valid && rawResult.opaque==2 && rawResult.mismatches==0);
    assert(rawCrop.Patches().size()==1 && rawCrop.Patches()[0].x==28 && rawCrop.Patches()[0].y==39);
    const unsigned char reversePair[]={0xb7,0x4a,0,0};
    Cache rawMirror;
    rawResult=rawMirror.RecordRaw("Any bench",Width,Height,{80,1,82,2},{20,30,22,31},true,
        reversePair,sizeof(reversePair),true,key,key,texture.data(),4);
    assert(rawResult.valid && rawResult.opaque==2 && rawResult.mismatches==0);
    assert(rawMirror.Patches().size()==1 && rawMirror.Patches()[0].mirror && rawMirror.Patches()[0].x==-60);
    assert(rawMirror.Patches()[0].Pixel(20,30)[0]==color[0]);
    Cache rawRing,rawStitched;
    assert(rawRing.RecordRaw("Any bench",Width,Height,{2,1,3,2},{99,11,100,12},false,pair,2,true,key,key,texture.data(),4).valid);
    assert(rawRing.RecordRaw("Any bench",Width,Height,{3,1,4,2},{0,11,1,12},false,pair+2,2,true,key,key,texture.data(),4).valid);
    rawStitched.CopyFrom(rawRing,{98,0,100,50},{0,0,2,50});
    rawStitched.CopyFrom(rawRing,{0,0,98,50},{2,0,100,50});
    assert(rawStitched.Patches().size()==1 && rawStitched.Patches()[0].count==2 && rawStitched.Patches()[0].x==-1);
    Cache rawMismatch;
    rawResult=rawMismatch.RecordRaw("Any bench",Width,Height,{2,1,4,2},{30,40,32,41},false,
        pair,sizeof(pair),true,0,0,texture.data(),4);
    assert(rawResult.valid && rawResult.opaque==1 && rawResult.mismatches==1 && rawMismatch.Patches()[0].count==1);
    assert(!rawMismatch.RecordRaw("Any bench",Width,Height,{2,1,4,2},{30,40,32,41},false,
        pair,2,true,key,key,texture.data(),4).valid);
    assert(!rawMismatch.RecordRaw("Any bench",Width,Height,{-1,1,1,2},{30,40,32,41},false,
        pair,sizeof(pair),true,key,key,texture.data(),4).valid);
    // Verify that the actual RGB565 reference, including opaque black,
    // survives the existing GPU terrain ownership comparison.
    t5c::render::ResidentSpriteBatch rawBatch;
    rawBatch.Reset(4,4);
    const auto* rawPixels=rawCrop.Patches()[0].Pixel(30,40);
    assert(rawBatch.AppendTerrain(rawPixels,8,1,1,2,1));
    rawBatch.SetLastAsset("Chairs 1",84,60,2,1,false);
    rawBatch.MarkBackdrop();
    std::vector<unsigned char> rawFrame(4*4*2,0);
    std::copy(pair,pair+4,rawFrame.data()+10);
    assert(rawBatch.Prepare(rawFrame,4,4) && rawBatch.owned==2);
    // Full separate terrain reservation, including ownership indices >255.
    using Batch=t5c::render::ResidentSpriteBatch;
    Batch batch;
    const unsigned size=512;
    batch.Reset(size,2);
    for(unsigned i=0;i<Batch::MaxTerrainDraws;++i) {
        assert(batch.AppendTerrain(red,4,i,0,1,1));
        batch.SetLastAsset("New resource",32,157,0,0,false);
    }
    assert(!batch.AppendTerrain(red,4,Batch::MaxTerrainDraws,0,1,1));
    batch.MarkBackdrop();
    for(unsigned i=0;i<16;++i)
        assert(batch.BeginAttempt() && batch.Append(red,4,i+Batch::MaxTerrainDraws,0,1,1,false));
    const unsigned char raw[]={0,248};
    for(unsigned i=0;i<16;++i)
        assert(batch.BeginRawAttempt() && batch.AppendRaw(raw,2,i,1,1,1,false,0,0));
    assert(batch.draws.size()==Batch::MaxDraws && batch.normal==16 && batch.raw==16);
    std::vector<unsigned char> source(size*2*2,0);
    for(unsigned i=0;i<Batch::MaxTerrainDraws+16;++i) source[2*i+1]=248;
    for(unsigned i=0;i<16;++i) source[2*(size+i)+1]=248;
    assert(batch.Prepare(source,size,2) && batch.owned==Batch::MaxDraws);
    for(unsigned i=0;i<Batch::MaxTerrainDraws+16;++i) assert(batch.owners[i]==i+1);
    for(unsigned i=0;i<16;++i) assert(batch.owners[size+i]==Batch::MaxTerrainDraws+17+i);
    batch.Reset(100,100);
    assert(batch.AppendTerrain(red,4,0,0,1,1));
    // A later visible object must still take precedence over a bench.
    assert(batch.AppendRaw(raw,2,0,0,1,1,false,0,0));
    std::vector<unsigned char> overlap(100*100*2,0);overlap[1]=248;
    assert(batch.Prepare(overlap,100,100) && batch.owners[0]==2);
    std::cout<<"terrain bench cache, crop, mirror, wrap, coverage, occlusion and dynamic budget OK\n";
}
