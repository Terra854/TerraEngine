// Canonical dyadic ocean topology. This CPU plan owns no GPU or wave state.
#pragma once
#include "Water/WaterBoundary.h"
#include <span>
#include <array>
#include <optional>
namespace TerraEngine::Water
{
	inline constexpr std::uint32_t kMaximumWaterOceanLevels=24;
	inline constexpr std::uint32_t kMaximumWaterOceanPatches=4096;
	inline constexpr std::uint32_t kMaximumWaterOceanVertices=32768;
	inline constexpr std::uint32_t kMaximumWaterOceanTriangles=65536;
	struct WaterOceanExclusionInput { Scene::WorldPosition anchor{};WaterRing ring; };
	struct WaterPreparedOceanBoundary
	{
		Scene::WorldPosition seaLevel{};
		std::vector<std::shared_ptr<const WaterPreparedBoundary>> exclusions;
	};
	enum class WaterOceanReason : std::uint8_t { None,InvalidValue,InputBudget,GeometryRejected,WorldCoordinateFailure,InsufficientReach,TopologyFailure };
	struct WaterOceanBoundaryResult
	{
		WaterOceanReason reason=WaterOceanReason::None;
		WaterGeometryReason geometryReason=WaterGeometryReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterPreparedOceanBoundary> boundary;
		[[nodiscard]] bool Succeeded() const noexcept { return reason==WaterOceanReason::None&&bool(boundary); }
	};
	struct WaterOceanWetResult
	{
		WaterOceanReason reason=WaterOceanReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		bool wet=false;
	};
	struct WaterOceanRefinementRegion
	{
		Scene::WorldPosition minimum, maximum;
	};
	// Copied view proof for optional curvature-driven density. Matrices map
	// coordinates relative to reference into Vulkan RH_ZO clip coordinates.
	struct WaterOceanVisibleWaveError
	{
		Scene::WorldPosition reference;
		std::array<double,16> viewProjection{};
		std::array<std::uint32_t,2> rasterExtent{};
		double curvaturePerMetre=0.0; // Sum of absolute horizontal Hessian entries.
		double maximumHeightErrorMetres=0.05;
		// Normalizes projected priority; subpixel physical errors still refine.
		double maximumRasterErrorPixels=1.0;
		[[nodiscard]] bool operator==(const WaterOceanVisibleWaveError&) const = default;
	};
	struct WaterOceanTopologySettings
	{
		double finestCellMetres=1.0; // Exact binary power, 1/16..65536 metres.
		std::uint32_t rootCellsPerAxis=8; // Even power of two, 4..16.
		std::uint32_t maximumLevels=18;
		std::uint32_t refinementRadiusCells=4;
		// Optional actual projected water focus supplements the camera ring.
		// It changes density only; the original horizon root/reach is retained.
		std::optional<Scene::WorldPosition> visibleRefinementFocus;
		std::uint32_t visibleRefinementRadiusCells=6;
		std::uint32_t maximumPatches=kMaximumWaterOceanPatches;
		// Actual caller mesh budget, shared by all subpatch tessellation.
		std::uint32_t maximumTriangles=kMaximumWaterOceanTriangles;
		double maximumDisplacementMetres=0.0; // Supplied authoritative wave envelope.
		// A retained authored attenuation region can be outside the camera ring.
		std::optional<WaterOceanRefinementRegion> waveAttenuationRegion;
		std::optional<WaterOceanVisibleWaveError> visibleWaveError;
	};
	struct WaterOceanVertex
	{
		Scene::WorldPosition position{}; // Stable absolute lattice address.
		std::uint32_t x2=0,z2=0; // Half-finest units relative to this plan root.
	};
	struct WaterOceanPatch
	{
		Scene::WorldPosition minimumSurface{}; // Stable patch key paired with level.
		Scene::WorldPosition boundsMinimum{},boundsMaximum{};
		std::uint32_t x=0,z=0,level=0;
		std::uint32_t firstTriangle=0,triangleCount=0;
		// This mesh is not exclusion-clipped: the consumer must honor this
		// flag with real matching coverage before publishing a visible wet patch.
		bool requiresExclusionClip=false;
		std::vector<std::uint32_t> exclusionCandidates;
	};
	struct WaterOceanTopology
	{
		std::shared_ptr<const WaterPreparedOceanBoundary> boundary;
		Scene::WorldPosition rootOrigin{};
		WaterOceanTopologySettings settings;
		std::uint32_t levels=0,rootExtentUnits=0;
		double coveredRadiusMetres=0.0;
		// Best-first refinement never removes the already stitched base horizon.
		bool visibleWaveRefinementBudgetLimited=false;
		std::vector<WaterOceanVertex> vertices;
		std::vector<std::array<std::uint32_t,3>> triangles;
		std::vector<WaterOceanPatch> patches;
	};
	struct WaterOceanTopologyResult
	{
		WaterOceanReason reason=WaterOceanReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterOceanTopology> topology;
		[[nodiscard]] bool Succeeded() const noexcept { return reason==WaterOceanReason::None&&bool(topology); }
	};
	[[nodiscard]] WaterOceanBoundaryResult PrepareWaterOceanBoundary(const Scene::WorldPosition& seaLevel,
		std::span<const WaterOceanExclusionInput> exclusions);
	[[nodiscard]] WaterOceanWetResult ClassifyWaterOcean(const WaterPreparedOceanBoundary& boundary,const Scene::WorldPosition& position) noexcept;
	// Required radius is provided by the actual view/frustum owner. Insufficient
	// coverage rejects explicitly; this function invents no physical horizon.
	[[nodiscard]] WaterOceanTopologyResult PrepareWaterOceanTopology(std::shared_ptr<const WaterPreparedOceanBoundary> boundary,
		const Scene::WorldPosition& camera,double requiredRadiusMetres,const WaterOceanTopologySettings& settings={});
}
