// Water coordinator. Scheduler callbacks alone inspect live scene state;
// readers retain immutable surface owners independent of the next preparation.
#pragma once
#include "Core/SystemBase.h"
#include "Water/WaterTypes.h"
#include <atomic>
#include <memory>
#include <optional>

namespace TerraEngine::Water
{
	struct WaterActorPublication;
	enum class WaterClockMode : std::uint8_t
	{
		Runtime,
		EditPreview
	};
	enum class WaterPublicationStatus : std::uint8_t
	{
		AwaitingCapture,
		Published,
		UnchangedDry,
		InvalidPose,
		CapacityExceeded,
		UnsupportedTransform,
		InvalidBoundary,
		StaleInput,
		InvalidDepthAsset,
		WaveBudgetExceeded
	};
	struct WaterSystemDiagnostics
	{
		WaterPublicationStatus status = WaterPublicationStatus::AwaitingCapture;
		std::size_t activeBodies = 0;
		std::size_t disabledBodies = 0;
		std::size_t preparedBodies = 0;
		std::size_t reusedBodies = 0;
	};
	// A preview command identifies a specific retained component and epoch.
	// Its requested position stays canonical while preparation completes.
	struct WaterPreviewImpulse
	{
		WaterBodyIdentity body;
		std::uint64_t componentGeneration = 0;
		std::uint64_t transformRevision = 0;
		std::uint64_t epoch = 0;
		Scene::WorldPosition position{};
		double radiusMetres = 0.3;
		double velocityMetresPerSecond = 0.2;
	};

	enum class WaterPreviewImpulseStatus : std::uint8_t
	{ Pending, Applied, Dry, Invalid, Stale, PreparationFailed };

	struct WaterPreviewImpulseReceipt
	{
		std::uint64_t requestId = 0;
		WaterPreviewImpulseStatus status = WaterPreviewImpulseStatus::Pending;
		WaterTime appliedAt{};
		std::uint64_t publicationRevision = 0;
	};

	class TERRAENGINE_API WaterSystem final : public SystemsBase
	{
	public:
		WaterSystem();
		~WaterSystem() override;
		static WaterSystem& Instance();
		void Initialize() override;
		void Shutdown() override;
		void Update(float deltaTime) override;
		std::string SystemName() override;
		Scheduling::SystemDeclaration SchedulerDeclaration() override;
		std::vector<Scheduling::FrameWorkloadDeclaration> DeclareFrameWorkloads(float deltaTime) override;
		// MainEngine sets this before frame declaration. Paused Play is runtime;
		// runtime ticks are deliberately not fabricated from render delta time.
		void SetClockMode(WaterClockMode mode) noexcept;
		// Parent enables this only after T050/T051 provider/scheduler integration.
		// EditPreview ignores it. This is a protected host setting, not C# ABI.
		void EnableRuntimePhysics(bool enabled) noexcept;
		// Submission only queues copied inputs. Applied receipts refer to the
		// actual future fixed tick committed after preparation, never the enqueue time.
		[[nodiscard]] std::uint64_t QueuePreviewImpulse(WaterPreviewImpulse impulse);
		[[nodiscard]] std::optional<WaterPreviewImpulseReceipt> ReadPreviewImpulse(std::uint64_t requestId) const;
		[[nodiscard]] WaterPublication AcquirePublication() const noexcept;
		// Managed runtime must never sample the previous Scene View preview.
		[[nodiscard]] std::shared_ptr<const WaterSurfaceState> AcquireRuntimePublication() const noexcept;
		void RevokeRuntimePublication() noexcept;
		void RevalidateRuntimeScene(std::uint64_t sceneGeneration) noexcept;
		[[nodiscard]] WaterSystemDiagnostics AcquireDiagnostics() const noexcept;
		std::shared_ptr<const WaterActorPublication> AcquireActorPublication() const noexcept;

	private:
		struct State;
		std::unique_ptr<State> state;
		std::atomic<WaterClockMode> requestedClock{WaterClockMode::Runtime};
		void CaptureProtected(float deltaTime);
		void CapturePreviewImpulses();
		void PrepareRange(std::size_t chunk);
		void CommitPreparedProtected();
		void PrepareWaveEffects();
		void PublishProtected();
		void StageRuntimePhysicsProtected();
	};
} // namespace TerraEngine::Water
