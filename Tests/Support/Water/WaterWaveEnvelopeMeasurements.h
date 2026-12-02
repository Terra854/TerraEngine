// Optional copied samples of a real retained two-component narrowband field.
#pragma once
#include "Water/WaterSurfaceSampling.h"
#include <nlohmann/json.hpp>
namespace TerraEngine::TestSupport::WaterVisible
{
	void ValidateEnvelopeRequests(const nlohmann::json& coastRequest);
	nlohmann::json DescribeMeasuredEnvelopes(const Water::WaterSurfaceState&,const Water::WaterPreparedBody&,
		const nlohmann::json& coastRequest);
}
