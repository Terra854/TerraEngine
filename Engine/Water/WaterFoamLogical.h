// Detached finite foam domain, logical owner and native vertex coverage packet.
#pragma once
#include "Water/WaterCrestFoam.h"
namespace TerraEngine::Water
{
	enum class FoamOwnerReason : std::uint8_t {None,Invalid,Stale,MissingDomain,Capacity,Reset,Disabled,TransportFailure};
	struct FoamDomainGrid
	{
		Scene::WorldPosition origin;
		std::uint32_t width=0,height=0;
		double spacingMetres=.1;
		std::uint64_t revision=0;
	};
	struct WaterFoamDomain
	{
		std::shared_ptr<const WaterPreparedBody> body;
		std::vector<std::shared_ptr<const WaterPreparedBody>> bodyOwners;
		std::shared_ptr<const FoamWetMask> mask;
		WaterResourceIdentity maskResource{}; // Optional actual resolved authoring input.
		bool sourceLocal=false; // Bounded optical detail, never a physical body boundary.
		// Default sampling is prepared once with this immutable wet/depth domain.
		std::optional<std::vector<WaveCrestProbe>> defaultCrestProbes;
	};
	struct WaterFoamLogicalState
	{
		std::shared_ptr<const WaterFoamDomain> domain;
		std::shared_ptr<const WaterSurfaceState> publication;
		std::shared_ptr<const FoamField> current,previous;
		std::shared_ptr<const WaveCrestFoamPacket> crestSources;
		bool enabled=true;
	};
	struct WaterFoamOwnerSettings
	{
		bool enabled=true;
		std::uint32_t maximumCrestProbes=128;
		WaveCrestFoamSettings crest;
		FoamSettings transport;
	};
	template<class T> struct FoamOwnerResult {FoamOwnerReason reason=FoamOwnerReason::Invalid;std::shared_ptr<const T> value;};
// Empty spans preserve the built-in unity weights. A worker copies these
	// resolved numeric inputs; it never retains caller spans or opens an asset.
	struct FoamDomainMaskInput
	{
		std::span<const double> formationAttenuation,presentationAttenuation;
		WaterResourceIdentity resource{}; // Nil for direct authored numeric masks.
	};
	struct WaterInteractionMark;
	struct WaterFoamLocalPreparation
	{
		FoamOwnerReason reason=FoamOwnerReason::Invalid;
		std::shared_ptr<const WaterFoamDomain> domain;
		std::shared_ptr<const WaterFoamLogicalState> prior;
		bool reused=false;
	};
	// Exact aligned local coverage includes every nonzero prior cell plus the
	// next transport stencil. Only zero cells may be cropped during relocation.
	// No input and no retained density returns Disabled without allocating a grid.
	[[nodiscard]] WaterFoamLocalPreparation PrepareWaterFoamLocalDomain(
		std::shared_ptr<const WaterSurfaceState> source,std::shared_ptr<const WaterPreparedBody>,
		std::span<const WaterInteractionMark>,std::shared_ptr<const WaterFoamLogicalState> prior,
		double spacingMetres,double elapsedSeconds,std::uint32_t maximumCells);
	// The finite region is computational coverage, never a fabricated Ocean
	// boundary. Grid can come only from a real finite body or ShoreDepth below.
	[[nodiscard]] FoamOwnerResult<WaterFoamDomain> PrepareWaterFoamDomain(std::shared_ptr<const WaterSurfaceState>,
		std::shared_ptr<const WaterPreparedBody>,const FoamDomainGrid&);
// Optional resolved authored mask. A nonnil resource must match this exact
	// prepared body's retained resource list; malformed input publishes nothing.
	[[nodiscard]] FoamOwnerResult<WaterFoamDomain> PrepareWaterFoamDomain(std::shared_ptr<const WaterSurfaceState>,
		std::shared_ptr<const WaterPreparedBody>,const FoamDomainGrid&,const FoamDomainMaskInput&);
	[[nodiscard]] std::optional<FoamDomainGrid> WaterFoamFiniteGrid(const WaterPreparedBody&,double spacingMetres,std::uint64_t revision);
	[[nodiscard]] std::optional<FoamDomainGrid> WaterFoamShoreGrid(const WaterPreparedBody&,std::uint64_t revision);
	[[nodiscard]] CrestFoamReason PrepareWaterFoamCrestSources(const WaterFoamDomain&,std::shared_ptr<const WaterSurfaceState>,
		WaterTime previousCompleted,std::uint32_t maximumProbes,const WaveCrestFoamSettings&,
		std::shared_ptr<const WaveCrestFoamPacket>&);
	[[nodiscard]] FoamOwnerResult<WaterFoamLogicalState> AdvanceWaterFoamOwner(std::shared_ptr<const WaterFoamLogicalState>,
		std::shared_ptr<const WaterFoamDomain>,std::shared_ptr<const WaterSurfaceState>,WaterTime previousCompleted,
		const WaterFoamOwnerSettings& = {},std::shared_ptr<const WaveCrestFoamPacket> preparedCrests = {});
	// Exact completed interaction deposits are optical input for the previous
	// logical tick. The original overload forwards no external work.
	[[nodiscard]] FoamOwnerResult<WaterFoamLogicalState> AdvanceWaterFoamOwner(std::shared_ptr<const WaterFoamLogicalState>,
		std::shared_ptr<const WaterFoamDomain>,std::shared_ptr<const WaterSurfaceState>,WaterTime previousCompleted,
		const WaterFoamOwnerSettings&,std::shared_ptr<const WaveCrestFoamPacket>,std::span<const FoamDeposit>);
}
