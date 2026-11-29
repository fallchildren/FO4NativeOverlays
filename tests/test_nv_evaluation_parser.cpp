#include "../native/src/NightVisionEvaluation.h"
#include <cstdio>
int main(){
  std::vector<ovl::NVEvalSourceSpec> v;int f=0,c=0;
  auto T=[&](bool ok,const char* w){++c;if(!ok){++f;std::printf("FAIL %s\n",w);}};
  T(ovl::ParseNVEvalSources("Tactical Night Vision.esp|C03\n",v)&&v.size()==1&&v[0].plugin=="Tactical Night Vision.esp"&&v[0].localID==0xC03,"plugin|local accepted");
  T(ovl::ParseNVEvalSources("# comment\r\nFallout4.esl|abc\r\n",v)&&v.size()==1&&v[0].localID==0xabc,"CRLF and comment accepted");
  T(ovl::ParseNVEvalSources("Tactical Night Vision.esp|C03  # Red loop\n",v)&&v.size()==1&&v[0].localID==0xC03,"trailing inline comment accepted");
  T(ovl::ParseNVEvalSources("a.esp|10\t#tab comment\r\n",v)&&v.size()==1&&v[0].localID==0x10,"tab-separated inline comment accepted");
  T(ovl::ParseNVEvalSources("a.esp|1#no-space\n",v)&&v.size()==1,"comment without space accepted");
  T(!ovl::ParseNVEvalSources("a.esp|#only comment\n",v),"empty identity before comment rejected");
  T(ovl::ParseNVEvalSources("",v)&&v.empty(),"empty list accepted");
  T(!ovl::ParseNVEvalSources("Tactical Night Vision.esp|C03\nbadline\n",v),"missing separator rejected");
  T(!ovl::ParseNVEvalSources("noext|1\n",v),"non-plugin extension rejected");
  T(!ovl::ParseNVEvalSources("a.esp|zz\n",v),"invalid hex rejected");
  T(!ovl::ParseNVEvalSources("a.esp|0\n",v),"zero local ID rejected");
  T(!ovl::ParseNVEvalSources("a.esp|1000000\n",v),"over-24-bit local ID rejected");
  T(!ovl::ParseNVEvalSources("a.esp|1|x\n",v),"extra separators rejected");
  T(!ovl::ParseNVEvalSources("../a.esp|1\n",v),"path separators rejected");
  T(ovl::NVEvalRequested("evaluate\n")&&!ovl::NVEvalRequested("Evaluate\n")&&!ovl::NVEvalRequested("evaluate\n\n"),"exact opt-in text");
  std::string many;for(int i=0;i<65;++i)many+="a.esp|"+std::to_string(i+1)+"\n";
  T(!ovl::ParseNVEvalSources(many,v),"source count bounded");
  ovl::NVEvalSample s{};s.duration=1;T(ovl::NVEvalFinite(s),"finite sample accepted");
  s.mod[19]=NAN;T(!ovl::NVEvalFinite(s),"nonfinite evaluated block rejected");
  std::printf("nv eval parser: %d checks, %d failures\n",c,f);return f!=0;
}
