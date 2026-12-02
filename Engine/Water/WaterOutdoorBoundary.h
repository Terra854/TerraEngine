// A checked polyline produces one indexed 3D river surface for all consumers.
#pragma once
#include "Water/WaterSurfaceSampling.h"
namespace TerraEngine::Water
{
	inline constexpr std::size_t kMaximumWaterRiverKnots=512;
	struct WaterRiverKnot
	{
		glm::dvec2 positionMetres{0.0}; // Local XZ relative to canonical anchor.
		double elevationMetres=0.0,widthMetres=2.0;
		double downstreamSpeedMetresPerSecond=0.0,bottomDepthMetres=1.5;
	};
	struct WaterRiverInput
	{
		std::vector<WaterRiverKnot> knots;
		double maximumMiterRatio=4.0; // A sharp cusp rejects rather than growing an unbounded bank.
	};
	// A genuine built-in River is valid before any handle edit. Components can
	// keep this durable default even while their active preset remains Pool.
	[[nodiscard]] TERRAENGINE_API WaterRiverInput MakeDefaultWaterRiverInput();
	struct WaterRiverVertex
	{
		glm::dvec3 positionMetres{0.0},downstreamTangent{1.0,0.0,0.0};
		double speedMetresPerSecond=0.0,bottomDepthMetres=0.0;
	};
	struct WaterRiverTriangle
	{
		std::array<std::uint32_t,3> vertices{};
		std::uint32_t segmentIndex=0;
		glm::dvec3 normal{0.0,1.0,0.0};
		// Precomputed membership reuses the real canonical footprint predicates;
		// no per-query temporary rings, allocations or second shoreline epsilon.
		WaterPreparedBoundary projectedFootprint;
	};
	struct WaterPreparedRiver
	{
		Scene::WorldPosition anchor{};
		std::shared_ptr<const WaterPreparedBoundary> footprint;
		std::vector<WaterRiverVertex> vertices;
		std::vector<WaterRiverTriangle> triangles;
	};
	enum class WaterRiverReason : std::uint8_t
	{ None,InputLimit,InvalidValue,DegenerateSegment,MiterLimit,FoldedStrip,GeometryRejected,WorldCoordinateFailure,NumericallyAmbiguous,InvalidPreparedState };
	struct WaterRiverPreparationResult
	{
		WaterRiverReason reason=WaterRiverReason::None;
		WaterGeometryReason geometryReason=WaterGeometryReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::size_t offendingKnot=0;
		std::shared_ptr<const WaterPreparedRiver> river;
		[[nodiscard]] bool Succeeded() const noexcept { return reason==WaterRiverReason::None&&bool(river); }
	};
	struct WaterRiverSample
	{
		bool wet=false;
		std::uint32_t triangleIndex=0;
		Scene::WorldPosition surfacePosition{};
		glm::dvec3 normal{0.0,1.0,0.0},downstreamTangent{1.0,0.0,0.0},meanCurrentMetresPerSecond{0.0};
		double speedMetresPerSecond=0.0,bottomDepthMetres=0.0;
	};
	struct WaterRiverSampleResult
	{
		WaterRiverReason reason=WaterRiverReason::None;
		WaterGeometryReason geometryReason=WaterGeometryReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		WaterRiverSample sample;
	};
	[[nodiscard]] TERRAENGINE_API WaterRiverPreparationResult PrepareWaterRiver(const WaterRiverInput& input,const Scene::WorldPosition& anchor);
	// Authored points are body-local. Apply the same +Y yaw convention as Pool
	// rings and add the owner's authored waterline exactly once before preparing.
	[[nodiscard]] TERRAENGINE_API WaterRiverPreparationResult PrepareAuthoredWaterRiver(const WaterRiverInput& input,
		const WaterBoundaryInput& pose,const Scene::WorldPosition& owner);
	[[nodiscard]] TERRAENGINE_API WaterRiverSampleResult SampleWaterRiver(const WaterPreparedRiver& river,const Scene::WorldPosition& position,
		WaterSampleDomain domain=WaterSampleDomain::Surface) noexcept;
}
