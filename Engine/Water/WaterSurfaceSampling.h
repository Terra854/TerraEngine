// Shared still-water sampling over an immutable, dated water publication.
#pragma once
#include "Water/WaterBoundary.h"
#include "Water/WaterShoreDepth.h"
#include "Water/WaterWaveKernels.h"
#include <optional>

namespace TerraEngine::Water
{
	enum class WaterRippleReason : std::uint8_t;
	enum class WaterRiverReason : std::uint8_t;
	enum class WaterOceanReason : std::uint8_t;
	enum class WaterSampleDomain : std::uint8_t { Surface, Volume };
	struct WaterStillSample
	{
		WaterBodyIdentity identity{};
		WaterTime time{};
		Scene::WorldPosition surfacePosition{};
		glm::dvec3 normal{0.0, 1.0, 0.0};
		glm::dvec3 surfaceVelocityMetresPerSecond{0.0};
		glm::dvec3 meanCurrentMetresPerSecond{0.0};
		double bottomDepthMetres = 0.0;
		WaterDepthSource depthSource = WaterDepthSource::UniformFallback;
		WaterDepthDiagnostic depthDiagnostic = WaterDepthDiagnostic::MissingInput;
		WaterResourceIdentity depthResource{};
		bool depthFromRiverGeometry = false;
	};
	struct WaterSampleResult
	{
		WaterGeometryReason reason = WaterGeometryReason::None;
		WaterRippleReason disturbanceReason{};
		WaterRiverReason riverReason{};
		WaterOceanReason oceanReason{};
		WaterDepthReason depthReason{};
		Scene::WorldCoordinateError worldError = Scene::WorldCoordinateError::None;
		std::optional<WaterStillSample> sample; // Empty on a successful dry result.
		[[nodiscard]] bool Succeeded() const noexcept { return reason == WaterGeometryReason::None; }
	};
	// Surface allows a point above eligible water; both modes reject points
	// below the authored bottom. Volume additionally requires Y <= waterline.
	[[nodiscard]] TERRAENGINE_API WaterSampleResult SampleStillWater(const WaterSurfaceState& state,
		const Scene::WorldPosition& position, WaterSampleDomain domain = WaterSampleDomain::Surface) noexcept;
	// Shared dynamic authority. Without an active qualified field this is exactly
	// the legacy still sample; the authored bottom stays fixed while the top moves.
	[[nodiscard]] TERRAENGINE_API WaterSampleResult SampleWaterSurface(const WaterSurfaceState& state,
		const Scene::WorldPosition& position,WaterSampleDomain domain=WaterSampleDomain::Surface) noexcept;
	// Sample only the exact receiving body after a traversal orders geometric
	// crossings. Global Water priority applies at a coincident crossing only.
	[[nodiscard]] TERRAENGINE_API WaterSampleResult SampleWaterSurfaceBody(const WaterSurfaceState& state,
		const WaterBodyIdentity&, const Scene::WorldPosition& position,
		WaterSampleDomain domain = WaterSampleDomain::Surface) noexcept;
	// Optional exact outdoor evaluation from the same retained body query. Empty
	// means no wave was evaluated; callers retain their original scalar fallback.
	[[nodiscard]] TERRAENGINE_API WaterSampleResult SampleWaterSurfaceBody(const WaterSurfaceState& state,
		const WaterBodyIdentity&,const Scene::WorldPosition&,WaterSampleDomain,std::optional<WaveSample>* evaluatedWave) noexcept;

}
