// Game View preview owns transient project intent, separate from Game settings.
#pragma once

#include "Core/Export.h"
#include "GraphicsSettingsTypes.h"

namespace TerraEngine::Renderer::GraphicsSettings
{
	enum class GameViewGraphicsStatus : std::uint8_t { WaitingForCamera, Ready, Pending, Rejected };
	enum class GameViewGraphicsSource : std::uint8_t { Game, EditorPreview, ManagedGameplay };
	enum class GameViewGraphicsClearReason : std::uint8_t { None, ManagedWrite, IncompatibleCoupledOverride };
	struct GameViewGraphicsFieldSource
	{
		GraphicsSettingId id = GraphicsSettingId::Invalid;
		GameViewGraphicsSource source = GameViewGraphicsSource::Game;
		GraphicsRequestReason reason = GraphicsRequestReason::None;
		GameViewGraphicsClearReason clearReason = GameViewGraphicsClearReason::None;
		// Retain the accepted source across automatic image/context refreshes.
		std::shared_ptr<const GraphicsAcceptedIntent> intent;
		GameViewGraphicsSource inheritedSource = GameViewGraphicsSource::Game;
		std::optional<GraphicsCameraTarget> resolvedCamera;
	};

	// Follow removes a sparse override; an explicit zero/Off remains a value.
	// Expected revision is always checked, including zero on a fresh project.
	struct GameViewGraphicsRequest
	{
		std::uint64_t projectGeneration = 0;
		GraphicsRevision expectedRevision = 0;
		GraphicsLifecycleStamp lifecycle{};
		std::optional<GraphicsTarget> target;
		std::vector<GraphicsSettingValue> patches;
		std::vector<GraphicsSettingId> followSettings;
		bool resetAll = false;
	};

	// The protected renderer supplies an actual camera/view and copied catalog.
	// A missing camera has no target/base and cannot certify a measured frame.
	struct GameViewGraphicsContext
	{
		std::uint64_t projectGeneration = 0;
		GraphicsLifecycleStamp lifecycle{};
		std::optional<GraphicsTarget> target;
		std::shared_ptr<const GraphicsSettingsSnapshot> base;
		std::shared_ptr<const std::vector<GraphicsSettingDescriptor>> descriptors;
		std::uint32_t outputWidth = 0, outputHeight = 0;
		std::uint64_t frameId = 0;
	};

	struct GameViewGraphicsSettingsState
	{
		std::uint64_t projectGeneration = 0;
		GraphicsRevision revision = 0;
		GameViewGraphicsStatus status = GameViewGraphicsStatus::WaitingForCamera;
		GraphicsLifecycleStamp lifecycle{};
		std::optional<GraphicsTarget> target;
		std::vector<GraphicsSettingValue> overrides;
		std::vector<GameViewGraphicsFieldSource> sources;
		std::shared_ptr<const GraphicsSettingsSnapshot> effective, requested;
		std::shared_ptr<const std::vector<GraphicsSettingDescriptor>> descriptors;
		GraphicsRequestId pendingRequestId = 0;
		std::optional<GraphicsRequestReceipt> lastReceipt;
		std::uint64_t qualifiedBackendGeneration = 0;
	};

	// Immutable prospective settings are not effective until the exact native
	// target succeeds and a subsequent protected Capture consumes completion.
	struct GameViewGraphicsCandidate
	{
		std::uint64_t candidateId = 0;
		GraphicsRequestId requestId = 0;
		GraphicsRevision basePreviewRevision = 0;
		GameViewGraphicsContext context;
		std::vector<GraphicsSettingValue> overrides;
		std::shared_ptr<const GraphicsSettingsSnapshot> snapshot;
	};
	struct GameViewGraphicsCompletion
	{
		std::uint64_t candidateId = 0;
		bool succeeded = false;
		std::uint64_t qualifiedBackendGeneration = 0;
		std::uint64_t frameId = 0;
		GraphicsRequestReason reason = GraphicsRequestReason::PreparationFailed;
		std::string detail;
	};

	struct GameViewManagedReconciliationInput
	{
		std::shared_ptr<const GraphicsAcceptedIntent> intent;
		// Parent resolves profiles and camera inheritance before supplying this
		// proposed base; this owner never infers inheritance from value equality.
		GameViewGraphicsContext context;
		std::vector<GraphicsSettingId> affectedInheritedSettings;
	};
	struct GameViewGraphicsClearedField
	{
		GraphicsSettingId id = GraphicsSettingId::Invalid;
		GameViewGraphicsClearReason reason = GameViewGraphicsClearReason::None;
	};
	struct GameViewManagedReconciliation
	{
		GameViewGraphicsContext context;
		std::shared_ptr<const GraphicsAcceptedIntent> intent;
		std::shared_ptr<const GameViewGraphicsSettingsState> state;
		std::shared_ptr<const GraphicsSettingsSnapshot> snapshot;
		std::vector<GameViewGraphicsClearedField> clearedFields;
	private:
		friend class GameViewGraphicsSettingsOwner;
		struct Prepared;
		std::shared_ptr<Prepared> prepared;
	};
	struct GameViewManagedReconciliationResult
	{
		// No candidate with reason None means no displayed participant is needed.
		std::shared_ptr<const GameViewManagedReconciliation> candidate;
		GraphicsRequestReason reason = GraphicsRequestReason::None;
		std::string detail;
	};

	// Production CPU transaction owner. The RenderSystem wrapper serializes all
	// methods with its existing graphics-state mutex; no live renderer is read.
	class TERRAENGINE_API GameViewGraphicsSettingsOwner
	{
	public:
		GameViewGraphicsSettingsOwner();
		~GameViewGraphicsSettingsOwner();
		GameViewGraphicsSettingsOwner(const GameViewGraphicsSettingsOwner&) = delete;
		GameViewGraphicsSettingsOwner& operator=(const GameViewGraphicsSettingsOwner&) = delete;
		std::shared_ptr<const GameViewGraphicsSettingsState> Read() const;
		GraphicsRequestReceipt Enqueue(GameViewGraphicsRequest request);
		std::optional<GraphicsRequestReceipt> ReadReceipt(GraphicsRequestId id) const;
		void Capture(const GameViewGraphicsContext& context);
		std::optional<GameViewGraphicsCandidate> Prepare();
		std::optional<GameViewGraphicsCandidate> Pending() const;
		void Complete(GameViewGraphicsCompletion completion);
		GameViewGraphicsContext CurrentContext() const;
		GameViewManagedReconciliationResult StageManaged(const GameViewManagedReconciliationInput& input) const;
		// The protected native owner supplies qualification only after both sides
		// succeed. All final state/receipt allocation happens here, before commit.
		GameViewManagedReconciliationResult QualifyManaged(
			const std::shared_ptr<const GameViewManagedReconciliation>& candidate,
			std::uint64_t qualifiedBackendGeneration, std::uint64_t frameId) const;
		bool CanCommitManaged(const std::shared_ptr<const GameViewManagedReconciliation>& candidate) const noexcept;
		bool CommitManaged(const std::shared_ptr<const GameViewManagedReconciliation>& candidate) noexcept;
	private:
		struct Impl;
		std::unique_ptr<Impl> impl;
	};
}
