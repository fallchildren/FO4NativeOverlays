// Portable material-format contract; shading itself is tested by real D3D HLSL.
#include "../native/src/Material.h"
#include "../native/src/DirectionalVisibility.h"
#include <cstdio>
#include <initializer_list>

int main() {
    unsigned failures=0,checks=0;
    const auto check=[&](bool ok,const char* message) {
        ++checks;if(!ok){++failures;std::printf("FAIL: %s\n",message);}
    };
    for(unsigned format : {2u,10u,11u,24u,28u,74u,77u,87u,98u})
        check(ovl::MaterialChannelLayout(format)==3,"linear RGBA carries metallic B and visibility A");
    for(unsigned format : {6u,16u,26u,34u,35u,49u,71u,83u,88u})
        check(ovl::MaterialChannelLayout(format)==1,"RG/RGB keeps neutral metallic/AO fallback");
    for(unsigned format : {0u,29u,61u,72u,75u,78u,80u,81u,84u,91u,99u,0xffffffffu})
        check(ovl::MaterialChannelLayout(format)==0,"single/signed/sRGB/unknown is never extended material data");
    ovl::ShaderQuadConstants q{};q.surface[0]=q.surface[3]=1;q.params[3]=3;q.scene[2]=1;q.wet[3]=2;
    auto old=q;ovl::DirectionalVisibility dv;
    ovl::ConfigureDirectionalVisibility(q,dv);check(std::memcmp(&old,&q,sizeof(q))==0,"missing geometry leaves Quad exactly unchanged");
    dv.enabled=true;dv.roi[0]=.28f;dv.roi[2]=.42f;dv.roi[3]=.13f;
    check(ovl::DirectionalVisibilityROIValid(dv.roi),"ordered finite geometry ROI valid");
    ovl::ConfigureDirectionalVisibility(q,dv);
    check(q.params[3]==7 && q.keyDirection[3]==.28f && q.fillColor[3]==.13f,"geometry flag and source UV ROI occupy unused material fields");
    check(q.scene[2]==old.scene[2] && q.wet[3]==old.wet[3] && sizeof(q)==288,"scene/view and Quad288 survive geometry packing");
    for(int type=0;type<3;++type){q=old;if(type==0)q.surface[0]=0;if(type==1)q.surface[3]=0;if(type==2)q.glass[0]=1;auto before=q;ovl::ConfigureDirectionalVisibility(q,dv);check(std::memcmp(&before,&q,sizeof(q))==0,"geometry never repurposes unlit/missing material/glass fields");}
    check(ovl::DirectionalAtlasBindingValid(false,false)&&ovl::DirectionalAtlasBindingValid(true,true)&&!ovl::DirectionalAtlasBindingValid(false,true)&&!ovl::DirectionalAtlasBindingValid(true,false),"tagged and ordinary material bindings cannot be confused");
    std::vector<std::uint8_t> header(148);auto put=[&](size_t at,unsigned value){std::memcpy(header.data()+at,&value,4);};
    unsigned values[]={ovl::kDirectionalAtlasMagic,1,2560,1440,256,144,2,64,8,2080,1184};
    for(unsigned i=0;i<11;++i)put(32+i*4,values[i]);
    put(84,0x30315844);put(128,28);
    check(ovl::DirectionalAtlasHeaderValid(header,2560,2880,12),"atlas ABI validates format, original rectangle, gutters and all mips");
    for(size_t field:{36u,40u,44u,48u,52u,56u,60u,64u,68u,72u,84u,128u}){auto copy=header;put(field,999);check(!ovl::DirectionalAtlasHeaderValid(header,2560,2880,12),"malformed atlas header rejected");header=copy;}
    check(!ovl::DirectionalAtlasHeaderValid(header,2560,2880,1),"missing atlas mip chain rejected");
    dv.heightShadow=true;dv.sourceSizeMetres[0]=.347f;dv.sourceSizeMetres[1]=.195f;
    q=old;ovl::ConfigureDirectionalVisibility(q,dv);
    check(q.params[3]==11 && q.keyDirection[3]==.347f && q.fillDirection[3]==.195f && q.keyColor[3]==.06f && q.fillColor[3]==.032f,"height constants use separate mode and physical scale");
    check(q.scene[2]==old.scene[2] && q.wet[3]==old.wet[3],"height packing preserves view/scene");
    for(bool tagged:{false,true})for(bool height:{false,true})for(bool requested:{false,true})for(bool wantedHeight:{false,true})
        check(ovl::MaterialAtlasBindingValid(tagged,height,requested,wantedHeight)==(tagged==requested && (!tagged || height==wantedHeight)),"ordinary, interval and height modes cannot alias including cache hits");
    unsigned heightValues[]={ovl::kDirectionalAtlasMagic,2,2560,1440,16,8,0,0,0,0,0};
    for(unsigned i=0;i<11;++i)put(32+i*4,heightValues[i]);
    check(ovl::HeightAtlasHeaderValid(header,2560,2880,12),"height header validates");
    check(!ovl::DirectionalAtlasHeaderValid(header,2560,2880,12),"height header cannot bind as interval");
    for(size_t field:{36u,40u,44u,48u,52u,56u,60u,64u,68u,72u,84u,128u}){auto copy=header;put(field,999);check(!ovl::HeightAtlasHeaderValid(header,2560,2880,12),"malformed height header rejected");header=copy;}
    check(!ovl::HeightAtlasHeaderValid(header,2560,2880,1),"height requires full mips");
    std::printf("material: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
