// Detached interaction reduction. Provider admission remains the caller's job;
// no Physics step, live ECS read, configured Water time or renderer is invented.
#pragma once
#include "Water/WaterDisturbance.h"
#include "Water/WaterFoam.h"
#include "WaterContactDraft.h"
namespace TerraEngine::Water
{
	enum class InteractionReason : std::uint8_t { None,Invalid,Stale,ContactFailure,Reset,Retired,Limit };
	enum class InteractionMarkKind : std::uint8_t { Wake,Splash };
	struct WaterInteractionContactFrame
	{
		std::shared_ptr<const WaterSurfaceState> water;
		ContactDraft::SourceKey source;
		ContactDraft::StepKey step;
		ContactDraft::History prior;
		std::vector<ContactDraft::Probe> probes;
		ContactDraft::Result contact;
	};
	struct WaterInteractionMark
	{
		WaterBodyIdentity body;
		std::uint64_t componentGeneration=0,transformRevision=0,sequence=0,providerTick=0;
		Scene::WorldPosition position;
		WaterTime time;
		InteractionMarkKind kind=InteractionMarkKind::Wake;
		double radiusMetres=0,intensity=0;
		ContactDraft::SourceKey source;
	};
	struct WaterInteractionSettings
	{
		// Physical copied object dimensions, not screen size or camera distance.
		double lengthMetres=1,widthMetres=.4,thicknessMetres=.2;
		double minimumWakeSpeed=.05,maximumSpeed=100,maximumElapsedSeconds=.1;
		double wakeGain=.1,splashGain=.1,maximumImpulseVelocity=1,maximumMarkRadius=5;
	};
	struct WaterInteractionState
	{
		std::shared_ptr<const WaterInteractionContactFrame> current,previous;
		std::uint64_t nextSequence=1;
	};
	struct WaterInteractionReduction
	{
		InteractionReason reason=InteractionReason::Invalid;
		std::shared_ptr<const WaterInteractionState> state;
		std::vector<WaterRippleImpulse> impulses;
		std::vector<WaterInteractionMark> marks;
	};
	// This copies the complete actual classifier output. qualifiedSweepComplete
	// must come from the provider's bounded swept-search proof, never endpoints.
	[[nodiscard]] std::shared_ptr<const WaterInteractionContactFrame> PrepareWaterInteractionContact(
		std::shared_ptr<const WaterSurfaceState>,const ContactDraft::SourceKey& captured,
		const ContactDraft::SourceKey& protectedCurrent,const ContactDraft::StepKey&,
		const ContactDraft::History&,std::span<const ContactDraft::Probe>,bool qualifiedSweepComplete);
	struct WaterInteractionSplashSelection {std::span<const std::size_t> eventIndices;};
	struct WaterObjectSplashSelection {
		InteractionReason reason=InteractionReason::Invalid;
		std::vector<std::vector<std::size_t>> eventIndicesByPoint;
	};
	// Aggregate exact point timelines for one selected Water body. Coincident
	// transitions apply together; only dry->occupied and occupied->dry select a
	// splash representative. Existing sample histories remain independently owned.
	[[nodiscard]] WaterObjectSplashSelection SelectWaterObjectSplashes(
		std::span<const std::shared_ptr<const WaterInteractionContactFrame>>,const WaterInteractionSettings& = {});
	// Exact elapsed provider substep and next Water target are supplied, not
	// inferred from render frames. Rejection retains the complete prior owner.
	[[nodiscard]] WaterInteractionReduction ReduceWaterInteraction(std::shared_ptr<const WaterInteractionState>,
		std::shared_ptr<const WaterInteractionContactFrame>,const ContactDraft::SourceKey& protectedCurrent,
		double elapsedProviderSeconds,WaterTime dispatchTarget,const WaterInteractionSettings& = {});
	// Optional bounded native object selection; null preserves point-only callers.
	[[nodiscard]] WaterInteractionReduction ReduceWaterInteraction(std::shared_ptr<const WaterInteractionState>,
		std::shared_ptr<const WaterInteractionContactFrame>,const ContactDraft::SourceKey& protectedCurrent,
		double elapsedProviderSeconds,WaterTime dispatchTarget,const WaterInteractionSettings&,
		const WaterInteractionSplashSelection*);
	[[nodiscard]] WaterInteractionReduction RetireWaterInteraction(std::shared_ptr<const WaterInteractionState>);
	// Optional exact finite foam grid adapter. No domain => no invented cells;
	// mark/body/mask/time mismatch rejects the whole staged deposit list.
	[[nodiscard]] InteractionReason PrepareWaterInteractionFoam(std::span<const WaterInteractionMark>,
		const FoamWetMask&,WaterTime,std::uint64_t firstGlobalFoamSequence,std::vector<FoamDeposit>&);
}

