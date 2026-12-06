#pragma once
#include "RuntimePaths.h"
#include <filesystem>
#include <cstdint>
#include <string>

namespace ovl {
struct RuntimeSettings {
	bool engineLighting{true};
	bool nightVision{true};
	bool diagnostics{false};
	bool bloodProbe{false}; // rate-limited hit diagnostics
	std::uint32_t residentBudgetMiB{256}; // 256..1024, startup-only ceiling
	bool lightingReadCache{true}; // validation bounds cached for one capture only
};
inline constexpr const char* kSettingsPath=paths::settings;
// Startup-only configuration. Missing file uses defaults; invalid/unreadable
// settings fail closed to authored lighting and original NV, with an error.
bool ParseRuntimeSettings(const std::string& text, RuntimeSettings& out, std::string& error);
bool LoadRuntimeSettings(const std::filesystem::path& path, std::string& error);
RuntimeSettings GetRuntimeSettings() noexcept;
}
