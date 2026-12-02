// Testing-only exact event subsets and opt-in original normal Water mask export.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Renderer/RHI/Vulkan/VulkanWaterHistory.h"
#include "Tests/Support/PostProcessing/FrameColorReadback.h"
#include "WaterTemporalEventAnchor.h"
#include <filesystem>
#include <nlohmann/json.hpp>
namespace TerraEngine::TestSupport::WaterEventCoverage
{
	struct Recording;
	struct AnchorSelection
	{
		std::shared_ptr<const WaterTemporal::EventAnchor> anchor;
		nlohmann::json key;
		std::shared_ptr<const Renderer::Vulkan::WaterHistoryCrestAnchor> crest;
		explicit operator bool() const noexcept { return bool(anchor) || bool(crest); }
	};
	struct CrestTarget
	{
		UUID body;
		std::int64_t ordinal = 0;
		double alongshore = 0, minimum = 0, maximum = 0;
	};
	struct AnchoredRecording;
	// Independent opt-ins: TERRAENGINE_WATER_EVENT_COVERAGE=1 for capsules,
	// TERRAENGINE_WATER_NORMAL_HISTORY_COVERAGE=1 for the combined original R32.
	// Both additionally require the existing native validation trace gate.
	bool Enabled() noexcept;
	bool LiveCrestRequested() noexcept;
	// Call outside render passes on the same normal camera command. Private
	// masks preserve original color/identity/depth and retain all native owners.
	std::shared_ptr<Recording> Record(VkDevice,VmaAllocator,VkCommandBuffer,
		std::shared_ptr<const Renderer::Vulkan::WaterHistoryFrame>,Renderer::Vulkan::WaterImageState,const CrestTarget*,std::string&);
	bool Submitted(const std::shared_ptr<Recording>&,const FrameColorSubmission&) noexcept;
	// Exact color submission and actual covering fence success are required.
	// Returned rows are file receipts, never fabricated masks from CPU geometry.
	nlohmann::json Complete(const std::shared_ptr<Recording>&,const FrameColorSubmission&,
		const std::filesystem::path&,const nlohmann::json& exactColorJoin,std::string&) noexcept;
	// Choose the declared source from the actual immediate predecessor at the
	// transition. Selection stays provisional until the real queue accepts it.
	AnchorSelection SelectPriorAnchor(const Renderer::Vulkan::WaterHistoryPlan&,const UUID&,std::string&) noexcept;
	// Bind the declared Swell0 section to the current immutable body, then
	// require a positive exact accepted predecessor and a complete current miss.
	AnchorSelection SelectPriorCrest(VkCommandBuffer,const std::shared_ptr<const Renderer::Vulkan::WaterHistoryFrame>&,
		const CrestTarget&,std::string&) noexcept;
	std::shared_ptr<AnchoredRecording> RecordAnchored(VkDevice,VmaAllocator,VkCommandBuffer,
		std::shared_ptr<const Renderer::Vulkan::WaterHistoryFrame>,Renderer::Vulkan::WaterImageState,
		const AnchorSelection&,const WaterTemporal::CurrentSourceLease*,bool settled,std::string&);
	bool AnchorRecorded(const std::shared_ptr<AnchoredRecording>&) noexcept;
	bool SubmitAnchored(const std::shared_ptr<AnchoredRecording>&,const FrameColorSubmission&) noexcept;
	nlohmann::json CompleteAnchored(const std::shared_ptr<AnchoredRecording>&,const FrameColorSubmission&,
		const std::filesystem::path&,std::string&) noexcept;
}
#endif
