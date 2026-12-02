// A copied native lookup request. Worker reads never consult live scene state.
#pragma once

#include "Core/Export.h"
#include "Utilities/UUID.h"
#include <cstdint>
#include <filesystem>
#include <string>

namespace TerraEngine::Water
{
	struct WaterShoreDepthRequest
	{
		UUID assetId = EMPTY_UUID;
		std::uint64_t generation = 0;
		std::filesystem::path nativePath;
		std::filesystem::path archivePath;
		std::string logicalPath;
		bool mounted = false;
		std::uint64_t entryHash = 0;
		std::uint64_t entryBytes = 0;

		bool operator==(const WaterShoreDepthRequest&) const = default;
	};
}
