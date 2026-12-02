// Effects are a sibling of Water state, never a back-pointer inside that state.
#pragma once
#include "Water/WaterFoamLogical.h"
namespace TerraEngine::Water
{
	struct WaterInteractionFoamSources;
	struct WaterNativeContactPublication;
	struct WaterNativeContactRecipe;
	// Borrow the captured recipes only while a worker prepares the next
	// effect root. The resulting source packet retains the native receipts.
	struct WaveEffectsInteractionInput
	{
		std::shared_ptr<const WaterNativeContactPublication> contacts;
		std::span<const WaterNativeContactRecipe> recipes;
	};
	enum class WaveEffectsReason : std::uint8_t {None,Invalid,Stale,Capacity,PreparationFailed};
	enum class WaveEffectsBodyGate : std::uint8_t {Prepared,Disabled,Still,NoDomain,NoWetCoverage,AwaitingPreviousOwner,SourceChanged};
	struct WaveEffectsBody
	{
		std::shared_ptr<const WaterPreparedBody> body;
		WaveEffectsBodyGate gate=WaveEffectsBodyGate::Disabled;
		std::shared_ptr<const WaterFoamDomain> domain;
		std::shared_ptr<const WaterFoamLogicalState> foam;
		std::shared_ptr<const WaterInteractionFoamSources> interactionSources;
		std::shared_ptr<const WaveCrestFoamPacket> crests;
		std::shared_ptr<const FoamField> retiredDensity;
		std::shared_ptr<const WaveCrestFoamPacket> retiredCrests;
		bool foamEnabled=false,spillsEnabled=false,domainReused=false,interactionOnly=false;
		bool interactionCapacityLimited=false; // Ambient allocation has priority; no coarse local fallback.
		std::uint32_t probeBudget=0;
	};
	struct WaveEffectsRetiredBody
	{
		std::shared_ptr<const WaterPreparedBody> body;
		std::shared_ptr<const FoamField> density;
		std::shared_ptr<const WaveCrestFoamPacket> crests;
	};
	struct WaveEffectsPublication
	{
		std::shared_ptr<const WaterSurfaceState> currentWater,previousCompletedWater;
		std::vector<WaveEffectsBody> bodies;
		std::vector<WaveEffectsRetiredBody> retiredBodies;
		std::uint32_t reservedCells=0,reservedCrestProbes=0,preparedDomains=0,reusedDomains=0;
	};
	struct WaveEffectsSettings
	{
		bool enabled=true,foamEnabled=true,spillsEnabled=true;
		double finiteCellSpacingMetres=.1;
		std::uint32_t maximumBodies=8,maximumTotalCells=65536,maximumTotalCrestProbes=256;
		WaterFoamOwnerSettings foam;
	};
	struct WaveEffectsResult
	{
		WaveEffectsReason reason=WaveEffectsReason::Invalid;
		std::shared_ptr<const WaveEffectsPublication> candidate,lastValid;
		UUID offendingBody{};
		bool elided=false;
	};
	[[nodiscard]] WaveEffectsBodyGate ClassifyWaveEffectsBody(const WaterPreparedBody&,const WaveEffectsSettings&);
	[[nodiscard]] bool AllowsWaterInteractionFoam(const WaterPreparedBody&,const WaveEffectsSettings&);
	[[nodiscard]] bool HasWaveEffectsDemand(const WaterSurfaceState&,const WaveEffectsPublication*,const WaveEffectsSettings&);
	// Called only on genuine completed-root pairs. No tick subtraction/copy can
	// substitute for the preceding actual state. No live scene/provider access.
	[[nodiscard]] WaveEffectsResult PrepareWaveEffectsPublication(std::shared_ptr<const WaterSurfaceState> current,
		std::shared_ptr<const WaterSurfaceState> previousCompleted,std::shared_ptr<const WaveEffectsPublication> prior,
		const WaveEffectsSettings& = {}, const WaveEffectsInteractionInput& = {});
	// Protected producer adoption must call this exact-pointer check. A stale
	// lastValid root is not current effects for a newly published Water state.
	[[nodiscard]] bool MatchesWaveEffectsPublication(const WaveEffectsPublication&,const WaterPublication&) noexcept;
}
