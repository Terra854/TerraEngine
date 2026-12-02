#pragma once
#include "Water/WaterKinematicContact.h"
#include "Water/WaterDynamicContact.h"
#include "Water/WaterActorInput.h"
#include "Water/WaterNativeContactRecipe.h"
namespace TerraEngine::Water
{
	enum class WaterNativeContactStatus : std::uint8_t { Observed,NoAcceptedTarget,Unsupported,Stale,Capacity };
	struct WaterNativeContactMarkContext {
		// The reducer assigns a consecutive sequence range to one emitting sample point.
		std::uint64_t firstSequence=0,endSequence=0;
		std::shared_ptr<const WaterInteractionContactFrame> contact;
	};
	struct WaterNativeContactRow {
		WaterNativeContactRecipe recipe;
		WaterNativeContactStatus status=WaterNativeContactStatus::NoAcceptedTarget;
		std::vector<std::shared_ptr<const WaterInteractionState>> pointStates;
		std::shared_ptr<const Physics::Backend::PhysicsKinematicTranslation> trajectory;
		// Dynamic native authority is separate; no queued command ID is invented.
		std::shared_ptr<const Physics::Backend::PhysicsDynamicTranslation> dynamicTrajectory;
		std::vector<WaterInteractionMark> observedMarks;
		// Ordered, disjoint ranges keep each mark bound to its own classifier.
		std::vector<WaterNativeContactMarkContext> observedContexts;
		std::vector<WaterRippleImpulse> preparedImpulses;
		std::uint64_t nextSequence=1;
		// These packets are observed/prepared only. An exact future root solver
		// and actual accepted target publication must supply application proof.
	};
	// Shared exact receipt checks for reducer and next-tick impulse admission.
	TERRAENGINE_API bool HasWaterNativeContactAuthority(const WaterNativeContactRow&) noexcept;
	TERRAENGINE_API std::uint64_t WaterNativeContactProviderTick(const WaterNativeContactRow&) noexcept;
	TERRAENGINE_API bool MatchesWaterNativeContactCompletion(const WaterNativeContactRow&,const WaterPhysicsStepCompletion&) noexcept;
	// Finds the emitting point's immutable contact. Consumers still verify the provider completion.
	TERRAENGINE_API std::shared_ptr<const WaterInteractionContactFrame> FindWaterNativeContactMarkContext(
		const WaterNativeContactRow&,const WaterInteractionMark&) noexcept;
	struct WaterNativeContactPublication {
		std::shared_ptr<const WaterSurfaceState> surface;
		std::shared_ptr<const WaterPhysicsSchedule> schedule;
		std::vector<std::shared_ptr<const WaterPhysicsStepCompletion>> completed;
		WaterPhysicsGuard guard;
		std::uint64_t inputGeneration=0;
		std::vector<WaterNativeContactRow> rows;
		std::uint64_t observedQualifiedSteps=0,appliedImpulseCount=0;
	};
	TERRAENGINE_API std::vector<WaterNativeContactRecipe> CaptureWaterNativeContactRecipes(
		const WaterActorAuthoringCapture&,std::span<const WaterPhysicsBodyIntent> admitted);
	// A same-input prior is a pointer-exact completed prefix: only new actual
	// groups are reduced, and only final-group impulses remain for its next tick.
	// Pure protected-publication preparation. All source/guard inputs must be
	// rechecked by the caller before the existing surface/report pointer swap.
	TERRAENGINE_API std::shared_ptr<const WaterNativeContactPublication> PrepareWaterNativeContactPublication(
		std::span<const WaterNativeContactRecipe>,std::span<const WaterNativeContactRecipe> protectedCurrent,
		std::shared_ptr<const WaterPhysicsRuntimeOutput>,WaterPhysicsGuard,
		std::span<const std::shared_ptr<const WaterSurfaceState>> exactPreparedRoots,
		std::shared_ptr<const WaterNativeContactPublication> prior={});
}
