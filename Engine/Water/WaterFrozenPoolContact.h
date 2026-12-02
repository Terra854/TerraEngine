// Frozen retained-root contact partitioning. This does not interpolate Water
// in time or broaden the native provider's translation proof.
#pragma once
#include "Water/WaterStillPoolSweep.h"
#include "Water/WaterDisturbance.h"
namespace TerraEngine::Water
{
	struct FrozenPoolContactPartition
	{
		WaterPoolSweepReason reason=WaterPoolSweepReason::Invalid;
		std::vector<double> cuts;
	};
	FrozenPoolContactPartition PrepareFrozenPoolContactPartition(
		std::shared_ptr<const WaterSurfaceState>,const WaterPreparedBody&,
		const Scene::WorldPosition& from,const Scene::WorldPosition& to,
		double halfThickness,double hysteresis,const WaterPoolSweepResult& footprint);
	// The immutable field, actual body and prewarmed controls must be the same
	// owners used by the contact classifier and next solver slot.
	bool MatchesFrozenPoolContactResources(std::shared_ptr<const WaterSurfaceState>,
		const WaterPreparedBody&,const WaterBodyDisturbanceState*,
		const std::shared_ptr<const WaterPoolPreparedResources>&);
}
