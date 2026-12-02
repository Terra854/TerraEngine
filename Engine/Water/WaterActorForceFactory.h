#pragma once
#include "Water/WaterActorInput.h"
#include "Water/WaterRigidActorObserver.h"
#include "Water/WaterContactImpulse.h"
namespace TerraEngine::Water
{
	struct WaterNativeContactPublication;
	struct WaterActorFluidPolicy
	{
		double densityKilogramsPerCubicMetre=1000,linearDragNewtonsPerMetrePerSecond=1,maximumPointForceNewtons=1e7;
	};
	struct WaterActorAdmissionRow
	{
		WaterActorIdentity identity;
		WaterActorRowReason reason=WaterActorRowReason::PendingProvider;
		WaterActorProviderRow providerCapture;
		bool forceIntent=false,contactIntent=false;
		// Provider capture readiness is not a completed force/contact receipt.
	};
	class TERRAENGINE_API WaterActorForceFactory final : public WaterPhysicsObserverFactory
	{
	public:
		struct Actor
		{
			WaterRigidActorBinding binding;
			WaterRigidForceSettings settings;
			Physics::PhysicsFrameDescriptor descriptor;
			bool contactIntent=false;
		};
		explicit WaterActorForceFactory(std::vector<Actor> actors):actors(std::move(actors)){}
		std::unique_ptr<WaterPhysicsBoundObserver> Create(const Physics::PhysicsFrameDescriptor&,
			std::span<const Physics::Backend::PhysicsStepParticipant>) const override;
		// This joins genuine completed rows and emits copied unqualified candidates
		// only. No endpoint chord becomes a wake/dive/continuous-contact success.
		std::vector<WaterRigidContactInput> CopyPostInputs(const WaterPhysicsDispatch&,const WaterPhysicsStepCompletion&) const;
	private:
		std::vector<Actor> actors;
	};
	struct WaterActorPreparedInputs
	{
		std::vector<WaterActorAdmissionRow> rows;
		std::vector<WaterPhysicsBodyIntent> bodies;
		std::shared_ptr<const WaterActorForceFactory> factory;
	};
	struct WaterActorPublication
	{
		WaterTime time;
		std::uint64_t surfaceRevision=0,inputGeneration=0,actualForceTerms=0;
		std::vector<WaterActorAdmissionRow> rows;
		std::shared_ptr<const WaterPhysicsRuntimeOutput> completedProvider;
		std::vector<WaterRigidContactInput> postInputs;
		// Counts only ordinary queued-target/native-step qualified actor rows.
		std::uint64_t continuousContactsAccepted=0;
		// A no-step publication may retain the prior exact contact owner while
		// its current provider-admission rows carry a newer input generation.
		std::uint64_t contactInputGeneration=0;
		std::shared_ptr<const WaterNativeContactPublication> contacts;
		bool contactsUnavailable=false;
		std::vector<WaterContactImpulseReceipt> contactImpulses;
	};
	[[nodiscard]] TERRAENGINE_API WaterActorPreparedInputs PrepareWaterActorInputs(const WaterActorAuthoringCapture&,
		std::span<const WaterActorProviderRow>,const WaterSurfaceState&,WaterPhysicsLimits,const WaterActorFluidPolicy& = {});
}
