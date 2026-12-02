// Pure, bounded water geometry preparation. Call with copied authored input;
// callers publish the complete immutable result only at their protected boundary.
#pragma once
#include "Water/WaterTypes.h"
#include <cstddef>
#include <memory>

namespace TerraEngine::Water
{
	// Pairwise topology validation is quadratic in this total vertex budget.
	// Limits apply per detached edit, never per rendered frame or ocean extent.
	inline constexpr std::size_t kMaximumWaterBoundaryVertices = 4096;
	inline constexpr std::size_t kMaximumWaterBoundaryCutouts = 64;
	inline constexpr double kMaximumWaterBoundaryCoordinateMetres = 1'000'000.0;
	inline constexpr double kMinimumWaterBoundaryEdgeMetres = 0.000001;

	enum class WaterGeometryReason : std::uint8_t
	{
		None, NonFiniteValue, InvalidDimensions, InputLimit, CoordinateRange,
		WorldCoordinateFailure, InvalidRing, DegenerateEdge, DegenerateArea,
		NumericallyAmbiguous, SelfIntersection, CutoutOutside, CutoutIntersection, TriangulationFailure,
		InvalidPreparedState, InvalidSurfaceState
	};
	struct WaterBoundaryPreparationResult
	{
		WaterGeometryReason reason = WaterGeometryReason::None;
		Scene::WorldCoordinateError worldError = Scene::WorldCoordinateError::None;
		std::size_t offendingRing = 0; // Zero is outer; cutouts start at one.
		std::size_t offendingEdge = 0;
		std::shared_ptr<const WaterPreparedBoundary> boundary;
		[[nodiscard]] bool Succeeded() const noexcept { return reason == WaterGeometryReason::None && bool(boundary); }
	};
	struct WaterFootprintResult
	{
		WaterGeometryReason reason = WaterGeometryReason::None;
		Scene::WorldCoordinateError worldError = Scene::WorldCoordinateError::None;
		bool wet = false;
		[[nodiscard]] bool Succeeded() const noexcept { return reason == WaterGeometryReason::None; }
	};

	// waterlineMetres is added to the canonical owner's Y. XZ input is yawed
	// about +Y; no pitch, roll or scale is silently applied by this kernel.
	[[nodiscard]] TERRAENGINE_API WaterBoundaryPreparationResult PrepareWaterBoundary(
		const WaterBoundaryInput& input, const Scene::WorldPosition& anchor);
	// Outer edges are wet; cutout interiors and edges are dry. Invalid canonical
	// positions remain explicit failures, never successful dry classifications.
	[[nodiscard]] TERRAENGINE_API WaterFootprintResult ClassifyWaterFootprint(
		const WaterPreparedBoundary& boundary, const Scene::WorldPosition& position) noexcept;
	// Certifies a whole horizontal disk, including its edge, inside the wet footprint.
	[[nodiscard]] bool ContainsWaterFootprintDisk(const WaterPreparedBoundary&,const Scene::WorldPosition& center,double radius) noexcept;
}
