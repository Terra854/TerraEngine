// Detached geometry only. A caller must separately authenticate each piece
// against a completed provider trajectory; endpoints alone grant no authority.
#pragma once
#include "Water/WaterKinematicContact.h"
namespace TerraEngine::Water
{
	struct WaterContactLinearPiece
	{
		Scene::WorldPosition from,to;
		double beginFraction=0,endFraction=1;
	};
	inline constexpr std::size_t kMaximumWaterContactPieces=32;
	struct WaterPiecewiseContactResult
	{
		WaterKinematicContactReason reason=WaterKinematicContactReason::Invalid;
		std::shared_ptr<const WaterInteractionContactFrame> contact;
	};
	// Outdoor-only eligibility. The owner must retain an actually prepared calm
	// Lake/River field and finite footprint. Active waves, linked variable-depth
	// Lake grids and uncertified owners need their own continuous classifier.
	[[nodiscard]] TERRAENGINE_API bool IsCalmFiniteWaterContactBody(const WaterPreparedBody&) noexcept;
	// Pieces cover [0,1] with exact continuous canonical endpoints. Every signed
	// threshold/footprint cut is solved per piece, and derivatives use that
	// piece's duration. A gap, correction or teleport rejects the whole result.
	TERRAENGINE_API WaterPiecewiseContactResult PrepareWaterPiecewiseContact(
		std::shared_ptr<const WaterSurfaceState>,const ContactDraft::SourceKey&,
		const ContactDraft::SourceKey& protectedCurrent,const ContactDraft::StepKey&,
		const ContactDraft::History&,std::span<const WaterContactLinearPiece>,
		double elapsedSeconds,double halfThicknessMetres=.1);
}
