// Supporting native readback only. Parent frame submission owns synchronization.
#include "FrameColorReadback.h"
#include "Renderer/RHI/Vulkan/VulkanReadbackConversion.h"
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <type_traits>

namespace TerraEngine::TestSupport
{
	namespace
	{
		void Require(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
		void Fail(std::string& reason,const char* text) noexcept {try{reason=text;}catch(...) {}}
		std::atomic<std::uint64_t> nextRecording{1};
		static_assert(std::is_nothrow_move_assignable_v<FrameColorPixels>);
		bool LegalLayout(VkImageLayout layout) noexcept
		{
			return layout==VK_IMAGE_LAYOUT_GENERAL||layout==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
				||layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL||layout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
				||layout==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
		}
	}
	struct FrameColorReadback::State
	{
		VmaAllocator allocator=nullptr;
		VkBuffer buffer=VK_NULL_HANDLE;
		VmaAllocation allocation=nullptr;
		FrameColorSource source;
		VkDeviceSize bytes=0;
		std::uint64_t id=0;
		VkCommandBuffer command=VK_NULL_HANDLE;
		std::optional<FrameColorSubmission> submission;
		mutable std::mutex mutex;
		~State(){if(buffer)vmaDestroyBuffer(allocator,buffer,allocation);}
	};
	FrameColorReadback::FrameColorReadback(std::unique_ptr<State> value):state(std::move(value)){}
	FrameColorReadback::~FrameColorReadback()=default;
	std::shared_ptr<FrameColorReadback> FrameColorReadback::Create(VkPhysicalDevice physical,VkDevice device,
		VmaAllocator allocator,const FrameColorSource& source,std::string& reason) noexcept
	{
		try
		{
			Require(physical&&device&&allocator&&source.image&&source.extent.width&&source.extent.height,
				"Normal camera readback has no actual image/device/extent.");
			VmaAllocatorInfo allocatorInfo{};vmaGetAllocatorInfo(allocator,&allocatorInfo);
			Require(allocatorInfo.device==device&&allocatorInfo.physicalDevice==physical,
				"Camera staging allocator belongs to another actual Vulkan device.");
			const auto& identity=source.identity;
			Require(identity.frameId&&identity.targetGeneration&&identity.lifecycle.rendererSessionGeneration
				&&identity.lifecycle.backendResourceGeneration&&identity.view.lifetimeGeneration
				&&identity.view.viewType==RenderViewType::Game,
				"Normal camera readback needs an exact frame, lifecycle, target and Game view identity.");
			Require((identity.source==NormalCameraOutput::EditorGameView&&identity.view.outputKind==RenderOutputKind::GameView)
				||(identity.source==NormalCameraOutput::MainRuntime&&identity.view.outputKind==RenderOutputKind::MainRuntimeView),
				"Dedicated/Scene/test outputs cannot substitute for a normal camera capture.");
			Require(source.samples==VK_SAMPLE_COUNT_1_BIT&&(source.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
				&&LegalLayout(source.state.layout)&&source.state.stages,
				"Actual camera image requires sample1, transfer-source usage and a known current layout/scope.");
			Require(source.encoding==Renderer::RenderCaptureColorEncoding::Legacy||source.encoding==Renderer::RenderCaptureColorEncoding::Linear
				||source.encoding==Renderer::RenderCaptureColorEncoding::Srgb,"Camera capture encoding is unsupported.");
			Require(source.encoding!=Renderer::RenderCaptureColorEncoding::Linear
				||(source.format!=VK_FORMAT_R8G8B8A8_SRGB&&source.format!=VK_FORMAT_B8G8R8A8_SRGB),
				"sRGB stored pixels cannot be declared linear.");
			Require(!source.rawMotion || (source.format==VK_FORMAT_R32G32B32A32_SFLOAT
				&& source.encoding==Renderer::RenderCaptureColorEncoding::Legacy),
				"Motion evidence requires the native RGBA32F attachment format and no color encoding.");
			const auto pixelBytes=Renderer::VulkanReadback::BytesPerPixel(source.format);
			const auto pixels=std::uint64_t(source.extent.width)*source.extent.height;
			Require(pixelBytes&&pixels<=std::numeric_limits<std::size_t>::max()/pixelBytes
				&&pixels<=std::numeric_limits<std::size_t>::max()/4u,"Camera pixel byte count is unsupported or overflowed.");
			VkFormatProperties properties{};vkGetPhysicalDeviceFormatProperties(physical,source.format,&properties);
			Require(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_TRANSFER_SRC_BIT,"Actual camera format lacks transfer-source support.");
			auto candidate=std::make_unique<State>();candidate->allocator=allocator;candidate->source=source;candidate->bytes=pixels*pixelBytes;
			// Stop admitting permanently on wrap rather than reusing an earlier
			// recording identity. No epoch is derived from a recycled command handle.
			auto id=nextRecording.load(std::memory_order_relaxed);
			for(;;){Require(id&&id<std::numeric_limits<std::uint64_t>::max(),"Readback recording identity exhausted.");
				if(nextRecording.compare_exchange_weak(id,id+1,std::memory_order_relaxed))break;}
			candidate->id=id;
			VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};buffer.size=candidate->bytes;
			buffer.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;buffer.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
			VmaAllocationCreateInfo memory{};memory.usage=VMA_MEMORY_USAGE_AUTO;
			memory.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;memory.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
			Require(vmaCreateBuffer(allocator,&buffer,&memory,&candidate->buffer,&candidate->allocation,nullptr)==VK_SUCCESS,
				"Actual native camera staging allocation failed.");
			auto result=std::shared_ptr<FrameColorReadback>(new FrameColorReadback(std::move(candidate)));reason.clear();return result;
		}
		catch(const std::exception& e){Fail(reason,e.what());return {};}
		catch(...){Fail(reason,"Normal camera readback preparation failed.");return {};}
	}
	std::optional<FrameColorRecording> FrameColorReadback::Record(VkCommandBuffer command,std::string& reason) noexcept
	{
		try
		{
			std::lock_guard guard(state->mutex);
			Require(command&&!state->command,"Camera readback records exactly one protected command.");
			// Acquire every throwing owner before emitting a native command.
			FrameColorRecording receipt{shared_from_this(),state->id,command,state->source};reason.clear();
			const auto& source=state->source;
			VkImageMemoryBarrier image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};image.image=source.image;
			image.srcQueueFamilyIndex=image.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
			image.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
			image.oldLayout=source.state.layout;image.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			image.srcAccessMask=source.state.access;image.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
			vkCmdPipelineBarrier(command,source.state.stages,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&image);
			VkBufferImageCopy copy{};copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
			copy.imageExtent={source.extent.width,source.extent.height,1};
			vkCmdCopyImageToBuffer(command,source.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,state->buffer,1,&copy);
			image.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;image.newLayout=source.state.layout;
			image.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;image.dstAccessMask=source.state.access;
			vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,source.state.stages,0,0,nullptr,0,nullptr,1,&image);
			VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};host.buffer=state->buffer;host.size=state->bytes;
			host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
			host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
			vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&host,0,nullptr);
			state->command=command;return receipt;
		}
		catch(const std::exception& e){Fail(reason,e.what());return {};}
		catch(...){Fail(reason,"Normal camera readback recording failed.");return {};}
	}
	bool FrameColorReadback::MarkSubmitted(const FrameColorRecording& recording,const FrameColorSubmission& submission,std::string& reason) noexcept
	{
		try
		{
			std::lock_guard guard(state->mutex);
			Require(recording.lifetime.get()==this&&recording.recordingId==state->id&&recording.command==state->command&&state->command
				&&submission.command==state->command&&submission.fence&&submission.fenceEpoch&&submission.submitSerial,
				"Submission does not cover the exact recorded camera copy and a newly armed fence epoch.");
			Require(!state->submission||*state->submission==submission,"Recorded camera copy already has a different submission owner.");
			state->submission=submission;reason.clear();return true;
		}
		catch(const std::exception& e){Fail(reason,e.what());return false;}
		catch(...){Fail(reason,"Camera submission receipt could not be retained.");return false;}
	}
	bool FrameColorReadback::ReadCompleted(const FrameColorSubmission& submission,VkResult observed,
		FrameColorPixels& output,std::string& reason) const noexcept
	{
		try
		{
			std::lock_guard guard(state->mutex);
			Require(state->submission&&*state->submission==submission&&observed==VK_SUCCESS,
				"Camera pixels require successful observation of their exact submitted fence epoch.");
			FrameColorPixels candidate;candidate.recording={shared_from_this(),state->id,state->command,state->source};candidate.submission=submission;
			candidate.nativeBytes.resize(static_cast<std::size_t>(state->bytes));
			void* mapped=nullptr;
			Require(vmaMapMemory(state->allocator,state->allocation,&mapped)==VK_SUCCESS,"Native camera staging memory could not be mapped.");
			struct Unmap {VmaAllocator allocator;VmaAllocation allocation;~Unmap(){vmaUnmapMemory(allocator,allocation);}} unmap{state->allocator,state->allocation};
			Require(mapped!=nullptr,"Native camera staging mapping has no actual address.");
			Require(vmaInvalidateAllocation(state->allocator,state->allocation,0,state->bytes)==VK_SUCCESS,
				"Native camera staging memory invalidation failed.");
			std::memcpy(candidate.nativeBytes.data(),mapped,candidate.nativeBytes.size());
			if(!state->source.rawMotion)
			{
				candidate.rgba8=Renderer::VulkanReadback::ConvertToRgba8(candidate.nativeBytes,state->source.extent.width,
					state->source.extent.height,state->source.format,state->source.encoding);
				candidate.deliveredEncoding=state->source.encoding==Renderer::RenderCaptureColorEncoding::Linear
					?Renderer::RenderCaptureColorEncoding::Srgb:state->source.encoding;
			}
			output=std::move(candidate);reason.clear();return true;
		}
		catch(const std::exception& e){Fail(reason,e.what());return false;}
		catch(...){Fail(reason,"Completed camera pixels could not be copied.");return false;}
	}
}
