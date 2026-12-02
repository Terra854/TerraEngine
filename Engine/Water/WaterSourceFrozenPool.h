// Frozen-time tilted Pool traversal. This is not a moving-Water-time solver.
#pragma once
#include "Water/WaterSource.h"
namespace TerraEngine::Water
{
	struct FrozenPoolSourceBody
	{
		std::shared_ptr<const WaterPreparedBody> body;
		std::shared_ptr<const WaterRippleFrame> frame;
		std::vector<std::int32_t> tileLookup;
	};
	struct FrozenPoolSourceTraversal
	{
		std::shared_ptr<const WaterSurfaceState> water;
		std::vector<FrozenPoolSourceBody> bodies;
	};
	struct FrozenPoolSourcePreparation
	{
		WaterSourceWetStatus status=WaterSourceWetStatus::Invalid;
		std::shared_ptr<const FrozenPoolSourceTraversal> value;
	};
	// Cache validation once per exact retained root, never once per stream point.
	// Supports convex Pool exteriors. The sweep checks wet support only in the
	// traversed bilinear stencils, including clearance from authored cutouts.
	[[nodiscard]] FrozenPoolSourcePreparation PrepareFrozenPoolSourceTraversal(std::shared_ptr<const WaterSurfaceState>);
	// X/Z are linear (gravity.x/z==0); Y may have real ballistic acceleration.
	// Cell/clamp and convex-domain partitions prove a complete finite traversal.
	[[nodiscard]] WaterSourceWetReceipt TraceFrozenPoolSource(const FrozenPoolSourceTraversal&,const WaterSourceSweep&,
		std::uint32_t maximumIntervals=2048,std::uint32_t maximumCandidates=256);
}
