// Detached US2 preparation: copied authored inputs and real resolved resource
// snapshots become immutable owners. No scene, renderer, or asset lookup here.
#pragma once
#include "Water/WaterOutdoorBoundary.h"
#include "Water/WaterOceanBoundary.h"
#include "Water/WaterShoreDepth.h"
#include "Water/WaterWaveAuthoring.h"
#include "Water/WaterWaveField.h"
#include "Water/WaterWaveMesh.h"
namespace TerraEngine::Water
{
	struct WaterOutdoorAuthoredInput
	{
		WaterPreset preset=WaterPreset::Lake;
		WaterBoundaryInput boundary;
		WaterRiverInput river=MakeDefaultWaterRiverInput();
		std::vector<WaterRing> oceanExclusions;
		UUID shoreDepthAsset=EMPTY_UUID;
		WaterAuthoredWaveSettings waves;
	};
	struct WaterPreparedOutdoorBody
	{
		WaterBodyIdentity identity{};
		std::uint64_t componentGeneration=0,transformRevision=0;
		WaterPreset preset=WaterPreset::Lake;
		// Lake uses its finite boundary. River's boundary is projected coverage
		// only: its true nonplanar surface is river->vertices/triangles. Ocean
		// has no fabricated finite rectangle and retains canonical exclusions.
		std::shared_ptr<const WaterPreparedBoundary> boundary;
		std::shared_ptr<const WaterPreparedRiver> river;
		std::shared_ptr<const WaterPreparedOceanBoundary> ocean;
		std::shared_ptr<const WaterShoreDepth> shoreDepth;
		std::shared_ptr<const WaterPreparedWaveField> waveField;
		std::shared_ptr<const WaterWaveMesh> waveMesh;
		double uniformBottomDepthMetres=1.5;
		// Finite bodies include their authored bottom. Ocean leaves this false;
		// only a real view/frustum owner can request bounded clipmap reach.
		bool hasFiniteBounds=false;
		Scene::WorldPosition boundsMinimum{},boundsMaximum{};
	};
	enum class WaterOutdoorReason : std::uint8_t
	{
		None,InvalidIdentity,UnsupportedPreset,InvalidValue,GeometryRejected,
		WorldCoordinateFailure,MissingDepthResource,DepthResourceMismatch,
		DepthRejected,UnsupportedRiverDepthOverride,InvalidPreparedState,WavePreparationRejected,WaveBudgetExceeded
	};
	struct WaterOutdoorPreparationResult
	{
		WaterOutdoorReason reason=WaterOutdoorReason::None;
		WaterGeometryReason geometryReason=WaterGeometryReason::None;
		WaterRiverReason riverReason=WaterRiverReason::None;
		WaterOceanReason oceanReason=WaterOceanReason::None;
		WaterDepthReason depthReason=WaterDepthReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterPreparedBody> body;
		[[nodiscard]] bool Succeeded() const noexcept { return reason==WaterOutdoorReason::None&&bool(body); }
	};
	// Source identity/attachment/resources/appearance are copied unchanged.
	// Owner is canonical effective position; authored boundary yaw already
	// includes the permitted horizontal owner rotation. Resolve optional depth
	// into its true world-XZ input on the resource owner before calling this.
	[[nodiscard]] TERRAENGINE_API WaterOutdoorPreparationResult PrepareWaterOutdoorBody(const WaterPreparedBody& source,
		const WaterOutdoorAuthoredInput& authored,const Scene::WorldPosition& owner,
		std::shared_ptr<const WaterShoreDepthInput> resolvedDepth={});
	// Reusable retained-owner check for worker/native admission. This does not
	// assert that the renderer supports River triangles or Ocean clipping yet.
	[[nodiscard]] TERRAENGINE_API bool MatchesWaterOutdoorBody(const WaterPreparedBody& body) noexcept;
	// Per-body query uses the same checked geometry; publication-level code
	// validates lifecycle and performs the common priority/UUID tie-break.
	[[nodiscard]] TERRAENGINE_API WaterSampleResult SampleWaterOutdoorBody(const WaterPreparedBody& body,
		const WaterTime& time,const Scene::WorldPosition& position,WaterSampleDomain domain) noexcept;
	// Return the already evaluated wave only for a successful eligible sample.
	// This preserves exact inputs and avoids repeating dispersion/phase work.
	[[nodiscard]] TERRAENGINE_API WaterSampleResult SampleWaterOutdoorBody(const WaterPreparedBody& body,
		const WaterTime&,const Scene::WorldPosition&,WaterSampleDomain,std::optional<WaveSample>* evaluatedWave) noexcept;

}
