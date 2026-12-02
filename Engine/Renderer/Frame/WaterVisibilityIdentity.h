// Water uses the view's native identity image and its exact retained body root.
#pragma once

#include "Water/WaterTypes.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace TerraEngine::Renderer
{
	enum class VisibilitySurfaceKind : std::uint8_t { Mesh, Water };
	inline constexpr std::uint32_t kWaterVisibilityKeyBit = 0x80000000u;
	inline constexpr std::uint32_t kWaterVisibilitySurfaceTag = 0x57415452u;

	struct WaterVisibilityIdentityRecord
	{
		std::uint32_t index = 0;
		Water::WaterBodyIdentity identity{};
		std::uint64_t componentGeneration = 0;
		std::uint64_t waterEpoch = 0;
		std::shared_ptr<const Water::WaterPreparedBody> prepared;
	};
	using WaterVisibilityIdentityTable = std::vector<WaterVisibilityIdentityRecord>;

	// Keys use the original sealed body index, not the position in a culled
	// view. The one-based payload keeps zero unambiguously unselectable.
	[[nodiscard]] constexpr std::uint32_t WaterVisibilityIndex(std::uint32_t bodyIndex)
	{
		if (bodyIndex >= kWaterVisibilityKeyBit - 1u) return 0u;
		return kWaterVisibilityKeyBit | (bodyIndex + 1u);
	}
}
