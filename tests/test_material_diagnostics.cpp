#include "../native/src/MaterialDiagnostics.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>

int main() {
    using namespace ovl;unsigned checks=0,failures=0;
    const auto check=[&](bool ok,const char* message){++checks;if(!ok){++failures;std::printf("FAIL %s\n",message);}};
    const std::string prefix=R"({"schemaVersion":1,"enabled":true,"owner":"fixture",)";
    MaterialDiagnosticControl control;
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"profile":true})",control)&&control.profile&&!control.enabled,"profiling request is explicit and independent of debug shading");
    check(!ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"profile":2})",control),"profiling request requires a boolean");
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1})",control) && !control.enabled,"absent controls mean normal shading");
    check(control.nvGlow==NVGlowMode::On,"glow default preserves definition opt-in");
    check(!control.sampleNVGlow,"numeric GPU diagnostic defaults off");
    check(!control.nvHalationBoost&&control.HalationGainFor("fixture")==1,"optical diagnostic boost defaults off");
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"owner":"fixture","nvHalationBoost":true})",control) &&
        !control.enabled && control.HalationGainFor("fixture")==16 && control.HalationGainFor("other")==1,"optical boost is explicit owner-scoped and independent of material views");
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"nvHalationBoost":false})",control) && control.HalationGainFor("fixture")==1,"disabling optical boost restores exact production gain");
    check(!control.nvReferenceTone,"world reference tone defaults off");
    check(!control.nvReferenceToneOverride && control.ReferenceToneFor("fixture",true),"missing debug override uses supported preset");
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"owner":"fixture","nvReferenceTone":false})",control) &&
      !control.ReferenceToneFor("fixture",true) && control.ReferenceToneFor("other",true),"explicit false overrides only selected owner's reference preset");
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1})",control) && control.ReferenceToneFor("fixture",true),"removing debug key restores preset instead of disabling it");
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"enabled":false,"owner":"fixture","nvReferenceTone":true})",control) &&
        !control.enabled && control.ReferenceToneFor("fixture") && !control.ReferenceToneFor("another-owner"),"world reference tone independent of debug views, owner-scoped");
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"sampleNVGlow":true})",control) && control.sampleNVGlow,"numeric diagnostic explicitly opt in");
    for(auto mode:{NVGlowMode::Off,NVGlowMode::SourceOnly,NVGlowMode::On}) {
        check(ParseMaterialDiagnosticControl(std::string(R"({"schemaVersion":1,"nvGlow":")")+NVGlowModeName(mode)+"\"}",control) &&
            !control.enabled && control.GlowModeFor("any-owner")==mode,"NV isolation works without enabling material diagnostic views");
    }
    check(ParseMaterialDiagnosticControl(R"({"schemaVersion":1,"owner":"fixture","enabled":false,"nvGlow":"off"})",control) &&
        control.GlowModeFor("fixture")==NVGlowMode::Off && control.GlowModeFor("another-owner")==NVGlowMode::On,"glow isolation is owner scoped");
    for(unsigned mode=0;mode<kMaterialDiagnosticModes.size();++mode) {
        check(ParseMaterialDiagnosticControl(prefix+"\"mode\":\""+std::string(kMaterialDiagnosticModes[mode])+"\"}",control) && control.mode==mode,"all exact diagnostic modes accepted");
    }
    for(unsigned source=0;source<kMaterialDiagnosticSources.size();++source) {
        check(ParseMaterialDiagnosticControl(prefix+"\"source\":\""+std::string(kMaterialDiagnosticSources[source])+"\"}",control) && control.source==source,"all exact light sources accepted");
    }
    for(const auto& bad:{std::string(""),std::string("[]"),std::string("{\"schemaVersion\":2}"),
        std::string("{\"schemaVersion\":1,\"enabled\":true}"),prefix+"\"mode\":\"bogus\"}",
        prefix+"\"source\":\"local-4\"}",prefix+"\"exposureStops\":8.01}",prefix+"\"exposureStops\":1e300}",
        prefix+"\"flatNormals\":1}",prefix+"\"enabledTypo\":true}",prefix+"\"nvGlow\":true}",prefix+"\"nvHalationBoost\":16}",prefix+"\"nvReferenceTone\":1}",prefix+"\"note\":\""+std::string(257,'x')+"\"}",prefix+"\"sampleNVGlow\":1}",prefix+"\"nvGlow\":\"bogus\"}",std::string(4097,'x'),
        std::string("{\"schemaVersion\":1,\"owner\":\"bad\\u0000owner\"}")}) {
        control.enabled=true;
        check(!ParseMaterialDiagnosticControl(bad,control) && !control.enabled,"invalid input fails safe, not last debug state");
    }
    check(ParseMaterialDiagnosticControl(prefix+R"("mode":"direct","source":"local-2","exposureStops":2,"flatNormals":true,"neutralAlbedo":true,"unoccluded":true,"neutralActorGain":true})",control),"combined diagnostic parse");
    ShaderQuadConstants quad{};quad.surface[0]=1;quad.tint[0]=quad.tint[1]=quad.tint[2]=.037f;quad.tint[3]=.63f;
    ShaderEnvironmentConstants env{};env.ambientGain[0]=.8f;const float manual[3]{.9f,.8f,.7f};
    ApplyMaterialDiagnosticConstants(control,"fixture",manual,quad,env);
    check(env.ambientGain[0]==.8f && env.ambientGain[1]==7 && env.ambientGain[2]==103 && env.ambientGain[3]==4,"packed ABI uses only reserved b1 components");
    check(quad.tint[0]==.9f && quad.tint[1]==.8f && quad.tint[2]==.7f && quad.tint[3]==.63f,"neutral actor gain retains manual RGB and alpha");
    const auto unchanged=[&](ShaderQuadConstants q,const char* owner){
        ShaderEnvironmentConstants e{};auto before=q;
        ApplyMaterialDiagnosticConstants(control,owner,manual,q,e);
        return std::memcmp(&q,&before,sizeof(q))==0 && e.ambientGain[1]==0 && e.ambientGain[2]==0 && e.ambientGain[3]==0;
    };
    check(unchanged(quad,"somebody-else"),"unrelated owner untouched");
    auto glass=quad;glass.glass[0]=1;check(unchanged(glass,"fixture"),"glass untouched");
    auto unlit=quad;unlit.surface[0]=0;check(unchanged(unlit,"fixture"),"unlit effects untouched");
    control.directionalVisibilityOff=true;
    {ShaderEnvironmentConstants e{};auto q=quad;ApplyMaterialDiagnosticConstants(control,"fixture",manual,q,e);check(e.ambientGain[2]==111,"geometry A/B uses reserved flag 8 without changing source packing");}
    check(unchanged(glass,"fixture") && unchanged(unlit,"fixture") && unchanged(quad,"somebody-else"),"geometry A/B remains normal-lit and owner-scoped");
    check(ParseMaterialDiagnosticControl(prefix+R"("directionalVisibilityOff":true})",control) && control.directionalVisibilityOff,"ordinary geometry A/B parses");
    check(!ParseMaterialDiagnosticControl(prefix+R"("directionalVisibilityOff":1})",control),"geometry A/B requires boolean");
    check(ParseMaterialDiagnosticControl(prefix+R"("sceneReflectionOff":true,"source":"local-2"})",control)&&control.sceneReflectionOff,"scene-only bypass parses");
    {ShaderEnvironmentConstants e{};auto q=quad;ApplyMaterialDiagnosticConstants(control,"fixture",manual,q,e);check(e.ambientGain[2]==224,"scene bypass bit 128 preserves source local-2 bits");}
    check(!ParseMaterialDiagnosticControl(prefix+R"("sceneReflectionOff":1})",control),"scene bypass requires boolean");
    control.enabled=false;check(unchanged(quad,"fixture"),"disabled control untouched");
    check(sizeof(ShaderQuadConstants)==272 && sizeof(ShaderEnvironmentConstants)==352,"both buffer ABIs unchanged");
    const auto temp=std::filesystem::temp_directory_path()/std::filesystem::path("ovl-material-diag-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(temp);const auto path=temp/"control.json";
    check(ReadMaterialDiagnosticFile(path).status==MaterialDiagnosticStatus::Missing,"missing file normal");
    {std::ofstream file(path);file<<prefix<<R"("mode":"normals"})";}
    auto state=ReadMaterialDiagnosticFile(path);
    check(state.status==MaterialDiagnosticStatus::Ready && state.control.mode==1,"bounded file read");
    MaterialDiagnosticWatcher watcher;check(watcher.Start(path),"worker starts");
    const auto wait=[&](auto predicate){
        for(unsigned i=0;i<100;++i){if(predicate(watcher.Snapshot()))return true;std::this_thread::sleep_for(std::chrono::milliseconds(20));}
        return false;
    };
    check(wait([](auto s){return s.control.mode==1 && s.revision>0;}),"worker publishes without render-thread I/O");
    const auto previousRevision=watcher.Snapshot().revision;
    {std::ofstream file(path);file<<prefix<<R"("mode":"normals","note":"request-second-sample"})";}
    check(wait([&](auto s){return s.status==MaterialDiagnosticStatus::Ready && s.control.mode==1 &&
        std::string(s.control.note.data())=="request-second-sample" && s.revision>previousRevision;}),"changing only note publishes a fresh diagnostic request");
    const auto noted=watcher.Snapshot().control;
    check(ParseMaterialDiagnosticControl(prefix+R"("mode":"normals","note":"request-third-sample"})",control) &&
        control!=noted,"note participates in control comparison");
    {std::ofstream file(path);file<<"invalid";}
    check(wait([](auto s){return s.status==MaterialDiagnosticStatus::Invalid && !s.control.enabled;}),"invalid file clears debug");
    std::filesystem::remove(path);
    check(wait([](auto s){return s.status==MaterialDiagnosticStatus::Missing && !s.control.enabled;}),"deletion restores normal");
    watcher.Stop();check(!watcher.Start(path),"terminal stop cannot reactivate worker");
    {std::ofstream file(path);file<<std::string(4097,' ');}
    check(ReadMaterialDiagnosticFile(path).status==MaterialDiagnosticStatus::Invalid,"oversize input rejected");
    std::filesystem::remove_all(temp);
    std::printf("material diagnostics: %u checks, %u failures\n",checks,failures);return failures?1:0;
}
