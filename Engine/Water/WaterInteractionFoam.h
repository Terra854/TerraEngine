// Detached optical deposits from actual completed contact marks. This packet
// never applies a physical impulse or changes the Water surface/depth.
#pragma once
#include "Water/WaterFoamLogical.h"
#include "Water/WaterNativeContactPublication.h"
namespace TerraEngine::Water
{
	enum class InteractionFoamReason : std::uint8_t { None,Invalid,Stale,Capacity };
	// Qualification precedes local-grid selection. Unqualified historical marks
	// cannot force creation or relocation of a logical density domain.
	struct WaterInteractionFoamMarks
	{
		std::shared_ptr<const WaterNativeContactPublication> contacts;
		std::shared_ptr<const WaterSurfaceState> source,target;
		std::shared_ptr<const WaterPreparedBody> body;
		std::vector<WaterInteractionMark> marks;
	};
	struct WaterInteractionFoamMarksResult
	{
		InteractionFoamReason reason=InteractionFoamReason::Invalid;
		std::shared_ptr<const WaterInteractionFoamMarks> sources;
	};
	[[nodiscard]] WaterInteractionFoamMarksResult PrepareWaterInteractionFoamMarks(
		std::shared_ptr<const WaterNativeContactPublication>,std::shared_ptr<const WaterSurfaceState> source,
		std::shared_ptr<const WaterSurfaceState> target,std::shared_ptr<const WaterPreparedBody>,
		std::span<const WaterNativeContactRecipe> protectedCurrent);
	struct WaterInteractionFoamSources
	{
		std::shared_ptr<const WaterNativeContactPublication> contacts;
		std::shared_ptr<const WaterSurfaceState> source,target;
		std::shared_ptr<const WaterFoamDomain> domain;
		std::vector<FoamDeposit> deposits;
	};
	struct WaterInteractionFoamResult
	{
		InteractionFoamReason reason=InteractionFoamReason::Invalid;
		std::shared_ptr<const WaterInteractionFoamSources> sources;
	};
	[[nodiscard]] WaterInteractionFoamResult PrepareWaterInteractionFoamSources(
		std::shared_ptr<const WaterInteractionFoamMarks>,std::shared_ptr<const WaterFoamDomain>);
	// Contact time N feeds only a genuine consecutive foam advance N -> N+1.
	// The protected caller supplies current copied recipes and later rechecks
	// this exact packet's target/domain before adopting the effects publication.
	[[nodiscard]] WaterInteractionFoamResult PrepareWaterInteractionFoamSources(
		std::shared_ptr<const WaterNativeContactPublication>,std::shared_ptr<const WaterSurfaceState> source,
		std::shared_ptr<const WaterSurfaceState> target,std::shared_ptr<const WaterFoamDomain>,
		std::span<const WaterNativeContactRecipe> protectedCurrent);
}
