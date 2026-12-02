// Validation-only extension of the original native Water witness. These copied
// measurements are not submission/completion or an automatic quality verdict.
#pragma once
#include "WaterVisibleDepthNormalScope.h"
namespace TerraEngine::TestSupport::WaterVisible
{
	// Throws before a GPU cohort is admitted if optional pinned keys are invalid.
	void ValidateCoastMeasurementRequest(const nlohmann::json& scope);
	// Call after CompleteNative has returned the exact fence-owned observation.
	// The enclosing completed artifact remains the native completion authority.
	std::optional<nlohmann::json> DescribeCoastMeasurements(const FrozenScope&,
		const Observation&,const nlohmann::json& nativeToken);
}
