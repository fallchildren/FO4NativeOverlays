#include "Loader.h"

#include "REX/LOG.h"

#include "DefinitionIO.h"

namespace ovl
{
	std::filesystem::path DefaultDefinitionRoot()
	{
		return std::filesystem::path("Data") / "NativeOverlays";
	}

	LoadResult LoadDefinitions(const std::filesystem::path& baseDir)
	{
		LoadResult result;

		std::error_code ec;
		if (!std::filesystem::exists(baseDir, ec)) {
			REX::WARN("overlay directory '{}' does not exist", baseDir.string());
			return result;
		}

		for (const auto& entry : std::filesystem::recursive_directory_iterator(baseDir, ec)) {
			if (ec) {
				break;
			}
			if (!entry.is_regular_file()) {
				continue;
			}
			if (entry.path().extension() != ".json") {
				continue;
			}

			OverlayDefinition definition;
			std::string error;
			++result.filesRead;
			if (!ReadDefinitionFile(entry.path().string(), definition, error)) {
				REX::ERROR("'{}': {}", entry.path().string(), error);
				++result.failures;
				continue;
			}

			REX::INFO("loaded '{}' ({} layer(s))", definition.name, definition.layers.size());
			result.definitions.push_back(std::move(definition));
		}

		REX::INFO("{} file(s), {} failure(s), {} overlay(s) ready",
			result.filesRead, result.failures, result.definitions.size());
		return result;
	}
}
