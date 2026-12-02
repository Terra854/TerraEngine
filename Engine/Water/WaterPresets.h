// Pool defaults are copied authoring values; constructing them changes no scene.
#pragma once
#include "Water/WaterBoundary.h"
namespace TerraEngine::Water
{
	enum class WaterPoolReferenceSize : std::uint8_t { Plunge, Swimming };
	struct WaterPoolStillProfile
	{
		bool ambientWavesEnabled = false;
		bool windRipplesEnabled = false;
		glm::dvec2 meanCurrentMetresPerSecond{0.0};
	};
	struct WaterPoolPresetDefaults
	{
		WaterBoundaryInput boundary;
		WaterPoolStillProfile motion;
	};
	[[nodiscard]] TERRAENGINE_API WaterPoolPresetDefaults MakeWaterPoolDefaults(WaterPoolReferenceSize size);
}
