// Value records shared by authored water, detached preparation and frame readers.
#pragma once

#include "Scene/WorldCoordinate.h"
#include "Utilities/UUID.h"
#include "Water/WaterAppearanceSettings.h"
#include "Water/WaterQuality.h"

#include <glm/vec2.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace TerraEngine::Water
{
	struct WaterRippleFrame;
	struct WaterRippleMesh;
	struct WaterDisturbanceMeshFrameResult;
	struct WaterPoolDisturbanceControls;
	struct WaterPoolPreparedResources;
	struct WaterPreparedOutdoorBody;
	enum class WaterPreset : std::uint8_t { Pool, Lake, River, Ocean };

	// The scene lifetime, object lifetime and authored revision must all match
	// before a worker result can replace the retained state for an object.
	struct WaterBodyIdentity
	{
		UUID objectId = EMPTY_UUID;
		std::uint64_t sceneGeneration = 0;
		std::uint64_t objectGeneration = 0;
		std::uint64_t authoredRevision = 0;
		bool operator==(const WaterBodyIdentity&) const = default;
	};

	struct WaterResourceIdentity
	{
		UUID assetId = EMPTY_UUID;
		std::uint64_t generation = 0;
		bool operator==(const WaterResourceIdentity&) const = default;
	};

	// The epoch changes on a logical simulation restart. Tick is independent of
	// frame submission and counts completed logical water steps in that epoch.
	struct WaterTime
	{
		std::uint64_t epoch = 0;
		std::uint64_t tick = 0;
		double seconds = 0.0;
	};

	struct WaterRing
	{
		// Points are metres on the body's local XZ plane. The edge between the
		// last and first point closes the ring without a repeated vertex.
		std::vector<glm::dvec2> vertices;
	};

	struct WaterBoundaryInput
	{
		glm::dvec2 poolSizeMetres{2.0, 3.0};
		double yawRadians = 0.0;
		// Vertical distance above the owner's canonical position. This is the
		// authored value; wave displacement and camera offsets are separate.
		double waterlineMetres = 0.0;
		double bottomDepthMetres = 1.5;
		// An empty outer ring uses the preset rectangle for a Pool. A custom
		// outer ring and all cutouts use the same local coordinate system.
		WaterRing outer;
		std::vector<WaterRing> cutouts;
	};

	struct WaterPreparedBoundary
	{
		// Horizontal vertices are expressed in world-aligned metres relative to
		// the canonical waterline origin, so a camera rebase cannot move a ring.
		Scene::WorldPosition waterlineOrigin{};
		WaterRing outer;
		std::vector<WaterRing> cutouts;
		glm::dvec2 minimumMetres{0.0};
		glm::dvec2 maximumMetres{0.0};
		double bottomDepthMetres = 0.0;
		std::vector<std::array<glm::dvec2, 3>> triangles;
	};

	struct WaterPreparedBody
	{
		WaterBodyIdentity identity{};
		// A removed and reattached component can keep the same object lifetime.
		// Native selection retains this independent attachment generation.
		std::uint64_t componentGeneration = 0;
		std::uint64_t transformRevision = 0;
		std::vector<WaterResourceIdentity> resources;
		std::shared_ptr<const WaterPreparedBoundary> boundary;
		std::int32_t priority = 0;
		bool enabled = true;
		WaterAppearanceSettings appearance{};
		WaterQualitySettings quality{}; // Actual accepted per-body work limits.
		// Outdoor geometry retains its own canonical River or Ocean authority.
		std::shared_ptr<const WaterPreparedOutdoorBody> outdoor;
	};

	// One immutable simulation owner per body. Static geometry/body ownership
	// remains independent so quiescent ticks never churn native geometry caches.
	struct WaterBodyDisturbanceState
	{
		WaterBodyIdentity identity{};
		std::uint64_t componentGeneration=0,transformRevision=0;
		bool simulationEnabled=true,applySurfaceDisplacement=true;
		std::shared_ptr<const WaterRippleFrame> frame;
		std::shared_ptr<const WaterRippleMesh> mesh;
		std::shared_ptr<const WaterPoolDisturbanceControls> controls;
		std::shared_ptr<const WaterPoolPreparedResources> preparedResources;
		std::shared_ptr<const WaterDisturbanceMeshFrameResult> adaptiveMesh;
	};
	struct WaterSurfaceState
	{
		std::uint64_t sceneGeneration = 0;
		std::uint64_t publicationRevision = 0;
		WaterTime time{};
		std::vector<std::shared_ptr<const WaterPreparedBody>> bodies;
		std::vector<WaterBodyDisturbanceState> disturbances; // Sorted by body objectId.
		// Body revisions survive edits to other bodies. This global token
		// proves the current publication has consumed all authored edits.
		std::uint64_t authoredValueMutationRevision = 0;
	};

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	// Protected complete component authority, independent of source recipe/draw
	// elision. A stopped emitter remains present; only a complete snapshot may
	// authorize absence. These records never claim provider or GPU completion.
	enum class WaterSourceLifetimeStatus : std::uint8_t
	{ Complete, NotRuntime, CapacityExceeded, InvalidSource, StaleInput };
	inline constexpr std::size_t kMaximumWaterSourceLifetimeRows = 32;
	struct WaterSourceLifetimeRow
	{
		UUID objectId{};
		std::uint64_t sceneGeneration = 0, objectGeneration = 0, componentGeneration = 0, transformRevision = 0;
		bool activeInHierarchy = false, enabled = false;
		double volumeFlowCubicMetresPerSecond = 0;
	};
	struct WaterSourceLifetimeWitness
	{
		std::shared_ptr<const WaterSurfaceState> water;
		std::uint64_t sceneGeneration = 0, waterEpoch = 0, captureSequence = 0;
		std::uint64_t componentMutationRevision = 0, sourceValueMutationRevision = 0, membershipRevision = 0;
		WaterSourceLifetimeStatus status = WaterSourceLifetimeStatus::NotRuntime;
		bool complete = false;
		std::vector<WaterSourceLifetimeRow> rows; // Strict objectId order, bounded and immutable after commit.
	};
#endif

	// Frame sealing retains both compatible states through submission. The
	// publisher owns their history independently of the renderer's swapchain.
	struct WaterSourceFrameState;
	struct WaveEffectsPublication;
	struct WaterActorPublication;
	struct WaterSourceLifetimeWitness;
	struct WaterPublication
	{
		std::shared_ptr<const WaterSurfaceState> current;
		std::shared_ptr<const WaterSurfaceState> previous;
		// Sibling retained owner avoids a reference cycle with the surface root.
		std::shared_ptr<const WaterSourceFrameState> sources;
		std::shared_ptr<const WaveEffectsPublication> effects;
		// Provider observations use the same Water root as sampling and rendering.
		std::shared_ptr<const WaterActorPublication> actors;
#if defined(TERRAENGINE_TEST_WATER_PUBLICATION_LAYOUT)
		// Sibling owns the exact adopted root without mutating a retained paused
		// surface or introducing a cycle from that surface back to its witness.
		std::shared_ptr<const WaterSourceLifetimeWitness> sourceLifetimes;
#endif
	};
}
