// Binary/numeric validation is pure and never queues an impulse or advances time.
#pragma once
#include "WaterBodyManagedAbi.h"
namespace TerraEngine::Water::ManagedBody
{
	enum class ImpulseReason:std::uint32_t {None,Header,Identity,Position,Excitation,Expected,StaleScene,StaleEpoch,StalePublication,StaleBody,Disabled,UnsupportedPreset,PendingResources,Dry,Unavailable,ResourcePreparationFailed};
	inline constexpr double kManagedMaximumImpulseVelocity=10.0;
	TERRAENGINE_API ImpulseReason ValidateImpulseShape(const NativeWaterImpulseRequest&) noexcept;
}
