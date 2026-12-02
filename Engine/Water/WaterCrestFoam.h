// Detached crest/foam preparation from one real retained Coast wave owner.
#pragma once
#include "Water/WaterWaveField.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterFoam.h"
namespace TerraEngine::Water
{
	enum class CrestFoamReason : std::uint8_t { None,Invalid,Stale,SampleFailure,Capacity };
	struct WaveCrestProbe { std::uint64_t stableId=0;Scene::WorldPosition position; };
	struct WaveCrestFoamSettings
	{
		double minimumSpillSteepness=.22,minimumHeightDepthRatio=.55;
		double minimumDepthMetres=.025,maximumRadiusMetres=.25;
		double maximumCoverageRatePerSecond=2,maximumElapsedSeconds=.1;
		std::uint32_t maximumActors=256;
	};
	// Distinguish real local steepness whitecapping from shallow-depth spilling.
	enum class WaveBreakingReason : std::uint8_t {None=0,Steepness=1,ShallowDepth=2};
	[[nodiscard]] constexpr bool HasWaveBreakingReason(WaveBreakingReason value,WaveBreakingReason reason) noexcept
	{return reason!=WaveBreakingReason::None&&(static_cast<unsigned>(value)&static_cast<unsigned>(reason))==static_cast<unsigned>(reason);}
	struct WaveSpillActor
	{
		std::uint64_t probeId=0;
		Scene::WorldPosition position; // Actual sampled crest, never mean plane.
		glm::dvec3 physicalNormal{0,1,0};
		glm::dvec2 travelDirection{0};
		double radiusMetres=0,halfWidthMetres=0,strength=0;
		double physicalHeightMetres=0,wavelengthMetres=0,depthMetres=0;
		WaveBreakingReason breakingReasons=WaveBreakingReason::None;
		bool operator==(const WaveSpillActor&) const = default;
	};
	struct WaveFoamInjection
	{
		std::uint64_t probeId=0;
		Scene::WorldPosition position;
		double coverageRatePerSecond=0,amount=0; // Optical density only, not height.
		WaveBreakingReason breakingReasons=WaveBreakingReason::None;
	};
	struct WaveCrestFoamPacket
	{
		std::shared_ptr<const WaterSurfaceState> publication;
		std::shared_ptr<const WaterPreparedBody> body;
		std::shared_ptr<const WaterPreparedWaveField> field;
		WaterTime time,previousTime;
		double elapsedSeconds=0;
		bool diffuseFoamEnabled=false; // Optical control, independent of actual spill geometry.
		std::vector<WaveSpillActor> spills;
		std::vector<WaveFoamInjection> foam;
		std::uint32_t steepnessBreakCount=0,shallowBreakCount=0; // Sources, never inferred GPU visibility.
	};
	struct WaveCrestFoamResult
	{
		CrestFoamReason reason=CrestFoamReason::Invalid;
		std::shared_ptr<const WaveCrestFoamPacket> packet;
	};
	// The caller supplies actual completed logical clock pair and canonical source probes.
	// Stable IDs are geometry/grid identities, not screen pixels/camera offsets.
	[[nodiscard]] WaveCrestFoamResult PrepareWaveCrestFoam(std::shared_ptr<const WaterSurfaceState>,
		std::shared_ptr<const WaterPreparedBody>,const WaterTime& expected,const WaterTime& previousCompletedTime,
		std::span<const WaveCrestProbe>,const WaveCrestFoamSettings& = {});
	struct WaveSpillVertex
	{
		Scene::WorldPosition position;
		glm::dvec3 normal{0,1,0};
		double diffuseCoverage=0; // Authored optical strength before the rasterized feather.
	};
	// Attached bounded arc, u[0,1], lateral v[-1,1]. It adds optional geometry;
	// it does not alter or replace the gameplay/primary displaced heightfield.
	[[nodiscard]] std::optional<WaveSpillVertex> SampleWaveSpill(const WaveCrestFoamPacket&,
		const WaveSpillActor&,double u,double v);
	// Batch the same u-major arc grid without changing its per-point wet/optical
	// gates. Invalid dimensions leave output untouched; stale sources yield empty samples.
	[[nodiscard]] bool SampleWaveSpillGrid(const WaveCrestFoamPacket&,const WaveSpillActor&,
		std::uint32_t alongSegments,std::uint32_t lateralSegments,std::span<std::optional<WaveSpillVertex>>);
	// Deposit into a real exact wet domain. Globally unique sequence ranges are
	// caller-owned because the existing FoamDeposit ABI has no source UUID.
	[[nodiscard]] CrestFoamReason PrepareWaveCrestFoamDeposits(const WaveCrestFoamPacket&,const FoamWetMask&,
		std::uint64_t firstGlobalSequence,std::vector<FoamDeposit>&);
}
