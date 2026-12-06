#include "../native/src/Overlay.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
namespace {
unsigned checks{};
void Check(bool ok,const char* text) {
    ++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",text);std::exit(1);}
}
std::string Document(const std::string& config,const std::string& fields=
    "\"lighting\":true,\"normalMap\":\"normal.dds\",\"materialMap\":\"material.dds\"") {
    return "{\"layers\":[{\"texture\":\"lens.dds\",\"glass\":{}},{\"texture\":\"rim.dds\","+
        fields+",\"nightVisionGlow\":"+config+"}]}";
}
bool Parse(const std::string& text,ovl::OverlayDefinition& definition) {
    std::string error;return ovl::ParseOverlay(text,definition,error);
}
bool Near(float a,float b){return std::abs(a-b)<1e-5f;}
}
int main() {
    ovl::OverlayDefinition definition;
    Check(Parse("{\"layers\":[{\"texture\":\"rim.dds\"}]}",definition),"legacy definition accepted");
    Check(definition.layers[0].nightVisionGlow.strength==0.f,"absent configuration is exactly disabled");
    Check(Parse(Document("{}"),definition),"valid receiver accepts default glow");
    const auto config=definition.layers[1].nightVisionGlow;
    Check(Near(config.strength,.75f)&&Near(config.radius,.35f)&&Near(config.specular,.03f),"bounded default settings");
    Check(Parse(Document("{\"strength\":0,\"specular\":0,\"sourceCenters\":[[0.3,0.4],[0.7,0.6]]}"),definition),"zero gain and custom source positions accepted");
    Check(Near(definition.layers[1].nightVisionGlow.sourceCenters[1][1],.6f),"source positions parsed");
    for(const auto* bad:{"null","false","[]","{\"strength\":-1}","{\"strength\":4.01}",
        "{\"strength\":\"yes\"}","{\"radius\":0}","{\"radius\":1.01}","{\"specular\":0.16}",
        "{\"sourceCenters\":[[0.5,0.5]]}","{\"sourceCenters\":[[0.5,0.5],[1.1,0.5]]}",
        "{\"sourceCenters\":[[0.5,0.5],[1e100,0.5]]}"})
        Check(!Parse(Document(bad),definition),"invalid config rejected");
    Check(!Parse(Document("{}","\"normalMap\":\"normal.dds\",\"materialMap\":\"material.dds\""),definition),"unlit receiver rejected");
    Check(!Parse(Document("{}","\"lighting\":true,\"normalMap\":\"normal.dds\""),definition),"missing material map rejected");
    Check(!Parse(Document("{}","\"lighting\":true,\"normalMap\":\"normal.dds\",\"materialMap\":\"material.dds\",\"blend\":\"additive\""),definition),"additive receiver rejected");
    Check(!Parse("{\"layers\":[{\"texture\":\"rim.dds\",\"lighting\":true,\"normalMap\":\"n.dds\",\"materialMap\":\"m.dds\",\"nightVisionGlow\":{}}]}",definition),"owner must supply first glass layer");
    Check(Parse(R"({"nightVisionTone":"reference","layers":[{"texture":"lens.dds","glass":{}}]})",definition)&&definition.referenceNightVisionTone,"reference tone is a supported packaged preset");
    Check(Parse(R"({"nightVisionTone":"legacy","layers":[{"texture":"lens.dds","glass":{}}]})",definition)&&!definition.referenceNightVisionTone,"explicit legacy profile remains available");
    Check(Parse(R"({"layers":[{"texture":"lens.dds","glass":{}}]})",definition)&&!definition.referenceNightVisionTone,"missing preset preserves legacy behavior");
    for(auto invalid:{"true","null","\"wrong\""})Check(!Parse(std::string("{\"nightVisionTone\":")+invalid+",\"layers\":[{\"texture\":\"lens.dds\",\"glass\":{}}]}",definition),"invalid tone presets fail validation");
    const auto HaloDocument=[](const std::string& value){return "{\"layers\":[{\"texture\":\"lens.dds\",\"glass\":{},\"nightVisionHalation\":"+value+"}]}";};
    Check(Parse(HaloDocument("{}"),definition)&&Near(definition.layers[0].nightVisionHalation.strength,.25f),"glass opts into bounded optical halo");
    Check(Parse(HaloDocument("{\"strength\":0}"),definition)&&definition.layers[0].nightVisionHalation.strength==0,"zero halo strength disables composite");
    for(const auto* bad:{"null","false","{\"strength\":2.1}","{\"radius\":0}","{\"threshold\":-1}","{\"knee\":0}","{\"typo\":1}"})Check(!Parse(HaloDocument(bad),definition),"invalid halo configuration rejected");
    Check(!Parse("{\"layers\":[{\"texture\":\"rim.dds\",\"nightVisionHalation\":{}}]}",definition),"halo belongs on the aperture, not structural artwork");
    ovl::Layer aperture;aperture.glass.enabled=true;
    aperture.glass.dropletsMap="droplets.dds";aperture.glass.rivuletsMap="rivulets.dds";
    Check(!ovl::OccludesNightVisionSource(aperture),"rain-enabled aperture must not occlude its own emission");
    aperture.normalMap="explicit-glass-normal.dds";
    Check(!ovl::OccludesNightVisionSource(aperture),"glass is excluded even when it also declares normals");
    ovl::Layer structural;structural.normalMap="normal.dds";
    Check(ovl::OccludesNightVisionSource(structural),"structural material still masks covered world pixels");
    structural.blend=ovl::Blend::Additive;
    Check(!ovl::OccludesNightVisionSource(structural),"additive material cannot remove source energy");
    Check(!ovl::OccludesNightVisionSource(ovl::Layer{}),"unmapped artwork retains prior nonstructural policy");
    ovl::ShaderQuadConstants q{};
    q.rect[0]=q.rect[1]=-1.f;q.rect[2]=q.rect[3]=2.f;
    q.uvScale[0]=q.uvScale[1]=1.f;q.transform[1]=2.f;
    auto uv=ovl::GlowSourceScreenUV(q,{.35f,.2f});
    Check(Near(uv[0],.35f)&&Near(uv[1],.2f),"source follows unrotated glass coordinates");
    q.rect[0]+=.2f;q.rect[1]-=.1f;
    uv=ovl::GlowSourceScreenUV(q,{.35f,.2f});
    Check(Near(uv[0],.45f)&&Near(uv[1],.15f),"source follows glass motion");
    q.rect[0]=q.rect[1]=-1.f;q.transform[0]=1.57079632679f;
    uv=ovl::GlowSourceScreenUV(q,{.6f,.5f});
    Check(Near(uv[0],.5f)&&Near(uv[1],.3f),"source roll uses pixel-proportional aspect like VSMain");
    q.transform[0]=0.f;q.rect[0]=q.rect[1]=-2.f;q.rect[2]=q.rect[3]=4.f;
    uv=ovl::GlowSourceScreenUV(q,{.6f,.5f});
    Check(Near(uv[0],.7f)&&Near(uv[1],.5f),"source follows overscan/FOV geometry");
    Check(sizeof(ovl::ShaderNightVisionGlowConstants)==64&&sizeof(ovl::ShaderQuadConstants)==272,"independent constant ABI preserves Quad");
    std::printf("night vision glow: %u checks, 0 failures\n",checks);
}
