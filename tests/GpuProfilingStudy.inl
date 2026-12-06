#include "../native/src/GpuProfiler.h"
static int CheckGpuProfiling(ID3D11Device* device,ID3D11DeviceContext* context) {
 int failures=0;auto check=[&](bool ok,const char* text){std::cout<<(ok?"PASS ":"FAIL ")<<text<<'\n';if(!ok)++failures;};
 ovl::GpuProfiler p;auto completed=[&]{return p.dry.Get().total+p.wet.Get().total;};p.SetEnabled(true);p.Begin(device,context);
 check(p.Available(),"actual D3D timestamp queries created");if(!p.Available())return failures;
 {ovl::GpuProfiler::DrawScope draw(p,context,ovl::GpuProfiler::DrawKind::Material);}
 p.BeginCopy(context);p.EndCopy(context);
 {ovl::GpuProfiler::DrawScope draw(p,context,ovl::GpuProfiler::DrawKind::Glass);}
 p.End(context);
 // Harness ONLY: production polling never flushes, sleeps or waits.
 context->Flush();for(unsigned i=0;i<2000&&completed()==0;++i){p.PollReady(context);Sleep(1);}
 check(completed()==1&&p.invalid==0&&p.failures==0,"copy and separated draw timestamps resolve without invalid pairs");
 check(p.drawTotal.Get().total==1&&p.drawKinds[0].Get().total==1&&p.drawKinds[1].Get().total==1&&p.copy.Get().total==1,"draw group sums are per completed frame with copies independent");
 p.Begin(device,context);for(unsigned i=0;i<17;++i){ovl::GpuProfiler::DrawScope draw(p,context,ovl::GpuProfiler::DrawKind::Artwork);}p.End(context);
 context->Flush();for(unsigned i=0;i<2000&&completed()<2;++i){p.PollReady(context);Sleep(1);}
 check(completed()==2&&p.detailDrops==1&&p.drawTotal.Get().total==1,"bounded detail overflow drops subgroup sample instead of reporting partial timing as complete");
 p.SetEnabled(false);check(!p.Enabled(),"profile can stop without rendering changes");return failures;
}
