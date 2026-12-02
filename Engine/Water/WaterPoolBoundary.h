// Optional footprint owners remain retained beside their prepared result.
#pragma once
#include "Water/WaterBoundary.h"
namespace TerraEngine::Water
{
	struct WaterPoolFootprintOverride
	{
		WaterResourceIdentity identity{};
		WaterRing outer;
		std::vector<WaterRing> cutouts;
	};
	struct WaterPoolBoundaryResult
	{
		WaterBoundaryPreparationResult geometry;
		std::shared_ptr<const WaterPoolFootprintOverride> retainedFootprint;
		[[nodiscard]] bool Succeeded() const noexcept { return geometry.Succeeded(); }
	};
	[[nodiscard]] TERRAENGINE_API WaterPoolBoundaryResult PreparePoolBoundary(const WaterBoundaryInput& input,
		const Scene::WorldPosition& anchor,std::shared_ptr<const WaterPoolFootprintOverride> footprint = {});
	// Conservative grid faces are disconnected whenever they cross/touch a wall
	// away from their endpoints. Uncertain floating-point crossings block flux;
	// they never turn dry cutouts into a path for the ripple solver.
	[[nodiscard]] TERRAENGINE_API bool WaterPoolSegmentStaysWet(const WaterPreparedBoundary& boundary,glm::dvec2 a,glm::dvec2 b) noexcept;
}
