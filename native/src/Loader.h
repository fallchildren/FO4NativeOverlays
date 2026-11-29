// Loads overlay definitions from disk.
//
// Definitions live under Data/NativeOverlays/<name>/<name>.json. Textures are
// resolved relative to the JSON file's directory, so a mod can ship a folder
// and be dropped in without touching a shared config.

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "Overlay.h"

namespace ovl
{
	struct LoadResult
	{
		std::vector<OverlayDefinition> definitions;
		int filesRead{ 0 };
		int failures{ 0 };
	};

	// Scans `baseDir` recursively for *.json and parses each one. Never throws;
	// failures are logged and counted.
	LoadResult LoadDefinitions(const std::filesystem::path& baseDir);

	// Default search root, relative to the game's working directory.
	std::filesystem::path DefaultDefinitionRoot();
}
