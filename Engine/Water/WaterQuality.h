// Authored cost ceilings are independent of appearance strengths and wave physics.
#pragma once
#include "Core/Export.h"
#include <cstdint>
#include <nlohmann/json_fwd.hpp>
namespace TerraEngine::Water
{
	struct WaterQualitySettings
	{
		// These ceilings fail preparation if exact native geometry does not fit;
		// they never drop boundary triangles or alter the gameplay wave field.
		std::uint32_t waveTriangleBudget=131072;
		std::uint32_t localDisturbanceTriangleBudget=131072;
		bool reflectionEnabled=true,foamEnabled=true,causticsEnabled=true;
		bool operator==(const WaterQualitySettings&) const = default;
	};
	inline constexpr std::uint32_t kMaximumWaterQualityWaveTriangles=1048576;
	inline constexpr std::uint32_t kMaximumWaterQualityDisturbanceTriangles=131072;
	[[nodiscard]] TERRAENGINE_API bool ValidateWaterQuality(const WaterQualitySettings&) noexcept;
	// Invalid/unknown versioned input preserves the complete old destination.
	[[nodiscard]] TERRAENGINE_API bool ReadWaterQuality(WaterQualitySettings&,const nlohmann::json&);
	[[nodiscard]] TERRAENGINE_API nlohmann::json WriteWaterQuality(const WaterQualitySettings&);
}
