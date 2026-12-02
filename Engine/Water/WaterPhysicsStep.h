// Detached logical Water/Physics step ownership. All methods run under the
// caller's protected coordinator boundary; provider work runs outside it.
#pragma once
#include "Physics/PhysicsWorld.h"
#include "Physics/Backend/IPhysicsBackend.h"
#include "Water/WaterTypes.h"
#include <optional>
#include <span>
namespace TerraEngine::Water
{
	struct WaterPhysicsGuard
	{
		std::uint64_t sceneGeneration=0,waterEpoch=0,authoredRevision=0,physicsScheduleGeneration=0;
		bool operator==(const WaterPhysicsGuard&) const = default;
	};
	struct WaterPhysicsFrameBinding
	{
		Physics::PhysicsFrameHandle frame;
		Physics::PhysicsWorldHandle world;
		std::uint64_t providerTickOrigin=0,waterTickOrigin=0;
		float fixedDeltaSeconds=0;
		double waterDeltaSeconds=0; // canonical solver quantum; provider stores its float conversion
		Scene::WorldPosition canonicalOrigin;
		double maximumLocalMagnitudeMetres=8192.0;
	};
	struct WaterPhysicsFramePlan
	{
		WaterPhysicsFrameBinding binding;
		const Physics::PhysicsFixedStepPlan* actualPlan=nullptr; // copied only during Prepare
		std::size_t dynamicReceiptRows=0; // only frames with opted-in dynamic contacts
	};
	struct WaterPhysicsStepToken
	{
		std::uint64_t scheduleId=0,ordinal=0;
		Physics::PhysicsFrameHandle frame;
		Physics::PhysicsFixedStepRequest request;
		WaterTime waterTime;
		Scene::WorldPosition canonicalOrigin;
		double maximumLocalMagnitudeMetres=8192.0;
	};
	struct WaterPhysicsLogicalSlot
	{
		WaterTime time;
		std::vector<WaterPhysicsStepToken> consumers;
	};
	struct WaterPhysicsSchedule
	{
		WaterPhysicsGuard guard;
		double waterDeltaSeconds=0;
		std::shared_ptr<const WaterSurfaceState> base;
		std::vector<WaterPhysicsLogicalSlot> slots;
	};
	struct WaterPhysicsStepCompletion
	{
		WaterPhysicsStepToken token;
		std::vector<Physics::Backend::PhysicsStepParticipant> participants;
		std::vector<Physics::Backend::PhysicsBackendBodyState> pre,post;
		std::vector<Physics::Backend::PhysicsStepForceAtPoint> forces;
		std::vector<Physics::Backend::PhysicsKinematicTranslation> kinematic;
		std::vector<Physics::Backend::PhysicsDynamicTranslation> dynamic;
	};
	struct WaterPhysicsDispatch
	{
		WaterPhysicsStepToken token;
		std::shared_ptr<const WaterSurfaceState> water;
	};
	enum class WaterPhysicsDecision { Accepted,NotReady,Invalid,Stale,Duplicate,Capacity,ProviderFailed };
	struct WaterPhysicsLimits { std::size_t logicalTicks,consumers,participants,forceTerms; };
	class TERRAENGINE_API WaterPhysicsStepCoordinator
	{
	public:
		explicit WaterPhysicsStepCoordinator(WaterPhysicsLimits limits):limits(limits){}
		WaterPhysicsDecision Prepare(std::shared_ptr<const WaterSurfaceState>,WaterPhysicsGuard,std::span<const WaterPhysicsFramePlan>);
		std::shared_ptr<const WaterPhysicsSchedule> Schedule() const noexcept {return schedule;}
		// Only actual detached roots qualify. This utility never rewrites old
		// dynamics with a new clock or guesses an unprepared future contact step.
		WaterPhysicsDecision StageNext(std::shared_ptr<const WaterSurfaceState>,WaterPhysicsGuard);
		std::span<const WaterPhysicsStepToken> NextConsumers() const noexcept;
		std::optional<WaterPhysicsDispatch> Acquire(const WaterPhysicsStepToken&,const Physics::PhysicsFrameDescriptor&,WaterPhysicsGuard) const noexcept;
		WaterPhysicsDecision Complete(const WaterPhysicsStepToken&,const Physics::Backend::PhysicsBackendStepRequest&,
			const Physics::Backend::PhysicsBackendResult&,const Physics::Backend::PhysicsStepExternalForces&,const Physics::PhysicsFrameDescriptor&,WaterPhysicsGuard);
		WaterPhysicsDecision Fail(const WaterPhysicsStepToken&,WaterPhysicsGuard) noexcept;
		// Only contiguous, fully completed consumer groups can become visible.
		WaterPhysicsDecision PublishCompleted(WaterPhysicsGuard) noexcept;
		WaterPublication Publication() const noexcept {return publication;}
		std::span<const std::shared_ptr<const WaterPhysicsStepCompletion>> Completed(std::uint64_t logicalTick) const noexcept;
	private:
		struct SlotState
		{
			std::shared_ptr<const WaterSurfaceState> water;
			std::vector<std::shared_ptr<const WaterPhysicsStepCompletion>> completed;
			std::vector<std::shared_ptr<WaterPhysicsStepCompletion>> reserved;
		};
		WaterPhysicsLimits limits;
		std::shared_ptr<const WaterPhysicsSchedule> schedule;
		std::vector<SlotState> slots;
		WaterPublication publication;
		std::size_t activeSlot=0,publishedSlots=0;
		std::uint64_t nextSchedule=1;
		bool failed=false;
		bool Current(WaterPhysicsGuard) const noexcept;
		std::optional<std::size_t> Consumer(const WaterPhysicsStepToken&) const noexcept;
	};
}
