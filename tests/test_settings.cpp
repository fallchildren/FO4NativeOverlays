#include "../native/src/Settings.h"
#include <chrono>
#include <fstream>
#include <iostream>

int main() {
	int checks=0,failures=0;
	auto check=[&](bool ok,const char* label){++checks;if(!ok)++failures;std::cout<<(ok?"PASS ":"FAIL ")<<label<<'\n';};
	ovl::RuntimeSettings s;std::string error;
	check(ovl::ParseRuntimeSettings("{}",s,error)&&s.engineLighting&&s.nightVision&&!s.diagnostics,"empty settings use production features on / diagnostics off");
	check(ovl::ParseRuntimeSettings(R"({"schemaVersion":1,"engineLighting":false,"nightVision":false,"diagnostics":true})",s,error)&&!s.engineLighting&&!s.nightVision&&s.diagnostics,"explicit booleans applied independently");
	check(ovl::ParseRuntimeSettings("{ // comment\n\"nightVision\":false }",s,error)&&s.engineLighting&&!s.nightVision&&!s.diagnostics,"comments and partial settings retain defaults");
	for(const auto* bad:{"[]","null","",R"({"schemaVersion":2})",R"({"schemaVersion":"1"})",R"({"diagnostics":1})",R"({"nightVision":"false"})",R"({"engineLighting":null})",R"({"typo":true})"})
		check(!ovl::ParseRuntimeSettings(bad,s,error)&&!error.empty()&&!s.engineLighting&&!s.nightVision&&!s.diagnostics,"invalid settings reject atomically to fail-closed state");
	check(!ovl::ParseRuntimeSettings(std::string(16385,' '),s,error),"oversized config rejected");
	const auto dir=std::filesystem::temp_directory_path()/("native-overlays-settings-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directory(dir);const auto path=dir/"settings.json";
	check(ovl::LoadRuntimeSettings(path,error)&&ovl::GetRuntimeSettings().nightVision&&!ovl::GetRuntimeSettings().diagnostics,"missing file enables normal operation without developer files");
	{std::ofstream f(path);f<<R"({"nightVision":false})";}
	check(ovl::GetRuntimeSettings().nightVision,"file edits do not change startup snapshot implicitly");
	check(ovl::LoadRuntimeSettings(path,error)&&!ovl::GetRuntimeSettings().nightVision&&ovl::GetRuntimeSettings().engineLighting,"startup snapshot loaded");
	{std::ofstream f(path);f<<"broken";}
	check(!ovl::LoadRuntimeSettings(path,error)&&!ovl::GetRuntimeSettings().nightVision&&!ovl::GetRuntimeSettings().engineLighting&&!ovl::GetRuntimeSettings().diagnostics,"bad file restores authored lighting and original NV");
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
	check(ovl::LoadRuntimeSettings(ovl::kSettingsPath,error)&&!ovl::GetRuntimeSettings().nightVision&&ovl::GetRuntimeSettings().engineLighting,"canonical settings win over a competing legacy directory");
	std::filesystem::current_path(cwd);
	std::filesystem::remove_all(dir);
	std::cout<<"settings: "<<checks<<" checks, "<<failures<<" failures\n";
	return failures?1:0;
}
