#include "../native/src/Settings.h"
#include "../native/src/ReadRegionCache.h"
#include <chrono>
#include <fstream>
#include <iostream>

int main() {
	int checks=0,failures=0;
	auto check=[&](bool ok,const char* label){++checks;if(!ok)++failures;std::cout<<(ok?"PASS ":"FAIL ")<<label<<'\n';};
	ovl::ReadRegionCache cache;cache.Reset(true);cache.Remember(0x10000,0x1000);
	check(cache.Contains(0x10000,0x1000)&&cache.Contains(0x10fff,1),"read bounds include both exact region edges");
	check(!cache.Contains(0xffff,1)&&!cache.Contains(0x10fff,2)&&!cache.Contains(0x10000,0)&&!cache.Contains(UINTPTR_MAX,2),"cached bounds reject crossing, zero and overflow");
	cache.Reset(true);check(!cache.Contains(0x10000,1),"no positive memory validation survives the next capture");
	cache.Remember(UINTPTR_MAX,2);check(!cache.Contains(UINTPTR_MAX,1),"invalid region cannot enter cache");
	for(unsigned i=0;i<40;++i)cache.Remember(0x20000+i*0x1000,0x100);
	check(!cache.Contains(0x20000,1)&&cache.Contains(0x47000,0x100),"bounded cache evicts old regions without widening rights");
	ovl::RuntimeSettings s;std::string error;
	check(ovl::ParseRuntimeSettings("{}",s,error)&&s.engineLighting&&!s.diagnostics,"empty settings use production features on / diagnostics off");
	check(ovl::ParseRuntimeSettings(R"({"schemaVersion":1,"engineLighting":false,"nightVision":false,"diagnostics":true})",s,error)&&!s.engineLighting&&s.diagnostics,"explicit booleans applied independently");
	check(ovl::ParseRuntimeSettings("{ // comment\n\"nightVision\":false }",s,error)&&s.engineLighting&&!s.diagnostics,"comments and partial settings retain defaults");
	check(!s.bloodProbe,"blood research probe is off unless explicitly enabled");
	check(ovl::ParseRuntimeSettings(R"({"schemaVersion":1,"bloodProbe":true})",s,error)&&s.bloodProbe&&s.engineLighting,"blood probe opt-in does not disturb other settings");
	check(ovl::ParseRuntimeSettings(R"({"residentBudgetMiB":1024,"lightingReadCache":false})",s,error)&&s.residentBudgetMiB==1024&&!s.lightingReadCache&&s.engineLighting,"one GiB ceiling and uncached validation are independent startup settings");
	check(ovl::ParseRuntimeSettings(R"({"nightVision":false,"stockNightVisionVisor":true})",s,error)&&s.engineLighting&&!s.diagnostics,"legacy NV flags are accepted without disturbing current settings");
	check(!ovl::ParseRuntimeSettings(R"({"stockNightVisionVisor":1})",s,error)&&!s.engineLighting,"non-boolean stock visor opt-in fails closed");
	check(ovl::ParseRuntimeSettings("{}",s,error)&&s.residentBudgetMiB==256&&s.lightingReadCache,"new settings default to bounded production configuration");
	for(const auto* badBudget:{"255","1025","256.5","true","\"1024\"","null"})check(!ovl::ParseRuntimeSettings(std::string("{\"residentBudgetMiB\":")+badBudget+"}",s,error)&&s.residentBudgetMiB==256&&!s.engineLighting,"invalid memory budgets reject atomically");
	for(const auto* bad:{"[]","null","",R"({"schemaVersion":2})",R"({"schemaVersion":"1"})",R"({"diagnostics":1})",R"({"nightVision":"false"})",R"({"engineLighting":null})",R"({"typo":true})",R"({"bloodProbe":1})"})
		check(!ovl::ParseRuntimeSettings(bad,s,error)&&!error.empty()&&!s.engineLighting&&!s.diagnostics&&!s.bloodProbe,"invalid settings reject atomically to fail-closed state");
	check(!ovl::ParseRuntimeSettings(std::string(16385,' '),s,error),"oversized config rejected");
	const auto dir=std::filesystem::temp_directory_path()/("native-overlays-settings-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directory(dir);const auto path=dir/"settings.json";
	check(ovl::LoadRuntimeSettings(path,error)&&ovl::GetRuntimeSettings().engineLighting&&!ovl::GetRuntimeSettings().diagnostics,"missing file enables normal operation without developer files");
	{std::ofstream f(path);f<<R"({"nightVision":false,"residentBudgetMiB":1024,"lightingReadCache":false,"stockNightVisionVisor":true})";}
	check(ovl::GetRuntimeSettings().residentBudgetMiB==256,"file edits do not change startup snapshot implicitly");
	check(ovl::LoadRuntimeSettings(path,error)&&ovl::GetRuntimeSettings().engineLighting&&ovl::GetRuntimeSettings().residentBudgetMiB==1024&&!ovl::GetRuntimeSettings().lightingReadCache,"startup snapshot loaded atomically");
	{std::ofstream f(path);f<<"broken";}
	check(!ovl::LoadRuntimeSettings(path,error)&&!ovl::GetRuntimeSettings().engineLighting&&!ovl::GetRuntimeSettings().diagnostics,"bad file restores authored lighting and original NV");
	std::filesystem::remove(path);std::filesystem::create_directory(path);
	check(!ovl::LoadRuntimeSettings(path,error),"directory instead of file rejected");
	check(std::string(ovl::kSettingsPath)=="Data/F4SE/Plugins/NativeOverlays/settings.json","startup settings match archive casing");
	check(std::string(ovl::paths::shader)=="Data/F4SE/Plugins/NativeOverlays/layer.hlsl","shader startup/reload share canonical archive path");
	check(std::string(ovl::paths::nightVisionSources)=="Data/F4SE/Plugins/NativeOverlays/nightvision_sources.txt","optional NV source path uses canonical casing");
	const auto cwd=std::filesystem::current_path();
	std::filesystem::current_path(dir);
	std::filesystem::create_directories("Data/F4SE/Plugins/NativeOverlays");
	std::filesystem::create_directories("Data/f4se/plugins/NativeOverlays");
	{std::ofstream f(ovl::kSettingsPath);f<<R"({"nightVision":false})";}
	{std::ofstream f("Data/f4se/plugins/NativeOverlays/settings.json");f<<"invalid legacy settings";}
	check(ovl::LoadRuntimeSettings(ovl::kSettingsPath,error)&&ovl::GetRuntimeSettings().engineLighting,"canonical settings win over a competing legacy directory");
	std::filesystem::current_path(cwd);
	std::filesystem::remove_all(dir);
	std::cout<<"settings: "<<checks<<" checks, "<<failures<<" failures\n";
	return failures?1:0;
}
