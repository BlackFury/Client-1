#include "WorldBatchCapture.h"
#include "WorldLivePatch.h"
#include <cassert>
#include <vector>
#include <iostream>
using namespace t5c::world_capture;
using t5c::render::WorldMixedProbeDraw;
using Bytes=std::vector<unsigned char>;
int main() {
    // Physical CPU snapshots include pixels outside the next draw rectangle.
    BatchCapture capture;capture.SetSize(4,2);
    Bytes a(16,0),b=a,c=a,d=a,e=a;
    b[0]=1;c=b;c[2]=2;d=c;d[14]=42;e=d;e[4]=3;
    WorldMixedProbeDraw s1={0,0,2,1,0,0,0,1,65535,65535,0,0};
    WorldMixedProbeDraw s2={0,0,2,1,1,0,0,0,0,0,0,0};
    assert(capture.BeginAttempt());assert(capture.Add(a,b,Bytes(4,1),s1));
    assert(capture.BeginAttempt());assert(capture.Add(b,c,Bytes(4,2),s2));
    assert(capture.BeginAttempt());assert(capture.Add(d,e,Bytes(4,3),s2)); // CPU change outside sprite rect
    const auto& best=capture.Best();
    assert(best.draws.size()==2 && best.OverlapPairs()==1);
    assert(best.before==a && best.after==c && best.pixels==Bytes({1,1,1,1,2,2,2,2}));
    assert(best.draws[0].offset==0 && best.draws[1].offset==4);
    assert(capture.Captured()==3 && capture.Barriers()==1 && capture.Attempts()==3);
    capture.Reject();
    assert(capture.Best().draws.size()==2 && capture.Rejected()==1);
    // Capacity limit and invalid input.
    BatchCapture capped;capped.SetSize(4,2);
    for(unsigned i=0;i<BatchCapture::MaxDraws;++i) {
        assert(capped.BeginAttempt());assert(capped.Add(a,a,Bytes(4,1),s1));
    }
    assert(capped.CanAttempt() && capped.Best().draws.size()==8);
    WorldMixedProbeDraw nck={0,0,2,1,1,0,1,0,0,0,1,0};
    assert(capped.BeginAttempt());assert(capped.Add(a,a,Bytes(8,3),nck));
    assert(capped.Best().draws.size()==1 && capped.Best().NckCount()==1);
    assert(capped.BeginAttempt());assert(capped.Add(a,a,Bytes(4,4),s2));
    assert(capped.Best().draws.size()==2 && capped.Best().draws[1].offset==8);
    assert(capped.BeginAttempt());assert(!capped.Add(a,a,Bytes(4,5),nck));
    BatchCapture bounded;bounded.SetSize(2049,2);assert(!bounded.CanAttempt());
    bounded.SetSize(4,2);
    for(unsigned i=0;i<BatchCapture::MaxAttempts;++i) {assert(bounded.BeginAttempt());bounded.Reject();}
    assert(!bounded.CanAttempt());
    // Transactional live GPU patch publication: compare every row first,
    // a mismatch in the LAST row may not overwrite earlier rows or padding.
    Bytes dest={1,2,3,4,99,99,5,6,7,8,99,99};
    const Bytes original=dest;
    const Bytes prior={1,2,3,4,5,6,7,8}, next={8,7,6,5,4,3,2,1};
    Bytes stale=prior;stale[7]=0;
    assert(!TryPublishPatch(dest.data(),dest.size(),6,2,2,stale.data(),next.data(),next.size()) && dest==original);
    assert(!TryPublishPatch(dest.data(),9,6,2,2,prior.data(),next.data(),next.size()) && dest==original);
    assert(!TryPublishPatch(dest.data(),dest.size(),6,2,2,prior.data(),next.data(),7) && dest==original);
    assert(TryPublishPatch(dest.data(),dest.size(),6,2,2,prior.data(),next.data(),next.size()));
    assert(dest==Bytes({8,7,6,5,99,99,4,3,2,1,99,99}));
    std::cout<<"Live NCK patch: checked full region, padding preserved, conflict atomic\n";
    std::cout<<"Ordered world capture: overlap, invisible CPU barrier, longest run, bounds passed\n";
}
