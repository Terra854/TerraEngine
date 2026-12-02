#include "WaterEdgeWitness.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>

namespace TerraEngine::TestSupport::WaterEdge
{
	namespace
	{
		using A=Renderer::Vulkan::IndexedMsaa4Attachments;
		// Mirrors the uint4 rows written by WaterIdentitySamples.comp.hlsl.
		constexpr std::uint32_t kSampleRows = 12;
		constexpr VkDeviceSize kRowBytes = 16, kSampleBytes = kSampleRows * kRowBytes;
		constexpr VkDeviceSize kResolvedBytes = kRowBytes;
		static_assert(sizeof(float) == sizeof(std::uint32_t));
		struct SampledAttachment
		{
			A::Index index;
			std::uint32_t binding;
			VkImageAspectFlags aspect;
			VkImageLayout rasterLayout;
			VkImageLayout readLayout;
		};
		// Use the native layouts left by the Water LOAD pass and motion raster.
		// Only color samples and resolved depth require a temporary transition.
		constexpr std::array kSampledAttachments{
			SampledAttachment{A::Identity, 0, VK_IMAGE_ASPECT_COLOR_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			SampledAttachment{A::Color, 2, VK_IMAGE_ASPECT_COLOR_BIT,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			SampledAttachment{A::Depth, 3, VK_IMAGE_ASPECT_DEPTH_BIT,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
			SampledAttachment{A::ResolvedColor, 4, VK_IMAGE_ASPECT_COLOR_BIT,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			SampledAttachment{A::ResolvedDepth, 5, VK_IMAGE_ASPECT_DEPTH_BIT,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
		};
		void Require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
		bool CompleteToken(const Token& t) noexcept
		{
			return t.frameId && t.rendererGeneration && t.backendGeneration && t.viewId
				&& t.targetGeneration && t.publicationRevision && t.waterEpoch;
		}
		bool ComputeEntry(std::span<const std::uint32_t> words) noexcept
		{
			if(words.size()<5 || words.size()>262144 || words[0]!=0x07230203u) return false;
			bool main=false,local=false;std::uint32_t entry=0;
			for(std::size_t offset=5;offset<words.size();) {
				const auto count=words[offset]>>16,op=words[offset]&0xffffu;
				if(!count || count>words.size()-offset) return false;
				// Entry-point bytes are checked in-bounds, including the NUL terminator.
				if(op==15 && count>=5 && words[offset+1]==5 && words[offset+3]==0x6e69616du && words[offset+4]==0) {
					if(main) return false;main=true;entry=words[offset+2];
				}
				if(op==16 && count==6 && words[offset+1]==entry && words[offset+2]==17
					&& words[offset+3]==1 && words[offset+4]==1 && words[offset+5]==1) local=true;
				offset+=count;
			}
			return main&&local;
		}
		VkImageMemoryBarrier ImageBarrier(VkImage image,VkImageLayout oldLayout,VkImageLayout newLayout,
			VkAccessFlags source,VkAccessFlags destination,VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT)
		{
			VkImageMemoryBarrier result{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};result.srcAccessMask=source;result.dstAccessMask=destination;
			result.oldLayout=oldLayout;result.newLayout=newLayout;result.srcQueueFamilyIndex=result.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
			result.image=image;result.subresourceRange={aspect,0,1,0,1};return result;
		}
		VkBufferMemoryBarrier BufferBarrier(VkBuffer buffer,VkAccessFlags source,VkAccessFlags destination)
		{
			VkBufferMemoryBarrier result{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};result.srcAccessMask=source;result.dstAccessMask=destination;
			result.srcQueueFamilyIndex=result.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;result.buffer=buffer;result.size=VK_WHOLE_SIZE;return result;
		}
	}
	struct Owner
	{
		VkDevice device=VK_NULL_HANDLE;VmaAllocator allocator=VK_NULL_HANDLE;
		std::shared_ptr<const Renderer::Vulkan::IndexedMsaa4Resources> coverage;
		Token token;std::uint64_t generation=0;std::vector<Pixel> pixels;
		VkBool32 standardSampleLocations=VK_FALSE;std::uint32_t subPixelPrecisionBits=0;
		VkBuffer output=VK_NULL_HANDLE,staging=VK_NULL_HANDLE;VmaAllocation outputMemory=VK_NULL_HANDLE,stagingMemory=VK_NULL_HANDLE;
		VkDescriptorSetLayout setLayout=VK_NULL_HANDLE;VkDescriptorPool pool=VK_NULL_HANDLE;VkDescriptorSet descriptors=VK_NULL_HANDLE;
		VkPipelineLayout layout=VK_NULL_HANDLE;VkPipeline pipeline=VK_NULL_HANDLE;
		VkCommandBuffer recorded=VK_NULL_HANDLE;std::optional<Submission> accepted;bool discarded=false,settled=false;
		std::shared_ptr<const Observation> completed;std::mutex mutex;
		~Owner()
		{
			// Caller normally releases after Read. Defensive early release may wait
			// only the exact accepted covering fence, never device-idle. The caller
			// must keep that fence/device valid through this retained owner.
			if(accepted && !settled) {
				const auto status=vkWaitForFences(device,1,&accepted->fence,VK_TRUE,UINT64_MAX);
				// A failed wait other than device loss proves neither completion nor
				// safe destruction. Stop this opt-in test instead of freeing in-flight
				// memory and continuing with a fabricated or unsafe observation.
				if(status!=VK_SUCCESS && status!=VK_ERROR_DEVICE_LOST) std::terminate();
			}
			if(pipeline) vkDestroyPipeline(device,pipeline,nullptr);
			if(layout) vkDestroyPipelineLayout(device,layout,nullptr);
			if(pool) vkDestroyDescriptorPool(device,pool,nullptr);
			if(setLayout) vkDestroyDescriptorSetLayout(device,setLayout,nullptr);
			if(staging) vmaDestroyBuffer(allocator,staging,stagingMemory);
			if(output) vmaDestroyBuffer(allocator,output,outputMemory);
		}
	};
	bool MatchesCompletion(const Submission& expected,const Completion& completed) noexcept
	{
		return expected.command!=VK_NULL_HANDLE && expected.fence!=VK_NULL_HANDLE && expected.submissionSerial!=0
			&& CompleteToken(expected.token) && expected.command==completed.command && expected.fence==completed.fence
			&& expected.submissionSerial==completed.submissionSerial && expected.token==completed.token;
	}
	std::shared_ptr<Owner> Prepare(const Request& request,std::string& reason)
	{
		VkShaderModule shader=VK_NULL_HANDLE;
		try {
			Require(request.physical && request.device && request.allocator && request.coverage,"Missing actual Vulkan owner.");
			Require(CompleteToken(request.token) && request.coverageGeneration,"Missing exact native command/view lifetime.");
			Require(!request.pixels.empty() && request.pixels.size()<=kMaximumPixels,"Edge witness requires 1..8 pixels.");
			Require(ComputeEntry(request.shaderWords),"Expected checked SPIR-V main compute entry with local size1.");
			const auto& coverage=*request.coverage;const auto& source=coverage.images[A::Identity];const auto& destination=coverage.identityDestination;
			Require(coverage.device==request.device && coverage.allocator==request.allocator,"Coverage belongs to another device/allocator.");
			Require(coverage.waterStaging && coverage.extent.width && coverage.extent.height && source.image && source.view && destination.image && destination.view
				&& source.image!=destination.image && source.format==VK_FORMAT_R32G32B32A32_UINT && destination.format==source.format
				&& source.samples==VK_SAMPLE_COUNT_4_BIT && destination.samples==VK_SAMPLE_COUNT_1_BIT
				&& (source.usage&VK_IMAGE_USAGE_SAMPLED_BIT) && (source.usage&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) && (destination.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
				&& source.extent.width==coverage.extent.width && source.extent.height==coverage.extent.height
				&& destination.extent.width==coverage.extent.width && destination.extent.height==coverage.extent.height,
				"Witness requires the exact four-sample integer source and distinct single-sample pick target.");
			Require(coverage.identityFinalLayout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL || coverage.identityFinalLayout==VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,"Unexpected native resolved identity layout.");
			for (const auto& attachment : kSampledAttachments)
			{
				const auto& image = coverage.images[attachment.index];
				const auto expectedSamples = attachment.index < A::ResolvedColor ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
				Require(image.image && image.view && image.samples == expectedSamples &&
					(image.usage & VK_IMAGE_USAGE_SAMPLED_BIT) && image.extent.width == coverage.extent.width &&
					image.extent.height == coverage.extent.height, "Original Water HDR/depth backing is not sampleable at this extent.");
			}
			Require(coverage.images[A::Color].format == coverage.images[A::ResolvedColor].format &&
				coverage.images[A::Depth].format == coverage.images[A::ResolvedDepth].format,
				"Water sample formats differ from their hardware resolve destinations.");
			for(std::size_t i=0;i<request.pixels.size();++i) {
				Require(request.pixels[i].x<coverage.extent.width && request.pixels[i].y<coverage.extent.height,"Requested edge pixel is outside the actual raster extent.");
				for(std::size_t j=0;j<i;++j) Require(request.pixels[i]!=request.pixels[j],"Duplicate edge pixels are ambiguous.");
			}
			VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(request.physical,&properties);
			Require(properties.limits.maxComputeWorkGroupInvocations>=1 && properties.limits.maxComputeWorkGroupSize[0]>=1
				&& properties.limits.maxComputeWorkGroupSize[1]>=1 && properties.limits.maxComputeWorkGroupSize[2]>=1
				&& properties.limits.maxPushConstantsSize>=sizeof(Push)
				&& properties.limits.maxStorageBufferRange>=request.pixels.size()*kSampleBytes,"Device limits cannot support the bounded probe.");
			VkImageFormatProperties image{};
			Require(vkGetPhysicalDeviceImageFormatProperties(request.physical,source.format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,
				VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,0,&image)==VK_SUCCESS
				&& (image.sampleCounts&VK_SAMPLE_COUNT_4_BIT),"Four-sample sampled integer image format unsupported.");
			auto owner=std::make_shared<Owner>();owner->device=request.device;owner->allocator=request.allocator;owner->coverage=request.coverage;
			owner->standardSampleLocations=properties.limits.standardSampleLocations;owner->subPixelPrecisionBits=properties.limits.subPixelPrecisionBits;
			owner->token=request.token;owner->generation=request.coverageGeneration;owner->pixels.assign(request.pixels.begin(),request.pixels.end());
			const auto createBuffer=[&](VkDeviceSize size,VkBufferUsageFlags usage,VmaMemoryUsage memory,VkBuffer& buffer,VmaAllocation& allocation) {
				VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};info.size=size;info.usage=usage;info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
				VmaAllocationCreateInfo alloc{};alloc.usage=memory;
				Require(vmaCreateBuffer(owner->allocator,&info,&alloc,&buffer,&allocation,nullptr)==VK_SUCCESS,"Probe buffer allocation failed.");
			};
			createBuffer(owner->pixels.size()*kSampleBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,VMA_MEMORY_USAGE_GPU_ONLY,owner->output,owner->outputMemory);
			createBuffer(owner->pixels.size()*(kSampleBytes+kResolvedBytes),VK_BUFFER_USAGE_TRANSFER_DST_BIT,VMA_MEMORY_USAGE_GPU_TO_CPU,owner->staging,owner->stagingMemory);
			std::array<VkDescriptorSetLayoutBinding, kSampledAttachments.size() + 1> bindings{};
			for (const auto& attachment : kSampledAttachments)
				bindings[attachment.binding] = {attachment.binding, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
			bindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
			VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};set.bindingCount=static_cast<std::uint32_t>(bindings.size());set.pBindings=bindings.data();
			Require(vkCreateDescriptorSetLayout(owner->device,&set,nullptr,&owner->setLayout)==VK_SUCCESS,"Probe descriptor layout failed.");
			const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,static_cast<std::uint32_t>(kSampledAttachments.size())},VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1}};
			VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=1;pool.poolSizeCount=2;pool.pPoolSizes=sizes.data();
			Require(vkCreateDescriptorPool(owner->device,&pool,nullptr,&owner->pool)==VK_SUCCESS,"Probe descriptor pool failed.");
			VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=owner->pool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&owner->setLayout;
			Require(vkAllocateDescriptorSets(owner->device,&allocate,&owner->descriptors)==VK_SUCCESS,"Probe descriptor allocation failed.");
			std::array<VkDescriptorImageInfo, bindings.size()> imageInfos{};
			const VkDescriptorBufferInfo bufferInfo{owner->output,0,VK_WHOLE_SIZE};
			std::array<VkWriteDescriptorSet, bindings.size()> writes{};
			for (const auto& binding : bindings)
			{
				auto& write = writes[binding.binding];
				write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				write.dstSet = owner->descriptors;
				write.dstBinding = binding.binding;
				write.descriptorCount = 1;
				write.descriptorType = binding.descriptorType;
			}
			for (const auto& attachment : kSampledAttachments)
			{
				auto& info = imageInfos[attachment.binding];
				info = {VK_NULL_HANDLE, coverage.images[attachment.index].view, attachment.readLayout};
				writes[attachment.binding].pImageInfo = &info;
			}
			writes[1].pBufferInfo = &bufferInfo;
			vkUpdateDescriptorSets(owner->device,static_cast<std::uint32_t>(writes.size()),writes.data(),0,nullptr);
			const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(Push)};VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=1;layout.pSetLayouts=&owner->setLayout;layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&range;
			Require(vkCreatePipelineLayout(owner->device,&layout,nullptr,&owner->layout)==VK_SUCCESS,"Probe pipeline layout failed.");
			VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};module.codeSize=request.shaderWords.size_bytes();module.pCode=request.shaderWords.data();Require(vkCreateShaderModule(owner->device,&module,nullptr,&shader)==VK_SUCCESS,"Probe shader module failed.");
			VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};pipeline.layout=owner->layout;pipeline.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};pipeline.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;pipeline.stage.module=shader;pipeline.stage.pName="main";
			Require(vkCreateComputePipelines(owner->device,VK_NULL_HANDLE,1,&pipeline,nullptr,&owner->pipeline)==VK_SUCCESS,"Probe compute pipeline failed.");
			vkDestroyShaderModule(owner->device,shader,nullptr);shader=VK_NULL_HANDLE;reason.clear();return owner;
		} catch(const std::exception& error) {if(shader) vkDestroyShaderModule(request.device,shader,nullptr);reason=error.what();return {};}
	}
	bool Record(VkCommandBuffer command,const std::shared_ptr<Owner>& owner,const Token& token,std::string& reason)
	{
		if(!owner || !command) {reason="Missing real probe command.";return false;}std::lock_guard lock(owner->mutex);
		if(owner->recorded || owner->discarded || token!=owner->token) {reason="Probe is already recorded/discarded or token differs.";return false;}
		const auto sampleBytes=owner->pixels.size()*kSampleBytes;vkCmdFillBuffer(command,owner->output,0,VK_WHOLE_SIZE,0);
		auto barrier=BufferBarrier(owner->output,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_WRITE_BIT);vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,1,&barrier,0,nullptr);
		const auto& coverage = *owner->coverage;
		std::array<VkImageMemoryBarrier, kSampledAttachments.size()> imageReads{};
		for (std::size_t i = 0; i < kSampledAttachments.size(); ++i)
		{
			const auto& attachment = kSampledAttachments[i];
			imageReads[i] = ImageBarrier(coverage.images[attachment.index].image, attachment.rasterLayout, attachment.readLayout,
				VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, attachment.aspect);
		}
		vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, static_cast<std::uint32_t>(imageReads.size()), imageReads.data());
		vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,owner->pipeline);vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,owner->layout,0,1,&owner->descriptors,0,nullptr);
		const auto rowCapacity = static_cast<std::uint32_t>(owner->pixels.size()) * kSampleRows;
		for(std::size_t i=0;i<owner->pixels.size();++i) {
			const Push push{{owner->pixels[i].x,owner->pixels[i].y},static_cast<std::uint32_t>(i) * kSampleRows,rowCapacity};
			vkCmdPushConstants(command,owner->layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);vkCmdDispatch(command,1,1,1);
		}
		// Restore the exact incoming camera layouts before any production consumer.
		for (std::size_t i = 0; i < kSampledAttachments.size(); ++i)
		{
			const auto& attachment = kSampledAttachments[i];
			imageReads[i] = ImageBarrier(coverage.images[attachment.index].image, attachment.readLayout, attachment.rasterLayout,
				VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, attachment.aspect);
		}
		vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			0, 0, nullptr, 0, nullptr, static_cast<std::uint32_t>(imageReads.size()), imageReads.data());
		barrier=BufferBarrier(owner->output,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,1,&barrier,0,nullptr);
		const VkBufferCopy copy{0,0,sampleBytes};vkCmdCopyBuffer(command,owner->output,owner->staging,1,&copy);
		const auto image=coverage.identityDestination.image;
		auto imageBarrier=ImageBarrier(image,coverage.identityFinalLayout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
		vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&imageBarrier);
		for(std::size_t i=0;i<owner->pixels.size();++i) {
			VkBufferImageCopy region{};region.bufferOffset=sampleBytes+i*kResolvedBytes;region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};region.imageOffset={static_cast<std::int32_t>(owner->pixels[i].x),static_cast<std::int32_t>(owner->pixels[i].y),0};region.imageExtent={1,1,1};
			vkCmdCopyImageToBuffer(command,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,owner->staging,1,&region);
		}
		imageBarrier=ImageBarrier(image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,coverage.identityFinalLayout,VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
		vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&imageBarrier);
		barrier=BufferBarrier(owner->staging,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT);vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&barrier,0,nullptr);
		owner->recorded=command;reason.clear();return true;
	}
	bool MarkSubmitted(const std::shared_ptr<Owner>& owner,const Submission& proof,std::string& reason)
	{
		if(!owner) {reason="Missing probe owner.";return false;}std::lock_guard lock(owner->mutex);
		if(owner->discarded || owner->accepted || owner->recorded!=proof.command || owner->token!=proof.token || !MatchesCompletion(proof,proof)) {reason="Submission does not cover the exact recorded probe.";return false;}
		owner->accepted=proof;reason.clear();return true;
	}
	bool Discard(const std::shared_ptr<Owner>& owner,VkCommandBuffer command) noexcept
	{
		if(!owner) return false;std::lock_guard lock(owner->mutex);if(owner->accepted || owner->recorded!=command) return false;
		owner->discarded=true;owner->recorded=VK_NULL_HANDLE;return true;
	}
	std::shared_ptr<const Observation> Read(const std::shared_ptr<Owner>& owner,const Completion& proof,std::string& reason)
	{
		if(!owner) {reason="Missing probe owner.";return {};}std::lock_guard lock(owner->mutex);
		if(!owner->accepted || !MatchesCompletion(*owner->accepted,proof)) {reason="Fence completion belongs to another command/token/submission.";return {};}
		if(owner->completed) {reason.clear();return owner->completed;}
		const auto status=vkGetFenceStatus(owner->device,proof.fence);if(status!=VK_SUCCESS) {reason=status==VK_NOT_READY ? "Exact native fence is not complete." : "Native fence observation failed.";return {};}
		owner->settled=true;void* memory=nullptr;
		if(vmaMapMemory(owner->allocator,owner->stagingMemory,&memory)!=VK_SUCCESS) {reason="Probe staging map failed.";return {};}
		if(vmaInvalidateAllocation(owner->allocator,owner->stagingMemory,0,VK_WHOLE_SIZE)!=VK_SUCCESS) {vmaUnmapMemory(owner->allocator,owner->stagingMemory);reason="Probe staging invalidate failed.";return {};}
		try {
			auto result=std::make_shared<Observation>();result->submission=proof;result->coverageGeneration=owner->generation;result->extent=owner->coverage->extent;result->pixels.resize(owner->pixels.size());
			result->colorFormat = owner->coverage->images[A::Color].format;
			result->depthFormat = owner->coverage->images[A::Depth].format;
			result->standardSampleLocations=owner->standardSampleLocations;result->subPixelPrecisionBits=owner->subPixelPrecisionBits;
			const auto* bytes=static_cast<const std::uint8_t*>(memory);const auto sampleBytes=owner->pixels.size()*kSampleBytes;
			for(std::size_t i=0;i<owner->pixels.size();++i) {
				auto& pixel=result->pixels[i];pixel.pixel=owner->pixels[i];
				const auto* rows = bytes + i * kSampleBytes;
				std::memcpy(pixel.header.data(), rows, kRowBytes);
				std::memcpy(pixel.physicalSamples.data(), rows + kRowBytes, 4 * kRowBytes);
				std::memcpy(pixel.physicalColor.data(), rows + 5 * kRowBytes, 4 * kRowBytes);
				std::memcpy(pixel.physicalDepth.data(), rows + 9 * kRowBytes, kRowBytes);
				std::memcpy(pixel.resolvedColor.data(), rows + 10 * kRowBytes, kRowBytes);
				std::memcpy(&pixel.resolvedDepth, rows + 11 * kRowBytes, sizeof(pixel.resolvedDepth));
				std::memcpy(pixel.resolved.data(),bytes+sampleBytes+i*kResolvedBytes,kResolvedBytes);
				Require(pixel.header==std::array<std::uint32_t,4>{pixel.pixel.x,pixel.pixel.y,4,kMagic},"Probe rows were not written for the exact requested pixel.");
			}
			vmaUnmapMemory(owner->allocator,owner->stagingMemory);owner->completed=std::move(result);reason.clear();return owner->completed;
		} catch(const std::exception& error) {vmaUnmapMemory(owner->allocator,owner->stagingMemory);reason=error.what();return {};}
	}
}
