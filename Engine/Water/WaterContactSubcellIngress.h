// Immutable native Contact deposition. The selector owns source-currentness;
// this packet retains the exact completed authority and never fabricates it.
#pragma once
#include "Water/WaterDisturbance.h"
namespace TerraEngine::Water
{
	struct WaterNativeContactPublication;
	struct WaterContactScatterNode {std::uint32_t x=0,z=0;double velocityDelta=0;};
	enum class WaterContactScatterReason : std::uint8_t {Ready,NotSubcell,UnsupportedBoundary,InvalidAuthority,Stale,InvalidAmplitude};
	class WaterContactSubcellScatter;
	struct WaterContactScatterResult {WaterContactScatterReason reason=WaterContactScatterReason::InvalidAuthority;std::shared_ptr<const WaterContactSubcellScatter> scatter;};
	TERRAENGINE_API WaterContactScatterResult PrepareWaterContactSubcellScatter(std::shared_ptr<const WaterRippleGrid>,
		std::shared_ptr<const WaterNativeContactPublication>,std::size_t rowIndex,std::size_t impulseIndex,WaterTime target);
	class WaterContactSubcellScatter
	{
	public:
		std::shared_ptr<const WaterRippleGrid> Grid() const noexcept{return grid;}
		TERRAENGINE_API const WaterRippleImpulse& Impulse() const noexcept;
		const auto& Nodes() const noexcept{return nodes;}
		WaterTime Target() const noexcept{return target;}
		double IntegratedVelocityArea() const noexcept{return integral;}
	private:
		friend TERRAENGINE_API WaterContactScatterResult PrepareWaterContactSubcellScatter(std::shared_ptr<const WaterRippleGrid>,std::shared_ptr<const WaterNativeContactPublication>,std::size_t,std::size_t,WaterTime);
		WaterContactSubcellScatter()=default;
		std::shared_ptr<const WaterRippleGrid> grid;
		std::shared_ptr<const WaterNativeContactPublication> authority;
		std::size_t rowIndex=0,impulseIndex=0;
		WaterTime target;double integral=0;
		std::array<WaterContactScatterNode,4> nodes;
	};
}
