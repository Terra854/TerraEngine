// Protected Water owner adapter. It prepares copied work; it never steps a
// provider, publishes live scene state, or gives a queued request an Applied ID.
#pragma once
#include "Water/WaterPhysicsRuntimeBridge.h"
#include "Water/WaterDisturbance.h"
#include "Water/WaterSourceRuntime.h"
#include "Water/WaterContactImpulse.h"

namespace TerraEngine::Water
{
	enum class WaterRuntimeOwnerReason : std::uint8_t
	{ None, Dry, Frozen, Invalid, Stale, PendingPhysics, ProviderFailed, UnsupportedProducer, RippleFailure };
	enum class WaterRuntimeImpulseStatus : std::uint8_t { Applied, Dry };
	struct WaterRuntimeImpulseRequest
	{
		std::uint64_t requestId=0,componentGeneration=0,transformRevision=0;
		WaterRippleImpulse impulse;
		// The protected owner adopts only exact prewarmed resources. No grid or
		// refined mesh allocation/reimport is hidden in a provider callback.
		std::shared_ptr<const WaterPoolPreparedResources> resources;
	};
	struct WaterRuntimeImpulseCompletion
	{
		std::uint64_t requestId=0;
		WaterRuntimeImpulseStatus status=WaterRuntimeImpulseStatus::Dry;
		WaterTime time;
	};
	struct WaterRuntimeSourcePreparation
	{
		std::shared_ptr<WaterSourceRuntime> batch;
		std::vector<std::shared_ptr<const WaterPoolPreparedResources>> resources;
	};
	struct WaterRuntimeContactPreparation {
		std::shared_ptr<const std::vector<WaterNativeContactRecipe>> recipes;
		std::shared_ptr<const WaterNativeContactPublication> prior;
		std::vector<std::shared_ptr<const WaterPoolPreparedResources>> resources;
	};
	class TERRAENGINE_API WaterRuntimeKernel final : public WaterPhysicsRuntimeKernel
	{
	public:
		explicit WaterRuntimeKernel(std::vector<WaterRuntimeImpulseRequest> requests, std::size_t maximumTicks,
			WaterRuntimeSourcePreparation sources = {}, std::shared_ptr<const WaterPhysicsObserverFactory> observers = {}, WaterRuntimeContactPreparation contacts = {}, WaterPhysicsGuard contactGuard = {}, std::uint64_t contactInputGeneration = 0, double contactWaterDeltaSeconds = 0);
		std::shared_ptr<const WaterSurfaceState> PrepareTick(std::shared_ptr<const WaterSurfaceState>,WaterTime,
			std::span<const std::shared_ptr<const WaterPhysicsStepCompletion>>) const override;
		std::unique_ptr<WaterPhysicsBoundObserver> CreateObserver(const Physics::PhysicsFrameDescriptor&,
			std::span<const Physics::Backend::PhysicsStepParticipant>) const override;
		// Read only after the Physics worker joined. These are exact retained
		// solver owners, not reconstructed roots labelled with a completed tick.
		bool Owns(const std::shared_ptr<const WaterSurfaceState>&) const noexcept;
		// The consumer reads these roots only after the actual Physics job.
		// Their successful completion still requires the coordinator receipt.
		std::span<const std::shared_ptr<const WaterSurfaceState>> PreparedRoots() const noexcept { return prepared; }
		std::shared_ptr<const WaterSurfaceState> PreparedRoot(WaterTime) const noexcept;
		std::span<const WaterRuntimeImpulseCompletion> PreparedReceipts() const noexcept { return receipts; }
		std::span<const WaterContactImpulseReceipt> PreparedContactReceipts() const noexcept { return contactReceipts; }
		std::shared_ptr<const WaterNativeContactPublication> PreparedContactPublication() const noexcept override { return preparedContacts; }
	private:
		std::shared_ptr<const WaterPhysicsObserverFactory> observers;
		std::vector<WaterRuntimeImpulseRequest> requests;
		WaterRuntimeSourcePreparation sources;
		WaterRuntimeContactPreparation contacts;
		WaterPhysicsGuard contactGuard;
		std::uint64_t contactInputGeneration=0;
		double contactWaterDeltaSeconds=0;
		// Joined Physics preparation alone advances this detached contact prefix.
		mutable std::shared_ptr<const WaterNativeContactPublication> preparedContacts;
		std::size_t maximumTicks=0;
		mutable std::vector<std::shared_ptr<const WaterSurfaceState>> prepared;
		mutable std::vector<WaterRuntimeImpulseCompletion> receipts;
		mutable std::vector<WaterContactImpulseReceipt> contactReceipts;
	};
	struct WaterRuntimeOwnerStage
	{
		WaterRuntimeOwnerReason reason=WaterRuntimeOwnerReason::Invalid;
		WaterPhysicsGuard guard;
		std::shared_ptr<const WaterSurfaceState> authoringBase;
		WaterPublication capturedPublication;
		std::shared_ptr<const WaterPhysicsRuntimeInput> input;
		std::shared_ptr<const WaterRuntimeKernel> kernel;
	};
	struct WaterRuntimeOwnerAdoption
	{
		WaterRuntimeOwnerReason reason=WaterRuntimeOwnerReason::Invalid;
		WaterPublication publication;
		std::vector<WaterRuntimeImpulseCompletion> receipts;
		std::vector<WaterContactImpulseReceipt> contactReceipts;
		bool requiresNewEpoch=false;
	};
	// An unchanged runtime frame reuses the exact last accepted root. This is
	// required by the coordinator's no-rewind/canonical-owner check, and avoids
	// incrementing authored revision solely because a frame was captured again.
	[[nodiscard]] TERRAENGINE_API std::shared_ptr<const WaterSurfaceState> SelectWaterRuntimeBase(
		std::shared_ptr<const WaterSurfaceState> prepared,const WaterPublication& captured) noexcept;
	[[nodiscard]] TERRAENGINE_API WaterRuntimeOwnerStage PrepareWaterRuntimeOwner(
		std::shared_ptr<const WaterSurfaceState> prepared,const WaterPublication& captured,WaterPhysicsGuard,
		std::span<const WaterPhysicsFrameBinding>,std::span<const WaterPhysicsBodyIntent>,
		std::span<const WaterRuntimeImpulseRequest>,std::shared_ptr<const WaterPhysicsInputValidity>,
		std::uint64_t inputGeneration, WaterPhysicsLimits, WaterRuntimeSourcePreparation sources = {},
		std::shared_ptr<const WaterPhysicsObserverFactory> observers = {}, WaterRuntimeContactPreparation contacts = {});
	// Caller first rechecks live owner/body/source provenance at its protected
	// boundary. This pure check then joins actual provider completion to the
	// exact staged input/root. It never treats a pending request as completion.
	[[nodiscard]] TERRAENGINE_API WaterRuntimeOwnerAdoption PrepareWaterRuntimeAdoption(
		const WaterRuntimeOwnerStage&,const std::shared_ptr<const WaterPhysicsRuntimeOutput>&,WaterPhysicsGuard protectedCurrent);
}
