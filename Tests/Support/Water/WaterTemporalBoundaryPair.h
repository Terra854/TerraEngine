// Testing-only same-raster comparison. These HDR bytes are NOT composited or
// presented RGBA8 images. Parent must retain receipts through real completion.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Renderer/RHI/Vulkan/VulkanPostProcessTemporal.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessHistory.h"
#include "Tests/Support/PostProcessing/FrameColorReadback.h"
#include <charconv>
#include <cstdlib>
#include <cstring>
namespace TerraEngine::TestSupport
{
	// The opt-in collector aligns HDR with actual normal-color permits. It
	// changes sampling only, never presentation, provider time or visual settings.
	inline bool WaterTemporalBoundaryFrameSequenceEnabled() noexcept
	{
		const auto* flag = std::getenv("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_FRAME_SEQUENCE");
		return flag && std::strcmp(flag, "1") == 0;
	}
	inline bool WaterTemporalBoundaryEndBurstEnabled() noexcept
	{
		const auto* flag = std::getenv("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_END_BURST");
		return WaterTemporalBoundaryFrameSequenceEnabled() && flag && std::strcmp(flag, "1") == 0;
	}
	inline bool WaterTemporalBoundaryEndTransition(std::uint32_t current, std::uint32_t acceptedPrevious) noexcept
	{
		return current == 0 && acceptedPrevious > 0;
	}
	// Testing-only tick selection. The original one-window behavior remains
	// unchanged when both late controls are absent. A malformed/partial late
	// window fails closed rather than silently spending the capture budget.
	inline bool WaterTemporalBoundaryTickSelected(std::uint64_t tick) noexcept
	{
		const auto read = [](const char* name, std::uint64_t& value) noexcept {
			const auto* text = std::getenv(name);
			if (!text || !*text) return false;
			const auto end = text + std::strlen(text);
			const auto result = std::from_chars(text, end, value);
			return result.ec == std::errc{} && result.ptr == end;
		};
		std::uint64_t first = 0, last = 0;
		if (!read("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_START_TICK", first)
			|| !read("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_END_TICK", last) || last < first)
			return false;
		const auto* lateFirst = std::getenv("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_START_TICK");
		const auto* lateLast = std::getenv("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_END_TICK");
		if (!lateFirst && !lateLast) return tick >= first && tick <= last;
		std::uint64_t secondFirst = 0, secondLast = 0;
		if (!read("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_START_TICK", secondFirst)
			|| !read("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_END_TICK", secondLast)
			|| secondFirst <= last || secondLast < secondFirst)
			return false;
		return (tick >= first && tick <= last) || (tick >= secondFirst && tick <= secondLast);
	}
	inline bool WaterTemporalBoundaryLateTickSelected(std::uint64_t tick) noexcept
	{
		if (!WaterTemporalBoundaryTickSelected(tick)) return false;
		const auto* firstText = std::getenv("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_START_TICK");
		const auto* lastText = std::getenv("TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_END_TICK");
		if (!firstText || !*firstText || !lastText || !*lastText) return false;
		std::uint64_t first = 0, last = 0;
		const auto firstEnd = firstText + std::strlen(firstText), lastEnd = lastText + std::strlen(lastText);
		const auto a = std::from_chars(firstText, firstEnd, first), b = std::from_chars(lastText, lastEnd, last);
		return a.ec == std::errc{} && a.ptr == firstEnd && b.ec == std::errc{} && b.ptr == lastEnd
			&& tick >= first && tick <= last;
	}
}

namespace TerraEngine::Renderer::Vulkan
{
	struct TemporalBoundaryPairStorage;
	struct TemporalBoundaryPair
	{
		std::shared_ptr<TemporalBoundaryPairStorage> storage;
		std::shared_ptr<const PostProcessHistoryState> currentHistory;
		TemporalRecordedUse normal, currentOnly;
		PostProcessTargetKey targetKey;
		std::uint64_t targetGeneration=0;
		VkCommandBuffer command{};
		VkImage rasterColor{},rasterDepth{},rasterMotion{},normalOutput{},referenceOutput{};
		VkFormat format=VK_FORMAT_UNDEFINED;
		VkExtent2D extent{};
		std::array<float,2> currentJitterUV{},previousJitterUV{};
		float sharpening=0;
		std::optional<TemporalAcceptedHistory> normalPrevious;
		std::optional<TerraEngine::TestSupport::FrameColorSubmission> submission;
	};
	struct TemporalBoundaryPairPixels
	{
		std::vector<std::uint8_t> normalHdr,currentOnlyHdr;
		TerraEngine::TestSupport::FrameColorSubmission submission;
	};
	// All resources are preallocated at target preparation. This call records
	// copies and a real isolated CurrentOnly dispatch; it never presents output.
	bool ArmTemporalBoundaryPair(TemporalPass&,std::uint64_t frameId,std::uint64_t recordingId) noexcept;
	bool RecordTestingTemporalBoundaryPair(VkCommandBuffer,TemporalPass&,const TemporalRecordRequest&,
		const TemporalRecordedUse&,std::shared_ptr<const PostProcessHistoryState>,std::uint64_t targetGeneration,
		std::string& reason) noexcept;
	// Moves the pending receipt to the parent's capture ledger. If not taken it
	// stays retained by the normal target's pass (bounded3 slots,64 total pairs).
	std::shared_ptr<TemporalBoundaryPair> TakeRecordedTemporalBoundaryPair(TemporalPass&,VkCommandBuffer) noexcept;
	bool MarkTemporalBoundaryPairSubmitted(TemporalBoundaryPair&,const TerraEngine::TestSupport::FrameColorSubmission&,
		std::string& reason) noexcept;
	bool ReadCompletedTemporalBoundaryPair(const TemporalBoundaryPair&,const TerraEngine::TestSupport::FrameColorSubmission&,
		VkResult observedFence,TemporalBoundaryPairPixels&,std::string& reason) noexcept;
}
#endif
