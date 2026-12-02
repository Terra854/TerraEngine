// Pure source emission/ballistic ownership. No live provider or scene access.
#pragma once
#include "Components/WaterSourceComponent.h"
#include "Water/WaterDisturbance.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterSourceTraversal.h"
#include <functional>
namespace TerraEngine::Water
{
	enum class WaterSourceRuntimeReason : std::uint8_t { None,Invalid,Stale,Retired,Incomplete,Unsupported,Capacity,QueryFailure };
	struct WaterSourceRecipe
	{
		SourceTraversal::SourceKey source;
		std::uint64_t authoredRevision=0;
		WaterSourceWorldOutlet outlet;
		bool enabled=false;
		double flowCubicMetresPerSecond=0,speedMetresPerSecond=0;
	};
	struct WaterSourceEmission
	{
		std::shared_ptr<const WaterSourceRecipe> recipe;
		std::uint64_t sequence=0;
		double providerBirthSeconds=0,durationSeconds=0,volumeCubicMetres=0;
		glm::dvec3 initialVelocity{0},gravity{0};
	};
	struct WaterSourceParcel
	{
		std::shared_ptr<const WaterSourceEmission> emission;
		double headAgeSeconds=0;
		Scene::WorldPosition head,tail;
	};
	struct WaterSourceSweep
	{
		std::shared_ptr<const WaterSourceEmission> emission;
		std::shared_ptr<const WaterSurfaceState> water;
		SourceTraversal::SegmentKey key;
		double beginAgeSeconds=0,endAgeSeconds=0;
		Scene::WorldPosition start,end;
	};
	enum class WaterSourceWetStatus : std::uint8_t { Complete,Incomplete,Unsupported,Invalid };
	struct WaterSourceWetReceipt
	{
		WaterSourceSweep sweep;
		WaterSourceWetStatus status=WaterSourceWetStatus::Incomplete;
		std::vector<SourceTraversal::WetCandidate> candidates;
	};
	struct WaterSourceSolidReceipt
	{
		WaterSourceSweep sweep;
		SourceTraversal::SolidReceipt receipt;
	};
	struct WaterSourceQueries
	{
		// Complete requires a genuine continuous classifier/provider query for
		// this exact arc/owner/tick, not an endpoint test or an arbitrary flag.
		std::function<WaterSourceWetReceipt(const WaterSourceSweep&)> wet;
		std::function<WaterSourceSolidReceipt(const WaterSourceSweep&)> solid;
	};
	struct WaterSourceRuntimeSettings
	{
		glm::dvec3 gravityMetresPerSecondSquared{0,-9.81,0};
		double maximumStepSeconds=.05,maximumLifetimeSeconds=4;
		std::uint32_t maximumParcels=256,maximumWetCandidates=64;
		std::uint64_t firstSequence = 1;
	};
	struct WaterSourceRuntimeStep
	{
		SourceTraversal::SegmentKey key; // segmentSequence is assigned per parcel.
		double beginProviderSeconds=0,endProviderSeconds=0;
		WaterTime dispatchTarget;
		std::optional<Physics::PhysicsBodyHandle> sourceBodyExclusion;
	};
	struct WaterSourceRuntimeState
	{
		std::shared_ptr<const WaterSourceRecipe> recipe;
		SourceTraversal::SegmentKey lastStep;
		double endProviderSeconds=0;
		std::uint64_t nextSequence=1;
		std::vector<WaterSourceParcel> parcels,previousParcels;
	};
	struct WaterSourceImpact
	{
		SourceTraversal::SegmentKey key;
		std::shared_ptr<const WaterSourceEmission> emission;
		WaterStillSample surface;
		std::uint64_t publicationRevision=0,bodyComponentGeneration=0;
		glm::dvec3 relativeVelocityMetresPerSecond{0};
		double intervalFraction=0;
		WaterRippleImpulse impulse;
	};
	struct WaterSourceRuntimeResult
	{
		WaterSourceRuntimeReason reason=WaterSourceRuntimeReason::Invalid;
		std::shared_ptr<const WaterSourceRuntimeState> state;
		std::vector<WaterSourceImpact> impacts;
		std::uint32_t blocked=0,missed=0,expired=0;
	};
	[[nodiscard]] TERRAENGINE_API std::shared_ptr<const WaterSourceRecipe> PrepareWaterSourceRecipe(const WaterSourceComponent&,
		const Scene::WorldPose&,const SourceTraversal::SourceKey&,std::uint64_t authoredRevision);
	[[nodiscard]] TERRAENGINE_API Scene::WorldCoordinateResult SampleWaterSourceBallistic(const WaterSourceEmission&,double ageSeconds);
	// Real analytic continuous roots for still flat bounded Pool only. Dynamic
	// disturbances/outdoor require their own exact solver; never flatten waves.
	[[nodiscard]] TERRAENGINE_API WaterSourceWetReceipt TraceStillWaterSource(const WaterSourceSweep&);
	// A vertical column is an exact constant-XZ height on the current Water
	// publication. This can include the real displaced Pool or outdoor top.
	[[nodiscard]] TERRAENGINE_API WaterSourceWetReceipt TraceWaterSourceColumn(const WaterSourceSweep&);
	[[nodiscard]] TERRAENGINE_API WaterSourceRuntimeResult AdvanceWaterSource(std::shared_ptr<const WaterSourceRuntimeState>,
		std::shared_ptr<const WaterSourceRecipe>,std::shared_ptr<const WaterSurfaceState>,
		const SourceTraversal::SourceKey& protectedCurrent,const WaterSourceRuntimeStep&,
		const WaterSourceQueries&,const WaterSourceRuntimeSettings& = {});
}


