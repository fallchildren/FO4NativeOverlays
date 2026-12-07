#include "Settings.h"
#include "Json.h"
#include <atomic>
#include <fstream>
#include <cmath>

namespace ovl {
namespace {
std::atomic<unsigned> flags{1u|16u|(256u<<16)};
void Store(const RuntimeSettings& s) {
	flags.store((s.engineLighting?1u:0u)|(s.diagnostics?4u:0u)|(s.bloodProbe?8u:0u)|(s.lightingReadCache?16u:0u)|(s.residentBudgetMiB<<16),std::memory_order_release);
}
}
bool ParseRuntimeSettings(const std::string& text, RuntimeSettings& out, std::string& error) {
	out={false,false,false};error.clear();
	if(text.size()>16384) {error="settings exceed 16 KiB";return false;}
	const auto root=json::Value::Parse(text,error);
	if(!error.empty()) return false;
	if(!root.IsObject()) {error="settings must be an object";return false;}
	RuntimeSettings parsed;
	for(const auto& [key,value]:root.AsObject()) {
		if(key=="schemaVersion") {
			if(!value.IsNumber() || value.AsDouble()!=1) {error="settings schemaVersion must be 1";return false;}
			continue;
		}
		if(key=="residentBudgetMiB") {
			if(!value.IsNumber()||!std::isfinite(value.AsDouble())||value.AsDouble()!=std::floor(value.AsDouble())||value.AsDouble()<256||value.AsDouble()>1024) {error="residentBudgetMiB must be an integer in 256..1024";return false;}
			parsed.residentBudgetMiB=static_cast<std::uint32_t>(value.AsDouble());continue;
		}
		// Accept pre-3.0 and candidate settings without letting them change stock NV.
		if(key=="nightVision" || key=="stockNightVisionVisor") {
			if(!value.IsBool()) {error="settings key must be boolean: "+key;return false;}
			continue;
		}
		bool* field=key=="engineLighting"?&parsed.engineLighting:key=="diagnostics"?&parsed.diagnostics:key=="bloodProbe"?&parsed.bloodProbe:key=="lightingReadCache"?&parsed.lightingReadCache:nullptr;
		if(!field) {error="unknown settings key: "+key;return false;}
		if(!value.IsBool()) {error="settings key must be boolean: "+key;return false;}
		*field=value.AsBool();
	}
	out=parsed;return true;
}
bool LoadRuntimeSettings(const std::filesystem::path& path, std::string& error) {
	error.clear();
	RuntimeSettings settings;
	try {
		std::error_code ec;
		const bool exists=std::filesystem::exists(path,ec);
		if(ec) {error="cannot inspect settings: "+ec.message();Store({false,false,false});return false;}
		if(!exists) {Store(settings);return true;}
		std::ifstream f(path,std::ios::binary);
		if(!f) {error="cannot open settings";Store({false,false,false});return false;}
		std::string text(16385,'\0');f.read(text.data(),static_cast<std::streamsize>(text.size()));
		text.resize(static_cast<std::size_t>(f.gcount()));
		if(f.bad()) {error="cannot read settings";Store({false,false,false});return false;}
		if(!ParseRuntimeSettings(text,settings,error)) {Store({false,false,false});return false;}
		Store(settings);return true;
	} catch(const std::exception& e) {
		error=e.what();Store({false,false,false});return false;
	}
}
RuntimeSettings GetRuntimeSettings() noexcept {
	const unsigned value=flags.load(std::memory_order_acquire);
	return {(value&1)!=0,(value&4)!=0,(value&8)!=0,value>>16,(value&16)!=0};
}
}
