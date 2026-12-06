#pragma once
#include "Overlay.h"
#include <filesystem>
#include <algorithm>
#include <fstream>

namespace ovl
{
// Bounded synchronous reader used by initial caller-thread creation and by the
// CPU-only definition worker for reload. Never call this from the draw path.
inline bool ReadDefinitionFile(const std::string &path, OverlayDefinition &definition, std::string &error)
{
	definition = {};
	error.clear();
	try
	{
		if (path.empty() || path.size() > 4096 ||
			std::any_of(path.begin(), path.end(), [](unsigned char c) { return c < 32; }))
		{
			error = "definition path must be nonempty, bounded and without control characters";
			return false;
		}
		std::error_code ec;
		const auto stamp = std::filesystem::last_write_time(path, ec);
		if (ec)
		{
			error = "cannot stat definition: " + ec.message();
			return false;
		}
		const auto size = std::filesystem::file_size(path, ec);
		if (ec || !size || size > kMaxDefinitionBytes)
		{
			error = "definition file size outside 1 byte..1 MiB";
			return false;
		}
		std::ifstream file(path, std::ios::binary);
		if (!file)
		{
			error = "cannot open definition";
			return false;
		}
		std::string text(static_cast<std::size_t>(size), '\0');
		if (!file.read(text.data(), static_cast<std::streamsize>(size)) || file.peek() != std::char_traits<char>::eof())
		{
			error = "definition changed size or short read";
			return false;
		}
		const auto after = std::filesystem::last_write_time(path, ec);
		if (ec || after != stamp)
		{
			error = "definition changed during read";
			return false;
		}
		if (!ParseOverlay(text, definition, error))
		{
			definition = {};
			return false;
		}
		const auto source = std::filesystem::path(path).lexically_normal();
		definition.sourcePath = source.generic_string();
		if (definition.name.empty())
			definition.name = source.stem().string();
		for (auto &l : definition.layers)
			for (auto *name : {&l.texture, &l.normalMap, &l.materialMap, &l.glass.dropletsMap, &l.glass.rivuletsMap, &l.blood.flowMap, &l.blood.flowMask})
				if (!name->empty())
					*name = (source.parent_path() / std::filesystem::path(*name)).lexically_normal().string();
		return true;
	}
	catch (const std::exception &e)
	{
		definition = {};
		error = e.what();
		return false;
	}
}
} // namespace ovl
