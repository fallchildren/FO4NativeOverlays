#pragma once
#include "RuntimePaths.h"
#include <filesystem>
#include <string>

namespace ovl {
struct RuntimeSettings {
	bool engineLighting{true};
	bool nightVision{true};
	bool diagnostics{false};
};
inline constexpr const char* kSettingsPath=paths::settings;
// Startup-only configuration. Missing file uses defaults; invalid/unreadable
// settings fail closed to authored lighting and original NV, with an error.
bool ParseRuntimeSettings(const std::string& text, RuntimeSettings& out, std::string& error);
bool LoadRuntimeSettings(const std::filesystem::path& path, std::string& error);
RuntimeSettings GetRuntimeSettings() noexcept;
}
