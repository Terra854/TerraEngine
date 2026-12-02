// Testing-only immutable historical event geometry. Preparation is not a queue ACK.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Renderer/RHI/Vulkan/VulkanWaterHistory.h"
#include "Renderer/RHI/Vulkan/WaterContactRenderPreparation.h"
#include <variant>
namespace TerraEngine::TestSupport::WaterTemporal
{
	using namespace Renderer::Vulkan;
	struct ContactEventKey
	{
		WaterContactVisualKey native;
		WaterContactVisualKind kind = WaterContactVisualKind::SplashUnclassified;
		std::uint64_t bodyComponentGeneration = 0, bodyTransformRevision = 0;
		bool operator==(const ContactEventKey&) const = default;
	};
	struct StreamEventKey
	{
		Water::SourceTraversal::SourceKey source;
		std::uint64_t recipeRevision = 0, emissionSequence = 0, waterEpoch = 0;
		// An airborne parcel keeps its identity across steps. An impact instead
		// retains the exact provider step and receiver, never an index by itself.
		std::optional<Water::SourceTraversal::SegmentKey> impactStep;
		std::optional<Water::WaterBodyIdentity> receiver;
		std::uint64_t receiverComponentGeneration = 0;
		bool operator==(const StreamEventKey&) const = default;
	};
	using EventKey = std::variant<ContactEventKey, StreamEventKey>;
	enum class AnchorReason : std::uint8_t
	{
		Ready, Invalid, MissingHistory, NotAcceptedPredecessor, EventMissing,
		AmbiguousSource, Capacity, ScopeChanged, SignatureChanged, WaterChanged,
		SourceUnavailable, SourceChanged, BodyChanged, UnsafeReference, AllocationFailure
	};
	// This is always a diagnostic historical anchor. It is deliberately not a
	// WaterHistoryEffectDraw, so callers must not append it as normal history.
	enum class AnchorGeometryRole : std::uint8_t { FrozenHistoricalEventAnchor };
	struct CurrentSourceLease
	{
		UUID objectId{};
		std::uint64_t sceneGeneration = 0, objectGeneration = 0, componentGeneration = 0;
	};
	struct AnchorSource
	{
		std::shared_ptr<const WaterContactEffectUpload> contact;
		std::shared_ptr<const WaterEffectUpload> stream;
		// Optional native keepalive for the real-plan adapter. The copied upload
		// itself always retains source rows and immutable original segment bytes.
		std::shared_ptr<const WaterEffectFrame> nativeFrame;
	};
	struct EventAnchorData
	{
		EventKey event;
		AnchorGeometryRole role = AnchorGeometryRole::FrozenHistoricalEventAnchor;
		AnchorSource source;
		std::shared_ptr<const PostProcessHistoryState> sourceHistory;
		WaterFrameToken sourceToken;
		Scene::WorldPosition sourceReference;
		std::vector<std::uint32_t> originalSegmentIndices;
		std::vector<WaterEffectSegmentGpu> sourceSegments;
		std::vector<std::shared_ptr<const Water::WaterPreparedBody>> receiverBodies;
	};
	class EventAnchor
	{
	public:
		[[nodiscard]] const EventAnchorData& Data() const noexcept { return data; }
	private:
		explicit EventAnchor(EventAnchorData value) : data(std::move(value)) {}
		EventAnchorData data;
		friend struct AnchorBuilder;
	};
	struct AnchorResult
	{
		AnchorReason reason = AnchorReason::Invalid;
		std::shared_ptr<const EventAnchor> anchor;
	};
	struct CarriedAnchorGeometry
	{
		AnchorGeometryRole role = AnchorGeometryRole::FrozenHistoricalEventAnchor;
		std::shared_ptr<const EventAnchor> anchor;
		std::shared_ptr<const PostProcessHistoryState> currentHistory;
		// This is the true current predecessor, which can be newer than sourceHistory.
		std::shared_ptr<const PostProcessHistoryState> immediatePredecessor;
		WaterEffectViewGpu currentView;
		std::vector<WaterEffectSegmentGpu> segments;
	};
	struct GeometryResult
	{
		AnchorReason reason = AnchorReason::Invalid;
		std::shared_ptr<const CarriedAnchorGeometry> geometry;
	};
	inline constexpr std::size_t kMaximumAnchorSegments = 4096;
	[[nodiscard]] std::optional<EventKey> ReadEventKey(const WaterContactEffectUpload&, std::size_t) noexcept;
	[[nodiscard]] std::optional<EventKey> ReadEventKey(const WaterEffectUpload&, std::size_t) noexcept;
	// Both factories validate metadata, not GPU acceptance. The caller supplies
	// an unchanged real normal plan whose previousHistory came from the accepted
	// native ledger. Registration still belongs to its successful submit callback.
	[[nodiscard]] AnchorResult PrepareEventAnchor(const WaterHistoryPlan&, const EventKey&) noexcept;
	// The copied-input seam is useful before native allocation and for CPU tests.
	// It cannot turn caller-created metadata into proof of a successful submit.
	[[nodiscard]] AnchorResult PrepareEventAnchorFromCopiedSource(
		const WaterHistoryPlan&, const AnchorSource&, const EventKey&) noexcept;
	// Supported first scope: the source still exists, including stopped emitters.
	// Missing current geometry is allowed. Missing current source authority is a
	// separate SourceUnavailable result; source-removed departure needs another
	// protected retirement witness and must not fabricate a current lease.
	[[nodiscard]] AnchorReason ValidateAnchorForCurrentView(
		const EventAnchor&, const WaterHistoryPlan&, const CurrentSourceLease&) noexcept;
	[[nodiscard]] GeometryResult PrepareCarriedAnchorGeometry(
		std::shared_ptr<const EventAnchor>, const WaterHistoryPlan&, const CurrentSourceLease&) noexcept;
}
#endif
