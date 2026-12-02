// Immutable, sparse, metre/second ripple frames. Jobs own detached outputs;
// the scheduler publishes only a successful complete current/previous pair.
#pragma once
#include "Water/WaterPoolBoundary.h"
#include <span>
#include <optional>
namespace TerraEngine::Water
{
	inline constexpr std::uint32_t kWaterRippleTileSide=16;
	inline constexpr std::uint32_t kMaximumWaterRippleAxisCells=512;
	inline constexpr std::uint32_t kMaximumWaterRippleActiveTiles=256;
	inline constexpr std::uint32_t kMaximumWaterRippleSubsteps=32;
	inline constexpr std::uint32_t kMaximumWaterRippleImpulses=64;
	inline constexpr std::uint32_t kMaximumWaterRippleSources=256;
	inline constexpr std::uint64_t kMaximumWaterRippleBoundaryTests=16'000'000;
	struct WaterRippleSettings
	{
		double cellSpacingMetres=0.1;
		double propagationSpeedMetresPerSecond=1.0;
		double fixedStepSeconds=1.0/120.0;
		double velocityDampingPerSecond=1.25;
		double displacementDampingPerSecond=0.35;
		double retireHeightMetres=0.00001;
		double retireVelocityMetresPerSecond=0.0001;
		double maximumDisplacementMetres=0.5;
		double maximumVelocityMetresPerSecond=10.0;
		bool operator==(const WaterRippleSettings&) const = default;
	};
	enum class WaterRippleReason : std::uint8_t
	{ None,InvalidSettings,InvalidIdentity,InvalidTime,InvalidImpulse,StaleImpulse,FootprintFailure,WorldCoordinateFailure,UnresolvedGrid,InputBudget,CflUnstable,AmplitudeLimit,NonFiniteResult,InvalidFrame,PendingPreparation };
	struct WaterRippleGrid
	{
		WaterBodyIdentity identity{};
		std::shared_ptr<const WaterPreparedBoundary> boundary;
		WaterRippleSettings settings;
		glm::dvec2 minimumMetres{0.0},cellSizeMetres{0.0};
		std::uint32_t width=0,height=0,tilesX=0,tilesZ=0;
		double courantNumber=0.0;
		std::vector<std::uint8_t> wet;
		// Four wet connected neighbors: -1 is an exact no-flux discrete face.
		std::vector<std::array<std::int32_t,4>> neighbors;
	};
	struct WaterRippleTile
	{
		std::uint32_t tileIndex=0;
		std::array<double,kWaterRippleTileSide*kWaterRippleTileSide> displacementMetres{};
		// Integrator momentum and actual finite-step surface velocity differ
		// because additive height decay also moves the displayed surface.
		std::array<double,kWaterRippleTileSide*kWaterRippleTileSide> waveVelocityMetresPerSecond{};
		std::array<double,kWaterRippleTileSide*kWaterRippleTileSide> verticalVelocityMetresPerSecond{};
	};
	enum class WaterRippleIngressDomain : std::uint8_t { Existing=0,Contact=1 };
	inline constexpr std::uint32_t kMaximumWaterContactRippleSources=64;
	struct WaterRippleSourceWatermark { UUID sourceId{};std::uint64_t sequence=0;WaterRippleIngressDomain domain=WaterRippleIngressDomain::Existing; };
	// This wrapper is native solver input only. WaterRippleImpulse retains its
	// original persisted/managed ABI; old callers always use Existing domain.

	struct WaterRippleFrame
	{
		std::shared_ptr<const WaterRippleGrid> grid;
		WaterTime time{};
		std::vector<WaterRippleTile> tiles; // Strictly increasing tileIndex.
		std::vector<WaterRippleSourceWatermark> sourceWatermarks; // Ordered by native ingress domain, then UUID.
	};
	struct WaterRippleImpulse
	{
		WaterBodyIdentity body{};
		UUID sourceId{};
		std::uint64_t sequence=0,epoch=0,targetTick=0;
		Scene::WorldPosition position{};
		double radiusMetres=0.3;
		double velocityImpulseMetresPerSecond=0.1;
	};
	struct WaterRippleIngressBatch { std::span<const WaterRippleImpulse> existing,contacts; };
	struct WaterRippleGridResult
	{
		WaterRippleReason reason=WaterRippleReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterRippleGrid> grid;
	};
	struct WaterRippleResult
	{
		WaterRippleReason reason=WaterRippleReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterRippleFrame> previous,current;
		std::uint32_t missedImpulses=0;
		[[nodiscard]] bool Succeeded() const noexcept { return reason==WaterRippleReason::None&&bool(current); }
	};
	struct WaterRippleSample
	{
		bool wet=false;
		double displacementMetres=0.0,verticalVelocityMetresPerSecond=0.0;
		glm::dvec2 gradient{0.0}; // Exact derivative of the shared bilinear mask sample.
	};
	struct WaterRippleSampleResult
	{
		WaterRippleReason reason=WaterRippleReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		WaterRippleSample sample;
	};
	// CPU gameplay and native mesh preparation evaluate exactly the same packet.
	// A cached mesh retains one compatible grid; packets also retain that owner
	// so they cannot silently resolve against a retired/reallocated field.
	struct WaterRippleStencil
	{
		std::shared_ptr<const WaterRippleGrid> grid;
		bool wet=false;
		std::uint32_t count=0;
		std::array<std::uint32_t,4> cells{};
		std::array<double,4> weights{};
		std::array<glm::dvec2,4> gradientWeights{};
	};
	struct WaterRippleStencilResult
	{
		WaterRippleReason reason=WaterRippleReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		WaterRippleStencil stencil;
	};
	inline constexpr std::uint32_t kMaximumWaterRippleMeshVertices=65536;
	inline constexpr std::uint32_t kMaximumWaterRippleMeshTriangles=131072;
	struct WaterRippleMeshSettings
	{
		std::uint32_t maximumVertices=kMaximumWaterRippleMeshVertices;
		std::uint32_t maximumTriangles=kMaximumWaterRippleMeshTriangles;
		std::uint64_t maximumClipCellPairs=500000;
		bool operator==(const WaterRippleMeshSettings&) const = default;
	};
	struct WaterRippleMeshVertex
	{
		Scene::WorldPosition basePosition{};
		WaterRippleStencil stencil;
	};
	struct WaterRippleMeshPatch
	{
		std::uint32_t tileIndex=0,firstTriangle=0,triangleCount=0;
		Scene::WorldPosition boundsMinimum{},boundsMaximum{};
	};
	struct WaterRippleMesh
	{
		std::shared_ptr<const WaterRippleGrid> grid;
		std::vector<WaterRippleMeshVertex> vertices;
		std::vector<std::array<std::uint32_t,3>> triangles;
		std::vector<WaterRippleMeshPatch> patches;
	};
	struct WaterRippleMeshResult
	{
		WaterRippleReason reason=WaterRippleReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterRippleMesh> mesh;
	};
	struct WaterPoolDisturbanceControls
	{
		// Both default on, but no grid/refined draw exists before a real event.
		bool simulationEnabled=true,applySurfaceDisplacement=true;
		WaterRippleSettings settings;
		WaterRippleMeshSettings meshSettings;
		bool operator==(const WaterPoolDisturbanceControls&) const = default;
	};
	// Pure prewarm output has no simulation time and cannot certify a physics
	// tick. A protected owner adopts only its exact body/attachment/pose/settings.
	struct WaterPoolPreparedResources
	{
		WaterBodyIdentity identity{};
		std::uint64_t componentGeneration=0,transformRevision=0;
		std::shared_ptr<const WaterPoolDisturbanceControls> controls;
		std::shared_ptr<const WaterRippleGrid> grid;
		std::shared_ptr<const WaterRippleMesh> mesh;
		std::shared_ptr<const struct WaterDisturbanceMeshCache> meshCache;
	};
	// Full meshes and adaptive topology caches are both valid prewarm outputs.
	[[nodiscard]] TERRAENGINE_API bool HasWaterPoolMeshPreparation(const WaterPoolPreparedResources&) noexcept;
	[[nodiscard]] TERRAENGINE_API bool MatchesWaterPoolPreparedMesh(const WaterBodyDisturbanceState&) noexcept;
	struct WaterPoolResourcesResult
	{
		WaterRippleReason reason=WaterRippleReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterPoolPreparedResources> resources;
	};
	[[nodiscard]] TERRAENGINE_API WaterRippleGridResult PrepareWaterRippleGrid(WaterBodyIdentity identity,
		std::shared_ptr<const WaterPreparedBoundary> boundary,const WaterRippleSettings& settings);
	[[nodiscard]] TERRAENGINE_API WaterPoolResourcesResult PrepareWaterPoolResources(const WaterPreparedBody& body,
		std::shared_ptr<const WaterPoolDisturbanceControls> controls,std::shared_ptr<const WaterPoolPreparedResources> reusable={});
	[[nodiscard]] TERRAENGINE_API WaterRippleStencilResult PrepareWaterRippleStencil(std::shared_ptr<const WaterRippleGrid> grid,
		const Scene::WorldPosition& position) noexcept;
	// Geometry already certified the wet-side face. Permit its boundary vertex.
	[[nodiscard]] TERRAENGINE_API WaterRippleStencilResult PrepareWaterRippleMeshStencil(
		std::shared_ptr<const WaterRippleGrid> grid, const Scene::WorldPosition& position) noexcept;
	[[nodiscard]] TERRAENGINE_API WaterRippleSampleResult SampleWaterRippleStencil(const WaterRippleFrame& frame,
		const WaterRippleStencil& stencil) noexcept;
	// Explicitly requested cached geometry only; never automatic for legacy water.
	[[nodiscard]] TERRAENGINE_API WaterRippleMeshResult PrepareWaterRippleMesh(std::shared_ptr<const WaterRippleGrid> grid,
		const WaterRippleMeshSettings& settings={});
	[[nodiscard]] TERRAENGINE_API WaterRippleResult CreateWaterRippleField(WaterBodyIdentity identity,
		std::shared_ptr<const WaterPreparedBoundary> boundary,const WaterRippleSettings& settings,WaterTime time);
	// One logical tick may contain several configured fixed substeps. Mismatched
	// time, excessive work or stale ingress rejects the complete detached step.
	[[nodiscard]] TERRAENGINE_API WaterRippleResult AdvanceWaterRipples(std::shared_ptr<const WaterRippleFrame> previous,
		WaterTime target,std::uint32_t substeps,std::span<const WaterRippleImpulse> impulses);
	[[nodiscard]] TERRAENGINE_API WaterRippleResult AdvanceWaterRipplesBatch(std::shared_ptr<const WaterRippleFrame> previous,
		WaterTime target,std::uint32_t substeps,WaterRippleIngressBatch impulses);
	[[nodiscard]] TERRAENGINE_API WaterRippleSampleResult SampleWaterRipple(const WaterRippleFrame& frame,
		const Scene::WorldPosition& position) noexcept;
	// Returns conservative min/max sampled heights if the whole disk has valid wet stencils.
	[[nodiscard]] std::optional<std::array<double,2>> BoundWaterRippleHeightsInDisk(
		const WaterRippleFrame&,const Scene::WorldPosition& center,double radius) noexcept;
	inline constexpr std::size_t kMaximumWaterPoolLogicalSteps=8;
	struct WaterPoolBodyPreparationResult
	{
		WaterRippleReason reason=WaterRippleReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		WaterBodyDisturbanceState state;
		std::uint32_t missedImpulses=0;
	};
	// Worker-only pure preparation used by the WaterSystem range task. The input
	// step times must already be qualified by the protected coordinator clock.
	[[nodiscard]] TERRAENGINE_API WaterPoolBodyPreparationResult PrepareWaterPoolBodyDisturbance(const WaterPreparedBody& body,
		const WaterBodyDisturbanceState* previous,WaterTime base,std::span<const WaterTime> steps,
		std::shared_ptr<const WaterPoolDisturbanceControls> controls,std::span<const WaterRippleImpulse> impulses,
		std::shared_ptr<const WaterPoolPreparedResources> prepared={});
	[[nodiscard]] TERRAENGINE_API WaterPoolBodyPreparationResult PrepareWaterPoolBodyDisturbanceBatch(const WaterPreparedBody&,
		const WaterBodyDisturbanceState*,WaterTime,std::span<const WaterTime>,std::shared_ptr<const WaterPoolDisturbanceControls>,
		std::span<const WaterRippleImpulse> existing,std::shared_ptr<const WaterPoolPreparedResources>,std::span<const WaterRippleImpulse> contacts);

}
