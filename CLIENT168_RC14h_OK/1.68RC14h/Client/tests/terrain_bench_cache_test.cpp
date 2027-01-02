#include "TerrainBenchCache.h"
#include "TerrainSelection.h"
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
static void TestTransitions() {
    using T=TransitionTile;
    using Batch=t5c::render::ResidentSpriteBatch;
    const std::string names[2]={"Material A","Material B"};
    std::vector<unsigned char> arts[2];
    for(auto& art:arts) {
        art.resize(T::Pixels*64);
        for(size_t i=3;i<art.size();i+=4) art[i]=255;
    }
    const Rect all={0,0,int(T::Width),int(T::Height)};
    std::uint16_t a[T::Pixels],b[T::Pixels],mask[T::Pixels],cpu[T::Pixels];
    for(unsigned orientation=0;orientation<4;++orientation) {
        for(unsigned y=0;y<T::Height;++y) for(unsigned x=0;x<T::Width;++x) {
            const unsigned i=y*T::Width+x;
            const unsigned rx=(orientation&1)?T::Width-1-x:x;
            const unsigned ry=(orientation&2)?T::Height-1-y:y;
            mask[i]=rx<2*ry+1?65535:0x7fff;
            // Deliberately identical RGB565 in some cells, and opaque black.
            a[i]=i%3==0?0:0xf800;b[i]=i%3==0?0:0x07e0;
        }
        T tile;tile.Compose(a,b,mask,65535,cpu);
        for(unsigned i=0;i<T::Pixels;++i) {
            assert(cpu[i]==(mask[i]==65535?b[i]:a[i]));
            assert(tile.material[i]==(mask[i]==65535?1:0));
        }
        for(unsigned enabled=0;enabled<4;++enabled) {
            Cache ring,stitched;
            const TransitionAsset assets[2]={{&names[0],enabled&1?arts[0].data():nullptr,4},
                                             {&names[1],enabled&2?arts[1].data():nullptr,4}};
            // A wrapped tile crosses BOTH ring boundaries. Four physical
            // blits are copied to a 32x16 visible tile without changing UV.
            const Rect src[4]={{0,0,9,7},{9,0,32,7},{0,7,9,16},{9,7,32,16}};
            const Rect dst[4]={{55,25,64,32},{0,25,23,32},{55,0,64,9},{0,0,23,9}};
            unsigned selected[2]={},retained[2]={};
            for(unsigned k=0;k<4;++k) {
                auto result=ring.RecordTransition(tile,src[k],dst[k],assets);
                assert(result.valid && !result.alphaRejected[0] && !result.alphaRejected[1]);
                for(unsigned m=0;m<2;++m) {
                    selected[m]+=result.selected[m];retained[m]+=result.retained[m];
                }
                assert(stitched.CopyFrom(ring,dst[k],src[k])==0);
            }
            assert(selected[0]+selected[1]==T::Pixels);
            for(unsigned m=0;m<2;++m) assert(retained[m]==((enabled&(1u<<m))?selected[m]:0));
            Batch batch;batch.Reset(T::Width,T::Height);
            for(const auto& patch:stitched.Patches()) {
                assert(patch.x==0 && patch.y==0 && patch.width==T::Width && patch.height==T::Height);
                assert(batch.AppendTerrain(patch.rgba.data(),patch.rgba.size(),0,0,T::Width,T::Height));
                batch.SetLastAsset(patch.name,T::Width,T::Height,0,0,false);
            }
            std::vector<unsigned char> original(T::Pixels*2);
            for(unsigned i=0;i<T::Pixels;++i) {original[i*2]=cpu[i]&255;original[i*2+1]=cpu[i]>>8;}
            batch.MarkBackdrop();const bool prepared=batch.Prepare(original,T::Width,T::Height);
            if(!enabled) {assert(!prepared && stitched.Patches().empty());continue;}
            assert(prepared && batch.owned==retained[0]+retained[1]);
            for(unsigned i=0;i<T::Pixels;++i) {
                const auto owner=batch.owners[i];
                const auto material=tile.material[i];
                if(enabled&(1u<<material)) {
                    assert(owner>0 && owner<=stitched.Patches().size());
                    assert(stitched.Patches()[owner-1].name==names[material]);
                } else assert(owner==0);
            }
        }
        // HD transparency must not punch a hole or claim the other source;
        // it must leave the exact legacy pixel. An unrecognized subsequent
        // write invalidates prior ownership even when RGB is unchanged.
        unsigned chosen=0;while(tile.material[chosen]!=1) ++chosen;
        auto& hd=arts[1];
        const unsigned x=chosen%T::Width,y=chosen/T::Width;
        const auto offset=4*((y*4)*T::Width*4+x*4)+3;
        hd[offset]=0;
        const TransitionAsset both[2]={{&names[0],arts[0].data(),4},{&names[1],hd.data(),4}};
        Cache cache;
        auto result=cache.RecordTransition(tile,all,all,both);
        assert(result.valid && result.alphaRejected[1]==1 && result.retained[0]+result.retained[1]==T::Pixels-1);
        for(const auto& p:cache.Patches()) assert(p.Pixel(x,y)[3]==0);
        hd[offset]=255;
        const TransitionAsset none[2]={};
        result=cache.RecordTransition(tile,all,all,none);
        assert(result.valid && cache.Patches().empty());
        result=cache.RecordTransition(tile,all,all,both);
        cache.Erase({0,0,16,16});
        for(const auto& p:cache.Patches()) for(int yy=0;yy<16;++yy) for(int xx=0;xx<16;++xx)
            assert(p.Pixel(xx,yy)[3]==0);
        assert(!cache.RecordTransition(tile,{-1,0,31,16},all,both).valid && cache.Patches().empty());
    }
    // A full cache must explicitly refuse ownership and remain a CPU fallback.
    Cache full;
    const unsigned char solid[]={248,0,0,255};
    for(unsigned i=0;i<MaxPlacements;++i)
        full.Record("Unrelated",1,1,int(i),100,false,{int(i),100,int(i)+1,101},solid,solid,1);
    T tile;tile.Compose(a,b,mask,65535,cpu);
    const TransitionAsset both[2]={{&names[0],arts[0].data(),4},{&names[1],arts[1].data(),4}};
    const auto rejected=full.RecordTransition(tile,all,all,both);
    assert(rejected.valid && rejected.capacityRejected[0]+rejected.capacityRejected[1]==T::Pixels);
    assert(rejected.retained[0]+rejected.retained[1]==0 && full.Patches().size()==MaxPlacements);
    std::cout<<"binary terrain transitions: four orientations, all pack combinations, RGB565, wrap, alpha, ownership and capacity OK\n";
}

// Replicate supplied test at the exact production selection site, in both
// insertion orders and with optional legacy 224 cap. Same physical view
// must yield the same selected records and exact ownership.
static void TestVisibleBudget() {
    using Batch=t5c::render::ResidentSpriteBatch;
    const unsigned W=1280,H=800,w=32,h=16,cols=32;
    const Rect frame{0,0,int(W),int(H)},src{0,0,int(w),int(h)};
    const std::string name="Synthetic floor";
    std::vector<unsigned char> packed(w*h*2),hd(w*h*64,255),reference(W*H*2);
    for(size_t i=0;i<packed.size();i+=2) {packed[i]=0x4f;packed[i+1]=0x6a;}
    for(unsigned n:{223u,224u,225u,256u,320u,1024u}) {
        for(unsigned limit:{224u,static_cast<unsigned>(Batch::MaxTerrainDraws)}) {
            std::vector<std::uint16_t> first;
            for(bool rev:{false,true}) {
                Cache ring,view;
                for(unsigned pos=0;pos<n;++pos) {
                    const unsigned i=rev?n-1-pos:pos,x=(i%cols)*w,y=(i/cols)*h;
                    const Rect dst{int(x),int(y),int(x+w),int(y+h)};
                    const auto result=ring.RecordRaw(name,w,h,src,dst,false,packed.data(),packed.size(),false,0,0,hd.data(),4);
                    assert(result.valid && !result.mismatches && result.opaque==w*h);
                    for(unsigned yy=0;yy<h;++yy)
                        std::copy_n(packed.data()+yy*w*2,w*2,reference.data()+2*((y+yy)*W+x));
                }
                // Copy in different circular chunks, same camera.
                if(rev) {
                    view.CopyFrom(ring,{640,0,int(W),int(H)},{640,0,int(W),int(H)});
                    view.CopyFrom(ring,{0,0,640,int(H)},{0,0,640,int(H)});
                } else view.CopyFrom(ring,frame,frame);
                assert(view.Patches().size()==n);
                Batch batch;batch.Reset(W,H);
                unsigned callbacks=0;
                const auto stats=SelectTerrain(view,frame,frame,frame,batch,limit,
                    [&](const Candidate&,unsigned,unsigned,const char* why){assert(std::string(why)=="record-limit");++callbacks;});
                const unsigned expected=(std::min)(n,limit);
                assert(stats.eligible==n && stats.retained==expected && stats.limit==n-expected && callbacks==n-expected);
                assert(stats.maskBytes==expected*w*h*4 && stats.pixels==expected*w*h);
                const unsigned char solid[]={248,0,0,255},raw[]={0,248};
                for(unsigned i=0;i<16;++i) {
                    assert(batch.BeginAttempt() && batch.Append(solid,4,i,H-1,1,1,false));
                    assert(batch.BeginRawAttempt() && batch.AppendRaw(raw,2,i+16,H-1,1,1,false,0,0));
                }
                assert(batch.draws.size()==expected+32);
                auto data=reference;for(unsigned i=0;i<32;++i) data[2*((H-1)*W+i)+1]=248;
                assert(batch.Prepare(data,W,H) && batch.conflicts==0);
                assert(batch.terrainOwned==expected*w*h && batch.owned==expected*w*h+32);
                for(unsigned i=0;i<expected;++i) assert(batch.ownedByDraw[i]==w*h);
                if(!rev) first=batch.owners;else assert(first==batch.owners);
                std::cout<<"visible-budget placements="<<n<<" order="<<(rev?"reverse":"forward")<<" limit="<<limit
                    <<" selected="<<stats.retained<<" refused="<<stats.limit<<" mask_bytes="<<stats.maskBytes
                    <<" conflicts="<<batch.terrainConflicts<<" dynamic=32 build_us="<<stats.buildUs<<"\n";
            }
        }
    }
    // Explicit independent byte and geometry reasons, without drawing or
    // overcommitting the GPU buffers. 16 x (512x512 RGBA) = 16 MiB.
    {
        Batch quota;quota.Reset(2048,2048);
        std::vector<unsigned char> mask(512u*512u*4u,255);
        for(unsigned i=0;i<16;++i)
            assert(quota.AppendTerrainDetailed(mask.data(),mask.size(),(i%4)*512,(i/4)*512,512,512)==Batch::TerrainReject::None);
        assert(quota.AppendTerrainDetailed(mask.data(),mask.size(),0,0,512,512)==Batch::TerrainReject::Bytes);
        assert(quota.AppendTerrainDetailed(mask.data(),mask.size(),2048,0,512,512)==Batch::TerrainReject::Invalid);
        assert(quota.pixels.size()==Batch::MaxTerrainBytes);
    }
    // A fully overwritten terrain draw must never claim HD ownership.
    Batch batch;batch.Reset(4,4);
    const unsigned char terrain[]={248,0,0,255},dynamic[]={0,0,248,255};
    assert(batch.AppendTerrain(terrain,4,0,0,1,1));
    assert(batch.Append(dynamic,4,0,0,1,1,false));
    std::vector<unsigned char> data(32,0);data[0]=31;
    assert(batch.Prepare(data,4,4) && batch.terrainOwned==0 && batch.ownedByDraw[0]==0 && batch.ownedByDraw[1]==1 && batch.terrainOverlaps==1);
}
int main() {
    TestVisibleBudget();
    TestTransitions();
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
    const unsigned size=Batch::MaxDraws+32;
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
