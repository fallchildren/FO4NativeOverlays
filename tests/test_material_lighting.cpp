// Portable packing/projection checks, not GPU or gameplay evidence.
#include "../native/src/MaterialLighting.h"
#include "../native/src/MaterialDiagnostics.h"
#include <cstdio>
#include <cstring>
#include <limits>

int main() {
    using namespace ovl;
    unsigned checks=0,failures=0;
    const auto check=[&](bool ok,const char* name){++checks;if(!ok){++failures;std::printf("FAIL: %s\n",name);}};
    constexpr std::size_t mib=1024*1024,limit=256*mib;
    check(!MaterialSceneMustYield(202*mib,10*mib,limit),"optional snapshot does not cause needless eviction");
    check(MaterialSceneMustYield(244*mib,32*mib,limit),"4K first optical copy evicts optional reflection before budget failure");
    check(!MaterialSceneMustYield(202*mib,32*mib,limit),"optics fit after optional reflection yields");
    check(MaterialSceneMustYield(244*mib,20*mib,limit),"new DDS upload has priority over reflection too");
    check(!MaterialSceneMustYield(231522372,1920u*1080u*4u,limit),"brow atlas required DDS plus 1080p optics fit tracked budget");
    check(!MaterialSceneMustYield(231522372+1920u*1080u*4u,11059200u,limit),"brow atlas plus 1080p optics and optional scene fit tracked budget");
    check(MaterialSceneMustYield(231522372+44236800u,3840u*2160u*4u,limit),"4K optional reflection yields to optics with brow atlas");
    check(!MaterialSceneMustYield(231522372,3840u*2160u*4u,limit),"4K optics still fit after optional reflection yields");
    check(!MaterialSceneMustYield(limit,0,limit),"exact budget with no request is retained");
    check(MaterialSceneMustYield(limit,1,limit),"first over-budget byte requests eviction");
    check(MaterialSceneMustYield(limit+1,0,limit),"already over-budget subtraction cannot underflow");
    check(MaterialSceneMustYield(1,std::numeric_limits<std::size_t>::max(),limit),"huge request cannot wrap into a fit");
    ShaderQuadConstants q{};q.surface[0]=1;q.tint[0]=.1f;q.tint[1]=.2f;q.tint[2]=.3f;
    const float manual[3]{.7f,1.1f,.2f};
    ConfigureMaterialLighting(q,manual,false);
    check(q.wet[0]==.7f && q.wet[1]==1.1f && q.wet[2]==.2f && q.wet[3]==1,"manual RGB packed independently of fallback actor gain");
    check(q.tint[0]==.1f && q.tint[1]==.2f && q.tint[2]==.3f,"fallback tint retained");
    check(q.interiorAmbient[3]==0,"definition ambient not an explicit override");
    ConfigureMaterialLighting(q,manual,true);check(q.interiorAmbient[3]==1,"explicit ambient priority packed");
    const float invalid[3]{-1,9,std::numeric_limits<float>::quiet_NaN()};
    ConfigureMaterialLighting(q,invalid,false);check(q.wet[0]==0 && q.wet[1]==4 && q.wet[2]==0,"invalid manual gains bounded");
    const float rows[3][3]{{0,1,0},{0,0,1},{1,0,0}};
    float clip[4][4]{{1.2f,0,0,999},{0,0,2.1f,-100},{0,1.01f,0,-1},{0,1,0,100}};
    auto p=BuildMaterialProjection(rows,clip);
    check(p.valid && p.scale[0]==1.2f && p.scale[1]==2.1f,"non-symmetric camera projection with translation ignored");
    clip[0][1]=.2f;clip[1][1]=-.1f;p=BuildMaterialProjection(rows,clip);
    check(p.valid && p.offset[0]==.2f && p.offset[1]==-.1f,"off-centre projection preserved");
    ConfigureMaterialScene(q,p,1920,1080,true);
    check(q.scene[2]==1 && q.glass[0]==0 && q.glass[1]==1.2f && q.glass[2]==2.1f && q.glass[3]==.2f && q.scene[3]==-.1f,"linear scene/projection use existing components without enabling glass");
    ConfigureMaterialScene(q,p,1920,1080,false);check(q.scene[2]==2,"encoded source distinguished");
    auto cameraOnly=q;cameraOnly.scene[2]=0;
    ConfigureMaterialView(cameraOnly,p);
    check(cameraOnly.wet[3]==2 && cameraOnly.glass[1]==1.2f && cameraOnly.glass[2]==2.1f,"perspective camera uses existing normal-lit metadata");
    check(cameraOnly.scene[2]==0 && cameraOnly.tint[0]==q.tint[0],"perspective view neither needs a scene copy nor rewrites actor fallback");
    auto untouched=cameraOnly;ConfigureMaterialView(cameraOnly,{});
    check(std::memcmp(&cameraOnly,&untouched,sizeof(cameraOnly))==0,"missing camera retains parallel-compatible constants");
    constexpr float aspect=16.f/9.f;
    const float ref=1.f/std::tan(80.f*3.14159265358979323846f/360.f);
    MaterialProjection hip{{ref,ref*aspect},{0,0},true},ads{{ref*2,ref*aspect*2},{0,0},true};
    const float rest[4]{-1.13f,-1.13f,2.26f,2.26f};float rect[4];
    std::memcpy(rect,rest,sizeof(rect));
    check(ApplyCameraFovProjection(hip,80,aspect,rect)==1 && std::memcmp(rect,rest,sizeof(rect))==0,"resting reference is byte-identical");
    check(std::abs(ApplyCameraFovProjection(ads,80,aspect,rect)-2)<1e-6f && std::abs(rect[0]+2.26f)<1e-6f && std::abs(rect[2]-4.52f)<1e-6f,"aiming projection magnifies and crops, never fades");
    std::memcpy(rect,rest,sizeof(rect));
    check(ApplyCameraFovProjection(ads,0,aspect,rect)==1 && std::memcmp(rect,rest,sizeof(rect))==0,"ordinary HUD definitions stay screen-locked");
    check(ApplyCameraFovProjection(hip,80,aspect,rect)==1 && std::memcmp(rect,rest,sizeof(rect))==0,"release returns exactly to rest without learned zoom state");
    auto offCentre=ads;offCentre.offset[0]=.1f;offCentre.offset[1]=-.2f;
    float atCentre[4]{.1f,.2f,.4f,.3f};ApplyCameraFovProjection(offCentre,80,aspect,atCentre);
    check(std::abs(atCentre[0]-.1f)<1e-6f && std::abs(atCentre[1]-.2f)<1e-6f,"optical centre uses opposite clip/rect Y signs");
    check(std::abs(atCentre[2]-.8f)<1e-6f && std::abs(atCentre[3]-.6f)<1e-6f,"one uniform scale keeps all helmet/glass layers aligned");
    auto wide=hip;wide.scale[0]*=.8f;wide.scale[1]*=.8f;
    check(ApplyCameraFovProjection(wide,80,aspect,rect)==1 && std::memcmp(rect,rest,sizeof(rect))==0,"wider FOV cannot expose unauthored outer edges");
    check(ApplyCameraFovProjection({},80,aspect,rect)==1 && std::memcmp(rect,rest,sizeof(rect))==0,"missing projection is neutral");
    auto malformed=ads;malformed.scale[1]*=1.2f;
    check(ApplyCameraFovProjection(malformed,80,aspect,rect)==1,"cross-aspect projection does not distort the helmet");
    malformed=ads;malformed.scale[0]=std::numeric_limits<float>::quiet_NaN();
    check(ApplyCameraFovProjection(malformed,80,aspect,rect)==1,"nonfinite projection cannot poison vertices");
    check(ApplyCameraFovProjection(ads,std::numeric_limits<float>::infinity(),aspect,rect)==1,"nonfinite reference rejected");
    check(ApplyCameraFovProjection(ads,80,0,rect)==1,"zero viewport rejected");
    check(ApplyCameraFovProjection(ads,19,aspect,rect)==1 && ApplyCameraFovProjection(ads,161,aspect,rect)==1,"reference bounds enforced outside parser too");
    auto saved=q;ConfigureMaterialScene(q,{},1920,1080,true);check(std::memcmp(&q,&saved,sizeof(q))==0,"invalid projection not packed");
    ConfigureMaterialScene(q,p,0,1080,true);check(std::memcmp(&q,&saved,sizeof(q))==0,"zero-size scene not packed");
    clip[3][1]=0;check(!BuildMaterialProjection(rows,clip).valid,"orthographic rejected");clip[3][1]=1;
    clip[0][0]=-1.2f;check(!BuildMaterialProjection(rows,clip).valid,"mirrored projection rejected");clip[0][0]=1.2f;
    clip[0][2]=.1f;check(!BuildMaterialProjection(rows,clip).valid,"cross-coupled projection rejected");clip[0][2]=0;
    clip[3][0]=.1f;check(!BuildMaterialProjection(rows,clip).valid,"sideways perspective denominator rejected");clip[3][0]=0;
    clip[0][1]=1;check(!BuildMaterialProjection(rows,clip).valid,"extreme projection offset rejected");clip[0][1]=.2f;
    clip[0][3]=std::numeric_limits<float>::infinity();check(!BuildMaterialProjection(rows,clip).valid,"nonfinite matrix rejected");
    for(bool glass:{false,true}) {
        q={};q.surface[0]=glass?1:0;q.glass[0]=glass?1:0;q.wet[0]=7;q.scene[3]=1.777f;saved=q;
        ConfigureMaterialLighting(q,manual,true);ConfigureMaterialView(q,p);ConfigureMaterialScene(q,p,1920,1080,true);
        check(std::memcmp(&q,&saved,sizeof(q))==0,glass?"glass/rain constants untouched":"unlit constants untouched");
    }
    MaterialDiagnosticControl c;c.enabled=true;std::memcpy(c.owner.data(),"fixture",8);
    for(unsigned mode=0;mode<10;++mode)for(unsigned source=0;source<8;++source) {
        c.mode=mode;c.source=source;
        check(MaterialSceneRequested(c,"fixture")==((source<2)&&(mode==0 || mode==6 || mode==8)),"diagnostic capture is limited to modes using engine indirect specular");
        check(MaterialSceneRequested(c,"other"),"diagnostic owner isolation does not suppress other materials");
    }
    c.enabled=false;check(MaterialSceneRequested(c,"fixture"),"default response not diagnostic opt-in");
    std::printf("%u checks, %u failures\n",checks,failures);return failures?1:0;
}
