#include "../native/src/BloodProbe.h"
#include "../native/src/BloodAppearance.h"
#include "../native/src/ShaderConstants.h"
#include <thread>
#include <limits>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
namespace {
unsigned checks{};
void Check(bool ok,const char* text){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",text);std::exit(1);}}
}
int main(){
 Check(ovl::QualifiesBloodHit(0x14,true,10,5,0),"damaging physical player hit is accepted");
 Check(!ovl::QualifiesBloodHit(0x15,true,10,5,0)&&!ovl::QualifiesBloodHit(0x14,false,10,5,0),"NPC and missing-data hits never paint the visor");
 Check(!ovl::QualifiesBloodHit(0x14,true,0,5,0)&&!ovl::QualifiesBloodHit(0x14,true,10,0,0)&&!ovl::QualifiesBloodHit(0x14,true,10,5,1u<<13),"blocked non-damaging, nonphysical and prediction events are rejected");
 Check(!ovl::QualifiesBloodHit(0x14,true,std::numeric_limits<float>::quiet_NaN(),5,0),"invalid damage is rejected");
 ovl::BloodHitInbox inbox;ovl::BloodImpactPool pool;
 Check(!inbox.Publish(),"loading session never accepts impact tickets");inbox.Session(true);pool.Tick(inbox.Snapshot(),0);
 inbox.Publish();pool.Tick(inbox.Snapshot(),0);const auto first=pool.Marks()[0];
 inbox.Publish();pool.Tick(inbox.Snapshot(),1);
 Check(pool.Marks()[0].id==first.id&&pool.Marks()[0].seed==first.seed&&pool.Marks()[0].age==1,"second hit does not relocate the first draining mark");
 Check(pool.Marks()[1].active&&pool.Marks()[1].id!=first.id,"a second hit adds an independent mark");
 Check(((pool.Marks()[0].seed^pool.Marks()[1].seed)&3)!=0,"two live impacts do not choose the same corner");
 for(unsigned n=0;n<100;++n)inbox.Publish();pool.Tick(inbox.Snapshot(),0);
 const auto seq=static_cast<std::uint32_t>(inbox.Snapshot());
 Check((static_cast<std::uint32_t>(pool.Marks()[0].id)==seq||static_cast<std::uint32_t>(pool.Marks()[1].id)==seq)&&pool.Marks()[0].id!=pool.Marks()[1].id,"bursts coalesce to the latest bounded impacts");
 pool.Tick(inbox.Snapshot(),31);Check(pool.Level()==0,"marks expire without fresh hits");
 inbox.Publish();inbox.Session(false);pool.Tick(inbox.Snapshot(),0);Check(pool.Level()==0,"load transition discards queued and live marks");
 inbox.Session(true);const auto stale=inbox.Snapshot();inbox.Session(false);inbox.Session(true);
 Check(!inbox.Publish(stale),"callback ticket from a previous save cannot publish after reactivation");
 inbox.Session(true);std::thread publisher([&]{for(unsigned i=0;i<10000;++i)inbox.Publish();});inbox.Session(false);publisher.join();
 Check(!(inbox.Snapshot()&ovl::BloodHitInbox::kActive)&&static_cast<std::uint32_t>(inbox.Snapshot())==0,"session cancellation prevents in-flight publication into a new save");
 for(float aspect:{.5f,4.f/3,16.f/9,32.f/9})for(unsigned seed=0;seed<256;++seed) {
  ovl::BloodImpact hit{seed,0,ovl::BloodHashSeed(seed),true};ovl::ShaderQuadConstants q{};
  q.rect[0]=q.rect[1]=-1;q.rect[2]=q.rect[3]=2;q.transform[1]=aspect;
  hit.Apply(q);const float left=(q.rect[0]+1)/2,right=left+q.rect[2]/2;
  Check(left>=0&&right<=1&&(right<.35f||left>.65f),"per-impact geometry is bounded and keeps the central aiming area clear");
  Check(q.uvScale[1]>0&&q.uvOffset[1]>=0&&q.uvOffset[1]+q.uvScale[1]<=1,"impact atlas selection never flips gravity or crosses texture bounds");
 }
 ovl::BloodAppearance appearance;
 appearance.Observe(1,123);const auto original=appearance;
 appearance.Observe(.5f,456);
 Check(appearance.sx==original.sx&&appearance.ox==original.ox&&appearance.oy==original.oy,"existing stains never jitter as time/level changes");
 appearance.Observe(0,456);appearance.Observe(1,456);
 Check(appearance.sx!=original.sx||appearance.ox!=original.ox,"new wet episode chooses another stable layout");
 for(unsigned seed=0;seed<256;++seed) {
  ovl::BloodAppearance a;a.Observe(1,seed);
  Check(a.sy>0&&a.oy>=0&&a.oy+a.sy<=1.00001f,"blood variation retains downward UV orientation and valid vertical bounds");
  const float end=a.ox+a.sx;
  Check(std::min(a.ox,end)>=-1e-6f&&std::max(a.ox,end)<=1.00001f,"mirrored variation remains inside authored texture, no clamped border streaks");
 }
 using ovl::BloodProbeTracker;
 BloodProbeTracker t;auto s=t.Get(10);
 Check(s.decalNodes==0&&s.peakDecalNodes==0&&s.splatterUpdates==0,"fresh tracker reports nothing observed");
 Check(s.sinceDecalChange<0&&s.splatterAge<0&&s.longestHeld<0,"fresh tracker has no invented ages");
 t.ObserveDecalCount(0,1);Check(t.Get(1).sinceDecalChange==0,"first observation anchors the change clock");
 t.ObserveDecalCount(0,5);Check(t.Get(5).sinceDecalChange==4,"unchanged count does not restart the clock");
 t.ObserveDecalCount(3,6);s=t.Get(6);
 Check(s.decalNodes==3&&s.peakDecalNodes==3&&s.sinceDecalChange==0,"a rise is recorded as a change");
 t.ObserveDecalCount(3,16);Check(t.Get(16).sinceDecalChange==10,"stale hold duration is measurable");
 t.ObserveDecalCount(1,17);s=t.Get(17);
 Check(s.longestHeld==11,"longest observed hold is retained across changes");
 t.ObserveDecalCount(0,18);Check(t.Get(18).peakDecalNodes==3,"peak survives the return to zero");
 Check(t.Get(18).longestHeld==11,"a later shorter hold does not replace the longest");
 t.ObserveSplatter(2);t.ObserveSplatter(3);t.ObserveSplatter(9);s=t.Get(9);
 Check(s.splatterUpdates==3&&s.splatterAge==0&&s.splatterSpan==7,"splatter callbacks are counted with span and age");
 Check(t.Get(19).splatterAge==10,"splatter age advances from the last engine update");
 BloodProbeTracker reset;reset.ObserveDecalCount(2,1);reset=BloodProbeTracker{};
 Check(reset.Get(5).decalNodes==0&&reset.Get(5).splatterUpdates==0,"reset clears all observations");
 // Engine-driven level: decay follows the game's 30s decal lifetime, a clear
 // wipes it, and fresh decals are the decisive evidence.
 Check(ovl::UpdateBloodLevel(0.6f,30.0,0,0,0,false)==0.0f,"level decays to zero over the engine decal lifetime");
 Check(std::abs(ovl::UpdateBloodLevel(0.6f,15.0,0,0,0,false)-0.1f)<1e-5f,"half a lifetime removes half the level");
 Check(ovl::UpdateBloodLevel(0.6f,0.0,0,0,0,true)==0.0f,"engine splatter clear resets the level");
 Check(ovl::UpdateBloodLevel(0.0f,0.0,1,0,0,false)==0.0f,"periodic splatter updates no longer pin the level");
 Check(ovl::UpdateBloodLevel(0.0f,0.0,0,1,0,false)>ovl::UpdateBloodLevel(0.0f,0.0,0,0,1,false),"weapon blood outweighs a body decal");
 Check(ovl::UpdateBloodLevel(1.0f,0.0,1,3,3,false)==1.0f,"level saturates at one");
 Check(ovl::UpdateBloodLevel(0.02f,1.0,0,0,0,false)==0.0f,"decay never goes negative");
 std::printf("blood probe: %u checks, 0 failures\n",checks);
}
