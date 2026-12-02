// Exact current-provider force sampling. Continuous trajectory authority is a
// separate contact prerequisite; this observer never manufactures that proof.
#pragma once
#include "Water/WaterPhysicsRuntimeBridge.h"
#include "Water/WaterSurfaceSampling.h"

namespace TerraEngine::Water
{
	enum class WaterRigidProviderKind : std::uint8_t { PhysicsRigidBody, Animated, SceneKinematic };
	struct WaterRigidActorBinding
	{
		Physics::Backend::PhysicsStepParticipant participant;
		Physics::PhysicsFrameHandle frame;
		std::uint64_t sceneGeneration=0,interactionGeneration=0;
		WaterRigidProviderKind providerKind=WaterRigidProviderKind::PhysicsRigidBody;
		std::vector<glm::dvec3> localSamplePoints{{0,0,0}};
		bool forcesEnabled=false;
	};
	struct WaterRigidForceSettings
	{
		// Each point represents an equal share of the native displaced volume. Its
		// vertical slab is clipped against both the finite top and bottom.
		// Volume and vertical support come from actual provider state; no fallback.
		double densityKilogramsPerCubicMetre=1000,gravityMetresPerSecondSquared=9.81;
		double linearDragNewtonsPerMetrePerSecond=1,maximumPointForceNewtons=100000;
	};
	enum class WaterRigidObserverReason : std::uint8_t { Ready,Invalid,Stale,UnsupportedProvider };
	struct WaterRigidObserverResult
	{
		WaterRigidObserverReason reason=WaterRigidObserverReason::Invalid;
		std::unique_ptr<WaterPhysicsBoundObserver> observer;
	};
	[[nodiscard]] TERRAENGINE_API WaterRigidObserverResult PrepareWaterRigidActorObserver(
		const WaterRigidActorBinding& captured,const WaterRigidActorBinding& protectedCurrent,const WaterRigidForceSettings& = {});

	// A copied real pre/post pair is useful input, but is not proof that Jolt
	// followed the straight chord (collision response/rotation may intervene).
	enum class WaterRigidContactInputReason : std::uint8_t
	{ AwaitingTrajectoryAuthority, Invalid, Stale, UnsupportedMotion };
	struct WaterRigidContactInput
	{
		WaterRigidContactInputReason reason=WaterRigidContactInputReason::Invalid;
		WaterRigidActorBinding actor;
		WaterPhysicsStepToken token;
		std::shared_ptr<const WaterSurfaceState> water;
		std::vector<std::array<Scene::WorldPosition,2>> candidateSampleSegments;
	};
	[[nodiscard]] TERRAENGINE_API WaterRigidContactInput CopyWaterRigidContactInput(
		const WaterRigidActorBinding& captured,const WaterRigidActorBinding& protectedCurrent,
		const WaterPhysicsDispatch&,const WaterPhysicsStepCompletion& actualCompleted);
}
