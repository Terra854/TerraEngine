// Private native Source ingress. Managed Existing and Contact kernels stay unchanged.
#pragma once
#include "Water/WaterSourceRuntime.h"
namespace TerraEngine::Water
{
	inline constexpr auto kWaterSourceRippleDomain=static_cast<WaterRippleIngressDomain>(2);
	inline constexpr std::size_t kMaximumWaterSourceRippleSources=32;
	enum class WaterSourceScatterReason { Ready,NoImpulse,Invalid,Stale,UnsupportedBoundary,UnsupportedScale };
	struct WaterSourceScatterNode {std::uint32_t x=0,z=0;double velocityDelta=0;};
	class WaterSourceSubcellScatter;
	struct WaterSourceScatterResult {WaterSourceScatterReason reason=WaterSourceScatterReason::Invalid;std::shared_ptr<const WaterSourceSubcellScatter> scatter;};
	// The caller must supply a row copied only from a genuinely completed source
	// group. These retained DTOs preserve authority; this helper creates none.
	WaterSourceScatterResult PrepareWaterSourceSubcellScatter(std::shared_ptr<const WaterRippleGrid>,
		std::shared_ptr<const WaterSourceStepRow>,std::shared_ptr<const WaterSurfaceState>,std::size_t,WaterTime);
	class WaterSourceSubcellScatter
	{
	public:
		std::shared_ptr<const WaterRippleGrid> Grid() const noexcept{return grid;}
		const WaterRippleImpulse& Impulse() const noexcept{return row->impacts[index].impulse;}
		const auto& Nodes() const noexcept{return nodes;}
		double IntegratedVelocityArea() const noexcept{return integral;}
		WaterTime Target() const noexcept{return target;}
	private:
		friend WaterSourceScatterResult PrepareWaterSourceSubcellScatter(std::shared_ptr<const WaterRippleGrid>,std::shared_ptr<const WaterSourceStepRow>,std::shared_ptr<const WaterSurfaceState>,std::size_t,WaterTime);
		WaterSourceSubcellScatter()=default;
		std::shared_ptr<const WaterRippleGrid> grid;
		std::shared_ptr<const WaterSourceStepRow> row;
		std::shared_ptr<const WaterSurfaceState> water;
		std::size_t index=0;WaterTime target;double integral=0;
		std::array<WaterSourceScatterNode,4> nodes;
	};
	// Detached atomic solve. A failed Source never consumes its sequence in the
	// prior owner. Replay domains have independent budgets and cannot alias.
	class WaterContactSubcellScatter;
	WaterRippleResult AdvanceWaterRipplesWithSources(std::shared_ptr<const WaterRippleFrame>,WaterTime,std::uint32_t,
		WaterRippleIngressBatch,std::span<const std::shared_ptr<const WaterSourceSubcellScatter>>,
		std::span<const std::shared_ptr<const WaterContactSubcellScatter>> = {});
	// Normal pool preparation adapter; untouched callers forward no Source plans.
	WaterPoolBodyPreparationResult PrepareWaterPoolBodyDisturbanceWithSources(const WaterPreparedBody&,
		const WaterBodyDisturbanceState*,WaterTime,std::span<const WaterTime>,std::shared_ptr<const WaterPoolDisturbanceControls>,
		std::span<const WaterRippleImpulse>,std::shared_ptr<const WaterPoolPreparedResources>,std::span<const WaterRippleImpulse>,
		std::span<const std::shared_ptr<const WaterSourceSubcellScatter>>,
		std::span<const std::shared_ptr<const WaterContactSubcellScatter>> = {});

}
