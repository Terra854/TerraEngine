// Bounded runtime-only local impulse owner. Physics gets real typed requests;
// only protected adoption may publish Applied. Prewarm never runs in provider.
#pragma once
#include "WaterBodyManagedStore.h"
#include "WaterBodyManagedImpulse.h"
#include "Water/WaterPoolResourcePreparation.h"
namespace TerraEngine::Water::ManagedBody
{
	class TERRAENGINE_API RuntimeStore
	{
	public:
		RuntimeStore();~RuntimeStore();
		void SetAuthorityProtected(std::uint64_t) noexcept;
		void RevokeProtected() noexcept;
		NativeWaterImpulseReceipt Submit(const NativeWaterImpulseRequest&,BodyStore&,std::shared_ptr<const WaterSurfaceState> current);
		std::optional<NativeWaterImpulseReceipt> Read(std::uint64_t) const;
		std::vector<WaterRuntimeImpulseRequest> CollectProtected(BodyStore&,ObjectManager&,std::shared_ptr<const WaterSurfaceState>,
			std::span<const std::shared_ptr<const WaterPoolPreparedResources>> sharedReady,std::uint64_t generation);
		void FinishProtected(std::uint64_t generation,const WaterRuntimeOwnerAdoption&,const WaterPublication&) noexcept;
		void FailProtected(std::uint64_t generation,bool retry=false) noexcept;
	private:struct State;std::unique_ptr<State> state;
	};
}
