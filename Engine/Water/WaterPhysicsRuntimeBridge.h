// Native copied bridge only. It is not managed ABI, live WaterSystem access,
// or a license for callbacks to query ECS/provider state under Physics locks.
#pragma once
#include "Water/WaterPhysicsStep.h"
#include "Water/WaterNativeContactRecipe.h"
namespace TerraEngine::Water
{
	inline constexpr const char* kWaterPhysicsInputResource="WaterPhysicsRuntimeInput";
	inline constexpr const char* kWaterPhysicsValidatedResource="WaterPhysicsValidatedInput";
	inline constexpr const char* kWaterPhysicsOutputResource="WaterPhysicsCompleted";
	struct WaterPhysicsBodyIntent
	{
		UUID objectId{};
		std::uint64_t objectGeneration=0,rigidComponentGeneration=0,interactionGeneration=0,sourceGeneration=0;
		Physics::PhysicsFrameHandle expectedFrame;
		bool requiresForces=false;
	};
	class WaterPhysicsBoundObserver : public Physics::Backend::PhysicsStepForceObserver
	{
	public:
		// Bind a retained actual slot, never an invented time on previous waves.
		virtual bool Bind(const WaterPhysicsDispatch&) noexcept=0;
	};
	class WaterPhysicsObserverFactory
	{
	public:
		virtual ~WaterPhysicsObserverFactory()=default;
		virtual std::unique_ptr<WaterPhysicsBoundObserver> Create(const Physics::PhysicsFrameDescriptor&,
			std::span<const Physics::Backend::PhysicsStepParticipant>) const=0;
	};
	struct WaterNativeContactPublication;
	class WaterPhysicsRuntimeKernel
	{
	public:
		virtual ~WaterPhysicsRuntimeKernel()=default;
		// Pure detached solver/contact preparation. No Scene, WaterSystem lock,
		// provider query, global publication or request receipt mutation here.
		virtual std::shared_ptr<const WaterSurfaceState> PrepareTick(std::shared_ptr<const WaterSurfaceState> previous,WaterTime target,
			std::span<const std::shared_ptr<const WaterPhysicsStepCompletion>> precedingCompleted) const=0;
		// A catch-up tick can already have reduced a real completed prefix.
		// The final protected reducer verifies the exact prefix before reusing it.
		virtual std::shared_ptr<const WaterNativeContactPublication> PreparedContactPublication() const noexcept { return {}; }
		// Allocation is before any physical step. Per-frame actor metadata/point
		// ownership is copied by this observer; its Prepare must stay noexcept.
		virtual std::unique_ptr<WaterPhysicsBoundObserver> CreateObserver(const Physics::PhysicsFrameDescriptor&,
			std::span<const Physics::Backend::PhysicsStepParticipant>) const=0;
	};
	class WaterPhysicsInputValidity
	{
	public:
		virtual ~WaterPhysicsInputValidity()=default;
		// Called at declared protected command boundary OUTSIDE Physics mutex.
		// Return no guard on busy/stale producer evidence; never authorize it.
		virtual std::optional<WaterPhysicsGuard> ReadCurrentGuard() const noexcept=0;
	};
	class WaterSourceRuntime;
	struct WaterPhysicsRuntimeInput
	{
		std::uint64_t inputGeneration=0;
		std::shared_ptr<const WaterSurfaceState> base;
		WaterPhysicsGuard guard;
		WaterPhysicsLimits limits{};
		std::vector<WaterPhysicsFrameBinding> clocks;
		std::vector<WaterPhysicsBodyIntent> bodies;
		std::shared_ptr<const WaterPhysicsRuntimeKernel> kernel;
		std::shared_ptr<const WaterPhysicsInputValidity> validity;
		// Optional bounded producer, mutable only on the joined Physics worker.
		std::shared_ptr<WaterSourceRuntime> sources;
		std::shared_ptr<const std::vector<WaterNativeContactRecipe>> contactRecipes;
		std::shared_ptr<const WaterNativeContactPublication> priorContacts;
	};
	enum class WaterPhysicsRuntimeStatus { Rejected,Completed,Failed };
	struct WaterPhysicsRuntimeOutput
	{
		std::uint64_t inputGeneration=0;
		WaterPhysicsGuard guard;
		WaterPhysicsRuntimeStatus status=WaterPhysicsRuntimeStatus::Rejected;
		WaterPhysicsDecision decision=WaterPhysicsDecision::NotReady;
		WaterPublication publication;
		std::shared_ptr<const WaterPhysicsSchedule> schedule;
		std::vector<std::shared_ptr<const WaterPhysicsStepCompletion>> completed;
		std::uint64_t actualProviderSteps=0,actualWaterForceTerms=0,completedLogicalTicks=0;
		std::vector<std::shared_ptr<const WaterSurfaceState>> contactRoots;
		std::shared_ptr<const WaterNativeContactPublication> contacts;
		bool contactsUnavailable=false;
	};
}
