// Copied protected actor authoring and provider admission. No live pointer or
// guessed frame/pose is retained by a native observer.
#pragma once
#include "Water/WaterPhysicsRuntimeBridge.h"
struct WaterInteractionComponent;
class ObjectManager;
namespace TerraEngine::Water
{
	enum class WaterActorRowReason : std::uint8_t
	{ Ready, Disabled, PendingProvider, InvalidAuthoring, Stale, UnsupportedMotion, UnsupportedProvider, UnsupportedVolume, UnsupportedGravity, UnsupportedWaterDomain, UnsupportedSamplingRange, Capacity };
	struct WaterActorIdentity
	{
		UUID objectId{};
		std::uint64_t sceneGeneration=0,objectGeneration=0,rigidComponentGeneration=0,interactionGeneration=0;
		bool requiresForces=false;
		bool operator==(const WaterActorIdentity&) const = default;
	};
	struct WaterActorProviderRow
	{
		WaterActorIdentity identity;
		WaterActorRowReason reason=WaterActorRowReason::PendingProvider;
		Physics::PhysicsFrameMembership membership;
		Physics::PhysicsFrameDescriptor descriptor;
		Physics::Backend::PhysicsBackendBodyState body;
		Physics::PhysicsVector3 gravity;
		std::shared_ptr<const Physics::PhysicsAuthoringSnapshot> authoringOwner;
		// Historical snapshot provenance is labelled separately from the actual
		// current provider handle. It never supplies a guessed pose or frame.
		std::uint64_t authoringSnapshotGeneration=0,authoringSceneGeneration=0,providerIssuedTick=0,providerCompletedTick=0;
	};
	struct CapturedWaterActor
	{
		WaterActorIdentity identity;
		WaterActorRowReason reason=WaterActorRowReason::Disabled;
		std::shared_ptr<const WaterInteractionComponent> authored;
		glm::vec3 scale{1};
		std::uint64_t transformRevision=0;
	};
	struct WaterActorAuthoringCapture
	{
		std::uint64_t sceneGeneration=0,membershipRevision=0,componentRevision=0,interactionValueRevision=0,rigidValueRevision=0;
		std::vector<CapturedWaterActor> rows;
		bool capacityExceeded=false;
	};
	[[nodiscard]] TERRAENGINE_API WaterActorAuthoringCapture CaptureWaterActorAuthoring(ObjectManager&,std::size_t maximumActors=256);
	[[nodiscard]] TERRAENGINE_API bool IsWaterActorAuthoringCurrent(const WaterActorAuthoringCapture&,ObjectManager&) noexcept;
}
