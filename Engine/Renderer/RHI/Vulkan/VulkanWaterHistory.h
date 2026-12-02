// Actual renderer-owned transient coverage. No ordinary depth/motion image is
// written, and neither a prepared plan nor a recorded mask is accepted history.
#pragma once
#include "VulkanWaterEffects.h"
#include "VulkanWaterPass.h"
#include "VulkanPostProcessHistory.h"
#include "WaterHistoryCoverage.h"
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "VulkanWaterCrestWitness.h"
#endif
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
namespace TerraEngine::TestSupport::WaterTemporal
{
	class EventAnchor;
	struct CurrentSourceLease;
	struct CarriedAnchorGeometry;
}
#endif
namespace TerraEngine::Renderer::Vulkan
{
	struct WaterHistoryDrawPlan
	{
		std::shared_ptr<const WaterSurfaceUpload> source;
		WaterDraft::WaterViewGpu view;
		std::vector<WaterDraft::WaterBodyGpu> bodies;
		std::vector<WaterDraft::UInt4> rows;
		bool acceptedPrevious = false;
	};
	// A transparent draw is retained from the same color submission. The old
	// frame is eligible only when the normal history ledger accepted it.
	struct WaterHistoryEffectSources
	{
		std::shared_ptr<const WaterEffectFrame> stream, contact;
	};
	struct WaterHistoryEffectDraw
	{
		std::shared_ptr<const WaterEffectFrame> source;
		WaterEffectViewGpu view;
		std::vector<WaterEffectSegmentGpu> segments;
		std::vector<WaterDraft::UInt4> rows;
		bool previous = false;
	};
	struct WaterHistoryPlanRequest
	{
		bool temporalEnabled = false;
		std::shared_ptr<const PostProcessHistoryState> currentHistory, previousHistory;
		std::shared_ptr<const WaterSurfaceUpload> currentSurface, acceptedPreviousSurface;
		WaterHistoryEffectSources currentEffects, acceptedPreviousEffects;
		WaterDraft::WaterViewGpu currentView;
		Scene::WorldPosition currentReference;
		std::uint64_t nativeViewId = 0, nativeTargetGeneration = 0;
		std::uint32_t samples = 1;
		bool reverseDepth = false;
	};
	struct WaterHistoryPlan
	{
		WaterHistoryPlanRequest identity;
		std::vector<WaterHistoryDrawPlan> draws;
		std::vector<WaterHistoryEffectDraw> effects;
	};
	// Pure worker-safe planning on copied actual history/source owners. The native
	// caller gets previousHistory only from the successful-submit history ledger.
	// Missing current and eligible prior draws returns null with an empty reason.
	std::shared_ptr<const WaterHistoryPlan> PrepareWaterHistoryPlan(const WaterHistoryPlanRequest &,
																	std::string &reason);
	struct WaterHistoryPipeline;
	struct WaterHistoryFrame;
	struct WaterHistoryPipelineRequest
	{
		VkPhysicalDevice physicalDevice{};
		VkDevice device{};
		VmaAllocator allocator{};
		WaterRasterTarget target; // Actual native depth owner; color/identity untouched.
		bool meshShaderEnabled = false, fragmentStoresAndAtomicsEnabled = false, sampleRateShadingEnabled = false,
			 reverseDepth = false;
		std::span<const std::uint32_t> meshWords, coverageWords, normalizeWords;
		std::span<const std::uint32_t> effectMeshWords, effectCoverageWords;
	};
	std::shared_ptr<WaterHistoryPipeline> PrepareWaterHistoryPipeline(const WaterHistoryPipelineRequest &,
																	  std::string &reason);
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryFrame(
		std::shared_ptr<WaterHistoryPipeline>, std::shared_ptr<const WaterHistoryPlan>,
		std::shared_ptr<const WaterFrameResources> currentSurface,
		std::shared_ptr<const WaterFrameResources> acceptedPreviousSurface, std::string &reason);
	struct WaterHistoryRecordedUse
	{
		std::shared_ptr<const WaterHistoryFrame> owner;
		VkCommandBuffer command{};
		std::uint64_t frameId = 0, recordingId = 0;
		WaterImageState depth, coverage;
		std::uint32_t currentDraws = 0, previousDraws = 0;
		std::uint32_t currentEffectDraws = 0, previousEffectDraws = 0;
	};
	// Record outside render passes. Clear->actual mesh raster->normalize->sampled.
	// All allocations/qualification precede the first command. The parent ledger
	// retains this owner across accepted prefixes and actual completion epochs.
	bool RecordWaterHistoryFrame(VkCommandBuffer, std::shared_ptr<const WaterHistoryFrame>,
								 WaterImageState actualDepthState, WaterHistoryRecordedUse &) noexcept;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	struct WaterHistoryEffectSelection {std::uint32_t drawIndex=0,segmentIndex=0;};
	// Diagnostic frames may use the private raster implementation but are never
	// an ordinary accepted predecessor or a source for ordinary event witnesses.
	enum class WaterHistoryValidationRole : std::uint8_t
	{
		Normal, EventSubset, FrozenHistoricalAnchor, CurrentCompetitorUnion, FrozenCrestAnchor, CurrentSpillUnion, CurrentCrest
	};
	WaterHistoryValidationRole ReadWaterHistoryValidationRole(const WaterHistoryFrame&) noexcept;
	// Presence and freeze require the exact already-recorded normal owner.
	// Neither queued/recorded metadata nor a successful return proves submission.
	WaterHistoryCrestPresence ClassifyWaterHistoryCurrentCrestForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>&,
		const WaterHistoryCrestSelector&,std::string&);
	// Live color control: fails unless selected original ranges exhaust ALL
	// current native spills. The retained metadata is explicitly current-only.
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryCurrentCrestForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>&,
		const WaterHistoryCrestSelector&,std::string&);
	std::shared_ptr<const WaterHistoryCrestAnchor> FreezeWaterHistoryCrestAnchorForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>&,
		const WaterHistoryCrestSelector&,std::string&);
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryCrestAnchorForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>&,
		std::shared_ptr<const WaterHistoryCrestAnchor>,std::string&);
	WaterHistorySpillUnion PrepareWaterHistoryCurrentSpillUnionForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>&,std::string&);
	std::shared_ptr<const WaterHistoryCrestAnchor> ReadWaterHistoryValidationCrestAnchor(
		const WaterHistoryFrame&) noexcept;

	std::shared_ptr<const TestSupport::WaterTemporal::CarriedAnchorGeometry>
		ReadWaterHistoryValidationAnchor(const WaterHistoryFrame&) noexcept;
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryAnchorForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>& sameCommandNormal,
		std::shared_ptr<const TestSupport::WaterTemporal::EventAnchor>,
		const TestSupport::WaterTemporal::CurrentSourceLease&,std::string&);
	struct WaterHistoryCompetitorUnion
	{
		WaterHistoryValidationRole role=WaterHistoryValidationRole::CurrentCompetitorUnion;
		std::shared_ptr<WaterHistoryFrame> frame;
		std::shared_ptr<const WaterHistoryFrame> sourceNormal;
		std::uint64_t currentSegmentCount=0,excludedSegmentCount=0,competitorSegmentCount=0;
		bool complete=false;
	};
	// Empty exclusions select ALL current effects. No lexicographic/event-count
	// truncation is permitted. A complete empty result retains the real recorded
	// normal owner and has no bitmap; publish only explicit native plan elision
	// after that owner's actual submission/fence, never invented zero mask bytes.
	WaterHistoryCompetitorUnion PrepareWaterHistoryCurrentCompetitorUnionForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>& sameCommandNormal,
		std::span<const WaterHistoryEffectSelection> excludedSelectedCurrent,std::string&);

	bool IsWaterHistoryRecordedForValidation(const WaterHistoryFrame&,VkCommandBuffer) noexcept;
	// Testing-only subset of an exact already-recorded normal history packet.
	// The shared source retains its real pipeline/depth owner; no new shader,
	// geometry, history acceptance or ordinary output is substituted here.
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryEffectSubsetForValidation(
		VkCommandBuffer,const std::shared_ptr<const WaterHistoryFrame>&,
		std::span<const WaterHistoryEffectSelection>,std::string&);
#endif
	WaterBorrowedImage ReadWaterHistoryImage(const WaterHistoryFrame &) noexcept;
	std::shared_ptr<const WaterHistoryPlan> ReadWaterHistoryPlan(const WaterHistoryFrame &) noexcept;
} // namespace TerraEngine::Renderer::Vulkan
