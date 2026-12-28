#include "TerrainBenchCache.h"
#include "ResidentSpriteBatch.h"
#include <cassert>
#include <vector>
#include <iostream>
using namespace t5c::terrain_bench;
static void Set(std::vector<unsigned char>& a,int w,int x,int y,unsigned char alpha) {
    auto* p=a.data()+4*(y*w+x);p[0]=248;p[1]=0;p[2]=0;p[3]=alpha;
}
int main() {
    // A non-symmetric alpha shape; transparent margin and two opaque pixels.
    std::vector<unsigned char> texture(Width*Height*16*4,0);
    for(int y=4;y<8;++y) for(int x=8;x<16;++x) Set(texture,Width*4,x,y,255);
    std::vector<unsigned char> mask(Width*Height*4,0);
    Set(mask,Width,2,1,255);Set(mask,Width,3,1,255);
    Cache fractal,smooth,frame;
    assert(fractal.Record(100,50,false,{100,50,184,110},mask.data(),texture.data(),4)==0);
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
    assert(fractal.Record(200,20,true,{200,20,284,80},mask.data(),texture.data(),4)==0);
    assert(fractal.Patches().size()==2 && fractal.Patches()[1].mirror);
    // One opaque source cell has been lost in the live mask: no fabrication.
    Set(mask,Width,Width-3,1,0);Set(mask,Width,5,1,255);
    Cache rejected;
    assert(rejected.Record(0,0,true,{0,0,84,60},mask.data(),texture.data(),4)==2);
    assert(rejected.Patches().size()==1 && rejected.Patches()[0].count==1);
    // Record a split crossing a physical wrap seam and assemble it on screen.
    Cache ring,stitched;
    const unsigned char red[]={248,0,0,255};
    assert(ring.Record(97,10,false,{99,11,100,12},red,texture.data(),4)==0);
    assert(ring.Record(-3,10,false,{0,11,1,12},red,texture.data(),4)==0);
    stitched.CopyFrom(ring,{98,0,100,50},{0,0,2,50});
    stitched.CopyFrom(ring,{0,0,98,50},{2,0,100,50});
    assert(stitched.Patches().size()==1 && stitched.Patches()[0].count==2 && stitched.Patches()[0].x==-1);
    // A failed/clipped copy must remove stale ownership in the destination.
    stitched.CopyFrom(ring,{0,0,2,3},{0,0,100,50});
    assert(stitched.Patches().empty());
    // Terrain records never evict existing dynamic draws at saturation.
    t5c::render::ResidentSpriteBatch batch;
    batch.Reset(100,100);
    assert(batch.AppendTerrain(red,4,0,0,1,1));
    batch.SetLastAsset("Chairs 1",84,60,2,1,false);
    batch.MarkBackdrop();
    for(unsigned i=0;i<16;++i) {
        assert(batch.BeginAttempt() && batch.Append(red,4,i+1,0,1,1,false));
    }
    const unsigned char raw[]={0,248};
    for(unsigned i=0;i<16;++i) {
        assert(batch.BeginRawAttempt() && batch.AppendRaw(raw,2,i+1,1,1,1,false,0,0));
    }
    assert(batch.draws.size()==32 && batch.drawAssets[0].name.empty() && batch.draws[0].offsetWords==0);
    std::vector<unsigned char> source(100*100*2,0);
    for(unsigned i=0;i<16;++i) {source[2*(i+1)+1]=248;source[2*(100+i+1)+1]=248;}
    assert(batch.Prepare(source,100,100) && batch.owned==32);
    std::cout<<"terrain bench cache, crop, mirror, wrap, coverage, occlusion and dynamic budget OK\n";
}
