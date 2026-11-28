// Test-only copy of an actual normal camera image; never a dedicated output.
#pragma once
#include "Renderer/RenderTypes.h"
#include "Renderer/RHI/Vulkan/VulkanCommonIncludes.h"
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace TerraEngine::TestSupport
{
	// These tags describe the actual producer supplied by the protected caller.
	enum class NormalCameraOutput : std::uint8_t { EditorGameView, MainRuntime };
	struct FrameColorIdentity
	{
		NormalCameraOutput source = NormalCameraOutput::EditorGameView;
		Renderer::GraphicsSettings::GraphicsLifecycleStamp lifecycle;
		Renderer::GraphicsSettings::GraphicsViewIdentity view;
		std::uint64_t frameId=0,settingsRevision=0,targetGeneration=0;
		std::uint32_t publicationIndex=0;
		Renderer::RenderCaptureImageStage imageStage=Renderer::RenderCaptureImageStage::Composited;
	};
	struct FrameColorImageState
	{
		VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
		VkPipelineStageFlags stages=0;
		VkAccessFlags access=0;
	};
	struct FrameColorSource
	{
		VkImage image=VK_NULL_HANDLE;
		VkFormat format=VK_FORMAT_UNDEFINED;
		VkExtent2D extent{};
		VkImageUsageFlags usage=0;
		VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT;
		Renderer::RenderCaptureColorEncoding encoding=Renderer::RenderCaptureColorEncoding::Legacy;
		FrameColorImageState state;
		FrameColorIdentity identity;
		// Motion vectors contain signed values and an exact validity channel.
		// Retain raw RGBA32F for those attachments without color conversion.
		bool rawMotion=false;
	};
	class FrameColorReadback;
	struct FrameColorRecording
	{
		// Retain this native staging owner through actual completion, or discard
		// the entire unsubmitted command before releasing it. No destructor waits.
		std::shared_ptr<const FrameColorReadback> lifetime;
		std::uint64_t recordingId=0;
		VkCommandBuffer command=VK_NULL_HANDLE;
		FrameColorSource source;
	};
	struct FrameColorSubmission
	{
		VkCommandBuffer command=VK_NULL_HANDLE;
		VkFence fence=VK_NULL_HANDLE;
		std::uint64_t fenceEpoch=0,submitSerial=0;
		std::uint32_t frameSlot=0;
		bool operator==(const FrameColorSubmission&) const = default;
	};
	struct FrameColorPixels
	{
		FrameColorRecording recording;
		FrameColorSubmission submission;
		// Exact native format bytes remain available for float/HDR quality work;
		// RGBA8 uses the existing explicit-encoding conversion, without rescaling.
		std::vector<std::uint8_t> nativeBytes,rgba8;
		Renderer::RenderCaptureColorEncoding deliveredEncoding=Renderer::RenderCaptureColorEncoding::Legacy;
	};
	class FrameColorReadback final : public std::enable_shared_from_this<FrameColorReadback>
	{
	public:
		~FrameColorReadback();
		FrameColorReadback(const FrameColorReadback&)=delete;
		FrameColorReadback& operator=(const FrameColorReadback&)=delete;
		// Allocation only; source usage/layout are actual copied creation/recording
		// metadata. MainRuntime requires real swapchain TRANSFER_SRC support.
		static std::shared_ptr<FrameColorReadback> Create(VkPhysicalDevice physicalDevice,VkDevice device,
			VmaAllocator allocator,const FrameColorSource& source,std::string& reason) noexcept;
		// Protected frame boundary, outside any render pass. Records one copy and
		// restores the exact incoming layout/access scope before the caller presents.
		std::optional<FrameColorRecording> Record(VkCommandBuffer command,std::string& reason) noexcept;
		// Call only after an actual successful submission covered by this fence.
		// Editor unfenced source work must remain retained until a later real
		// fence-bearing submission covers it; old signaled fences are not proof.
		bool MarkSubmitted(const FrameColorRecording& recording,const FrameColorSubmission& submission,std::string& reason) noexcept;
		// Caller observes the exact fence epoch before resetting/reusing it. This
		// method performs no submit, wait, fence query, PNG/JSON IO or fallback.
		// Wrong/not-ready completion leaves output unchanged and exposes no pixels.
		bool ReadCompleted(const FrameColorSubmission& submission,VkResult observedFenceResult,
			FrameColorPixels& output,std::string& reason) const noexcept;
	private:
		struct State;
		explicit FrameColorReadback(std::unique_ptr<State> state);
		std::unique_ptr<State> state;
	};
}
