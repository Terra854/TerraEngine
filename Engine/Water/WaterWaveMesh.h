// Detached finite-body subdivision preserves the checked shoreline and shared edges.
#pragma once

#include "Water/WaterOutdoorBoundary.h"
#include "Water/WaterWaveField.h"

namespace TerraEngine::Water
{
	struct WaterWaveMeshVertex
	{
		glm::dvec3 positionMetres{};
		glm::dvec2 baseGradient{};
		double authoredDepthMetres = 0.0;
		glm::dvec2 authoredDepthGradient{};
	};
	struct WaterWaveMesh
	{
		Scene::WorldPosition anchor{};
		std::vector<WaterWaveMeshVertex> vertices;
		std::vector<std::array<std::uint32_t, 3>> triangles;
	};
	enum class WaterWaveMeshReason : std::uint8_t { None, InvalidOwner, BudgetExceeded, Unrepresentable };

	struct WaterWaveMeshResult
	{
		WaterWaveMeshReason reason = WaterWaveMeshReason::None;
		std::shared_ptr<const WaterWaveMesh> mesh;
	};
	// A single power-of-two subdivision is used across this finite body. It
	// prevents T junctions regardless of the original triangulation shape.
	[[nodiscard]] TERRAENGINE_API WaterWaveMeshResult PrepareWaterWaveMesh(
		const WaterPreparedBoundary&, const WaterPreparedRiver*, const WaterPreparedWaveField&, std::size_t maximumTriangles = 131'072u);
}
