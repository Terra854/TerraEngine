// Pure adapter to the real runtime request/adoption types. No resource warmup,
// provider step, enqueue or source/scene store is hidden in this module.
#pragma once
#include "WaterBodyImpulseShape.h"
#include "WaterBodyManagedEdits.h"
#include "Water/WaterRuntimeOwner.h"
namespace TerraEngine::Water::ManagedBody
{
	struct ImpulseContext {
		bool runtimePhysicsAdmitted=false; // actual enabled runtime owner, never EditPreview
		const AuthoringSnapshot* authoring=nullptr; // retained copied protected authority
		std::uint64_t currentAuthoredValueMutationRevision=0;
		WaterPublication publication;
		std::shared_ptr<const WaterPoolPreparedResources> resources;
	};
	TERRAENGINE_API ImpulseReason PrepareImpulse(const NativeWaterImpulseRequest&,const ImpulseContext&,
		std::uint64_t requestId,UUID ownedProducer,std::uint64_t sequence,WaterRuntimeImpulseRequest& destination);
	// Invoke only after real runtime adoption and protected publication commit.
	// Equality with the exact committed root prevents a prepared-only receipt.
	TERRAENGINE_API bool ObserveRuntimeCompletion(const WaterRuntimeImpulseRequest&,const WaterRuntimeOwnerAdoption&,
		const WaterPublication& actuallyCommitted,NativeWaterImpulseReceipt& destination) noexcept;
}
