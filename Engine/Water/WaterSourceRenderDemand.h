// Shared source eligibility for graph declaration and native recording.
#pragma once
#include "Water/WaterSourceRuntime.h"
#include <algorithm>

namespace TerraEngine::Water
{
	// Pending rows can retain internal parcels for a subsequent provider step.
	// Only this exact completed surface publication can commission a draw.
	[[nodiscard]] inline bool IsRenderableWaterSourceRow(const WaterSurfaceState& water,
		const WaterSourceStepRow& row) noexcept
	{
		return (row.status == WaterSourceRuntimeReason::None || row.status == WaterSourceRuntimeReason::Retired)
			&& row.state && row.source.scene == water.sceneGeneration
			&& row.state->lastStep.waterEpoch == water.time.epoch && row.state->lastStep.waterTick == water.time.tick
			&& (!row.state->parcels.empty() || !row.impacts.empty());
	}

	[[nodiscard]] inline bool HasWaterSourceRenderDemand(const WaterPublication& publication) noexcept
	{
		if (!publication.current || !publication.sources || publication.sources->water != publication.current)
			return false;

		return std::any_of(publication.sources->rows.begin(), publication.sources->rows.end(),
			[&](const auto& row) { return IsRenderableWaterSourceRow(*publication.current, row); });
	}
}
