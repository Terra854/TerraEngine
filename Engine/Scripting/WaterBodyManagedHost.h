// Protected engine adapters. Workers use copied ABI packets and immutable rows;
// only the caller's successful native adoption can settle a local impulse.
#pragma once
#include "Scripting/WaterBodyManagedRuntime.h"
namespace TerraEngine::Water::ManagedBody {
	void BeginRuntimeAuthorityProtected() noexcept;
	void EndRuntimeAuthorityProtected() noexcept;
	void CaptureRuntimeBodiesProtected(std::uint64_t schedulerFrame) noexcept;
	void DispatchRuntimeBodyRequestsProtected();
	std::vector<WaterRuntimeImpulseRequest> CollectRuntimeBodyImpulsesProtected(std::shared_ptr<const WaterSurfaceState>,std::span<const std::shared_ptr<const WaterPoolPreparedResources>>,std::uint64_t generation);
	void FinishRuntimeBodyImpulsesProtected(std::uint64_t,const WaterRuntimeOwnerAdoption&,const WaterPublication&) noexcept;
	void FailRuntimeBodyImpulsesProtected(std::uint64_t,bool retry=false) noexcept;
	void RevokeRuntimeBodyImpulsesProtected() noexcept;
	// Stack-only guard: every failed candidate settles its reserved generation.
	// Mark completed only after actual publication and receipt settlement.
	struct RuntimeBodyPublicationGuard {
		std::uint64_t generation=0;bool finished=false;
		~RuntimeBodyPublicationGuard(){if(generation&&!finished)FailRuntimeBodyImpulsesProtected(generation);}
	};
}
