#include "VulkanPostProcessMotionTargets.h"
#include <map>
#include <stdexcept>
#include <limits>

namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		constexpr VkFormat kMotionFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
		constexpr VkImageUsageFlags kMotionUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
			| VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

		bool CreateMotionImage(MotionRasterTargets& owner, PostProcessTargetImage& image, VkSampleCountFlagBits samples, VkImageUsageFlags usage)
		{
			image.format = kMotionFormat;
			image.usage = usage;
			image.extent = owner.extent;
			VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
			info.imageType = VK_IMAGE_TYPE_2D;
			info.format = image.format;
			info.extent = {image.extent.width, image.extent.height, 1u};
			info.mipLevels = info.arrayLayers = 1u;
			info.samples = samples;
			info.tiling = VK_IMAGE_TILING_OPTIMAL;
			info.usage = image.usage;
			info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			VmaAllocationCreateInfo allocation{};
			allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
			if(vmaCreateImage(owner.allocator, &info, &allocation, &image.image, &image.allocation, nullptr) != VK_SUCCESS)
				return false;
			VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
			view.image = image.image;
			view.viewType = VK_IMAGE_VIEW_TYPE_2D;
			view.format = image.format;
			view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u};
			return vkCreateImageView(owner.device, &view, nullptr, &image.view) == VK_SUCCESS;
		}
		void Require(bool condition, const char* reason) { if(!condition) throw std::runtime_error(reason); }
		void Check(VkResult result, const char* reason) { Require(result == VK_SUCCESS, reason); }
		bool Qualifies(VkPhysicalDevice physical, VkFormat format, VkExtent2D extent,
			VkImageUsageFlags usage, VkSampleCountFlagBits samples)
		{
			VkFormatProperties formatProperties{}; vkGetPhysicalDeviceFormatProperties(physical, format, &formatProperties);
			VkFormatFeatureFlags features = 0;
			if(usage & VK_IMAGE_USAGE_SAMPLED_BIT) features |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
			if(usage & VK_IMAGE_USAGE_STORAGE_BIT) features |= VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
			if(usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) features |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
			if(usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) features |= VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
			VkImageFormatProperties image{};
			return (formatProperties.optimalTilingFeatures & features) == features
				&& vkGetPhysicalDeviceImageFormatProperties(physical, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &image) == VK_SUCCESS
				&& (image.sampleCounts & samples) && extent.width <= image.maxExtent.width && extent.height <= image.maxExtent.height
				&& image.maxExtent.depth >= 1 && image.maxMipLevels >= 1 && image.maxArrayLayers >= 1
				&& std::uint64_t(extent.width) * extent.height * 16u * samples <= image.maxResourceSize;
		}
		bool SelectShader(std::span<const std::uint32_t> words)
		{
			// Bound the actual installed module and require its fixed sampler-free
			// two-image ABI before constructing descriptors or a compute pipeline.
			if(words.size()<5 || reinterpret_cast<std::uintptr_t>(words.data())%alignof(std::uint32_t)
				|| words[0]!=0x07230203u || words[1]<0x00010000u || words[1]>0x00010600u || !words[3] || words[4])return false;
			std::map<std::uint32_t,std::uint32_t> bindings,sets,pointers,variables,floats,zeros;
			struct Image {std::uint32_t scalar,dimension,depth,arrayed,ms,sampled,format;};
			std::map<std::uint32_t,Image> images;
			bool main=false,local=false,sampleZeroFetch=false;std::uint32_t entry=0;
			for(std::size_t offset=5;offset<words.size();)
			{
				const auto count=words[offset]>>16,op=words[offset]&65535u;if(!count||count>words.size()-offset)return false;
				const auto* w=words.data()+offset;
				if(op==15){if(count<5||main||w[1]!=5||w[3]!=0x6e69616du||w[4])return false;main=true;entry=w[2];}
				else if(op==16 && count==6 && w[2]==17){local=w[1]==entry&&w[3]==8&&w[4]==8&&w[5]==1;}
				else if(op==22 && count==3)floats[w[1]]=w[2];
				else if(op==43 && count==4 && w[3]==0)zeros[w[2]]=w[1];
				else if(op==95){if(count!=7||w[5]!=64||!zeros.contains(w[6]))return false;sampleZeroFetch=true;}
				else if(op==25 && count>=9)images[w[1]]={w[2],w[3],w[4],w[5],w[6],w[7],w[8]};
				else if(op==32 && count==4)pointers[w[1]]=w[3];
				else if(op==59 && count>=4){if(w[3]==9)return false;if(w[3]==0)variables[w[2]]=w[1];}
				else if(op==71 && count==4){if(w[2]==33)bindings[w[1]]=w[3];else if(w[2]==34)sets[w[1]]=w[3];}
				offset+=count;
			}
			if(!main||!local||!sampleZeroFetch||variables.size()!=2)return false;
			std::uint32_t mask=0;
			for(const auto& [id,type]:variables)
			{
				if(!bindings.contains(id)||!sets.contains(id)||sets.at(id)!=0||bindings.at(id)>1||!pointers.contains(type))return false;
				const auto image=images.find(pointers.at(type));if(image==images.end())return false;
				const auto& value=image->second;const auto binding=bindings.at(id);
				if(!floats.contains(value.scalar)||floats.at(value.scalar)!=32||value.dimension!=1||value.depth==1||value.arrayed||value.ms!=(binding==0?1u:0u)
					||value.sampled!=(binding==0?1u:2u)||value.format!=(binding==0?0u:1u))return false;
				if(mask&(1u<<binding))return false;mask|=1u<<binding;
			}
			return mask==3;
		}
		void PrepareSelection(MotionRasterTargets& owner, std::span<const std::uint32_t> words)
		{
			Require(SelectShader(words),"Motion sample-zero shader has an incompatible fixed compute/image ABI.");
			const std::array bindings{VkDescriptorSetLayoutBinding{0,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
				VkDescriptorSetLayoutBinding{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
			VkDescriptorSetLayoutCreateInfo descriptor{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};descriptor.bindingCount=2;descriptor.pBindings=bindings.data();
			Check(vkCreateDescriptorSetLayout(owner.device,&descriptor,nullptr,&owner.sampleZeroDescriptorLayout),"Motion sample-zero descriptor layout failed.");
			const std::uint32_t count=owner.usesCameraMotion?2:1;
			const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,count},VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,count}};
			VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=count;pool.poolSizeCount=2;pool.pPoolSizes=sizes.data();
			Check(vkCreateDescriptorPool(owner.device,&pool,nullptr,&owner.sampleZeroPool),"Motion sample-zero descriptor pool failed.");
			const std::array layouts{owner.sampleZeroDescriptorLayout,owner.sampleZeroDescriptorLayout};
			VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=owner.sampleZeroPool;allocate.descriptorSetCount=count;allocate.pSetLayouts=layouts.data();
			Check(vkAllocateDescriptorSets(owner.device,&allocate,owner.sampleZeroSets.data()),"Motion sample-zero descriptors failed.");
			for(std::uint32_t i=0;i<count;++i)
			{
				const auto& raster=i?owner.rasterCameraMotion:owner.rasterTotalMotion;const auto& output=i?owner.cameraMotion:owner.totalMotion;
				const std::array images{VkDescriptorImageInfo{VK_NULL_HANDLE,raster.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},VkDescriptorImageInfo{VK_NULL_HANDLE,output.view,VK_IMAGE_LAYOUT_GENERAL}};
				std::array<VkWriteDescriptorSet,2> writes{};
				for(std::uint32_t b=0;b<2;++b){writes[b]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[b].dstSet=owner.sampleZeroSets[i];writes[b].dstBinding=b;writes[b].descriptorCount=1;writes[b].descriptorType=bindings[b].descriptorType;writes[b].pImageInfo=&images[b];}
				vkUpdateDescriptorSets(owner.device,2,writes.data(),0,nullptr);
			}
			VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=1;layout.pSetLayouts=&owner.sampleZeroDescriptorLayout;
			Check(vkCreatePipelineLayout(owner.device,&layout,nullptr,&owner.sampleZeroLayout),"Motion sample-zero pipeline layout failed.");
			struct Module {VkDevice device;VkShaderModule handle=VK_NULL_HANDLE;~Module(){if(handle)vkDestroyShaderModule(device,handle,nullptr);}} module{owner.device};
			VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};shader.codeSize=words.size_bytes();shader.pCode=words.data();
			Check(vkCreateShaderModule(owner.device,&shader,nullptr,&module.handle),"Motion sample-zero module failed.");
			VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};pipeline.layout=owner.sampleZeroLayout;
			pipeline.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};pipeline.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;pipeline.stage.module=module.handle;pipeline.stage.pName="main";
			Check(vkCreateComputePipelines(owner.device,VK_NULL_HANDLE,1,&pipeline,nullptr,&owner.sampleZeroPipeline),"Motion sample-zero pipeline failed.");
		}

	}

	MotionRasterTargets::~MotionRasterTargets()
	{
		if(sampleZeroPipeline) vkDestroyPipeline(device,sampleZeroPipeline,nullptr);
		if(sampleZeroPool) vkDestroyDescriptorPool(device,sampleZeroPool,nullptr);
		if(sampleZeroLayout) vkDestroyPipelineLayout(device,sampleZeroLayout,nullptr);
		if(sampleZeroDescriptorLayout) vkDestroyDescriptorSetLayout(device,sampleZeroDescriptorLayout,nullptr);
		if(framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
		if(renderPass) vkDestroyRenderPass(device, renderPass, nullptr);
		for(auto* image : {&totalMotion, &cameraMotion, &rasterTotalMotion, &rasterCameraMotion})
		{
			if(image->view) vkDestroyImageView(device, image->view, nullptr);
			if(image->image) vmaDestroyImage(allocator, image->image, image->allocation);
		}
	}

	std::shared_ptr<MotionRasterTargets> PrepareMotionRasterTargets(
		VkPhysicalDevice physicalDevice, VkDevice device, VmaAllocator allocator,
		VkImageView depthView, VkFormat depthFormat, VkExtent2D extent,
		bool cameraMotion, std::string& reason)
	{
		// Compatibility entry retains the original one-sample borrowing contract.
		MotionRasterTargetCreateInfo info;info.physicalDevice=physicalDevice;info.device=device;info.allocator=allocator;
		info.extent=extent;info.cameraMotion=cameraMotion;info.depth.image.view=depthView;info.depth.image.format=depthFormat;
		info.depth.image.extent=extent;info.depth.image.usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
		return PrepareMotionRasterTargets(info,reason);
	}
	std::shared_ptr<MotionRasterTargets> PrepareMotionRasterTargets(const MotionRasterTargetCreateInfo& info, std::string& reason)
	{
		try
		{
			const auto physicalDevice=info.physicalDevice;const auto device=info.device;const auto allocator=info.allocator;
			const auto extent=info.extent;const auto depthView=info.depth.image.view;const auto depthFormat=info.depth.image.format;
			const auto cameraMotion=info.cameraMotion;const auto samples=info.depth.samples;const bool four=samples==VK_SAMPLE_COUNT_4_BIT;
			Require(samples==VK_SAMPLE_COUNT_1_BIT||four,"Motion replay supports exactly one or four opaque samples.");
			if(four)
			{
				VkPhysicalDeviceFeatures features{};if(physicalDevice)vkGetPhysicalDeviceFeatures(physicalDevice,&features);
				Require(info.sampleZeroMotion4Qualified && features.sampleRateShading && info.depth.owner && info.depth.image.image
					&& info.depth.layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
					"Four-sample motion needs enabled sample shading and the retained original read-only opaque depth.");
			}
			Require(info.depth.image.extent.width==extent.width && info.depth.image.extent.height==extent.height
				&& (info.depth.image.usage&VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
				&& (info.depth.layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL||info.depth.layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL),"Opaque motion depth metadata does not match its exact extent/usage.");

			if(!physicalDevice || !device || !allocator || !depthView || extent.width == 0u || extent.height == 0u
				|| (depthFormat != VK_FORMAT_D32_SFLOAT && depthFormat != VK_FORMAT_D16_UNORM))
			{
				reason = "Motion raster requires a current depth-only surface at a nonzero extent.";
				return {};
			}
			VkPhysicalDeviceProperties limits{};
			vkGetPhysicalDeviceProperties(physicalDevice, &limits);
			VkImageFormatProperties imageSupport{};
			if(vkGetPhysicalDeviceImageFormatProperties(physicalDevice, kMotionFormat, VK_IMAGE_TYPE_2D,
				VK_IMAGE_TILING_OPTIMAL, kMotionUsage, 0, &imageSupport) != VK_SUCCESS
				|| extent.width > imageSupport.maxExtent.width || extent.height > imageSupport.maxExtent.height
				|| extent.width > limits.limits.maxFramebufferWidth || extent.height > limits.limits.maxFramebufferHeight
				|| (imageSupport.sampleCounts & VK_SAMPLE_COUNT_1_BIT) == 0u)
			{
				reason = "The selected device cannot allocate sampled motion color attachments at this view extent.";
				return {};
			}
			Require(Qualifies(physicalDevice,depthFormat,extent,info.depth.image.usage,samples),"Opaque depth format/usage/sample count is unsupported.");
			if(four)
			{
				Require(limits.limits.standardSampleLocations && limits.limits.maxComputeWorkGroupInvocations>=64
					&& limits.limits.maxComputeWorkGroupSize[0]>=8 && limits.limits.maxComputeWorkGroupSize[1]>=8
					&& (std::uint64_t(extent.width)+7)/8<=limits.limits.maxComputeWorkGroupCount[0]
					&& (std::uint64_t(extent.height)+7)/8<=limits.limits.maxComputeWorkGroupCount[1]
					&& Qualifies(physicalDevice,kMotionFormat,extent,kMotionUsage,samples)
					&& Qualifies(physicalDevice,kMotionFormat,extent,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_SAMPLE_COUNT_1_BIT),
					"Four-sample motion images, sample positions or extraction workgroups are unsupported.");
			}
			auto result = std::make_shared<MotionRasterTargets>();
			result->device = device;
			result->allocator = allocator;
			result->extent = extent;
			result->sourceDepth = depthView;
			result->usesCameraMotion = cameraMotion;result->samples=samples;result->sourceDepthOwner=info.depth.owner;
			const auto outputUsage=four ? VkImageUsageFlags(VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT) : kMotionUsage;
			if(!CreateMotionImage(*result, result->totalMotion,VK_SAMPLE_COUNT_1_BIT,outputUsage)
				|| (cameraMotion && !CreateMotionImage(*result, result->cameraMotion,VK_SAMPLE_COUNT_1_BIT,outputUsage))
				|| (four && (!CreateMotionImage(*result,result->rasterTotalMotion,samples,kMotionUsage)
					|| (cameraMotion && !CreateMotionImage(*result,result->rasterCameraMotion,samples,kMotionUsage)))))
			{
				reason = "The required motion images or their views could not be allocated.";
				return {};
			}
			const std::uint32_t colorCount = cameraMotion ? 2u : 1u;
			std::array<VkAttachmentDescription, 3> attachments{};
			std::array<VkAttachmentReference, 2> colors{};
			for(std::uint32_t index = 0; index < colorCount; ++index)
			{
				attachments[index] = {0, kMotionFormat, samples, VK_ATTACHMENT_LOAD_OP_CLEAR,
					VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
					VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
				colors[index] = {index, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
			}
			// Opaque depth is loaded and read through the exact same sample count.
			// There are no depth writes from the velocity variant or its pipeline.
			attachments[colorCount] = {0, depthFormat, samples, VK_ATTACHMENT_LOAD_OP_LOAD,
				VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
				info.depth.layout, info.depth.layout};
			const VkAttachmentReference depth{colorCount, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
			VkSubpassDescription subpass{};
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.colorAttachmentCount = colorCount;
			subpass.pColorAttachments = colors.data();
			subpass.pDepthStencilAttachment = &depth;
			constexpr auto depthStages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			constexpr auto motionStages = depthStages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			constexpr auto sampledStages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
				| VK_PIPELINE_STAGE_TRANSFER_BIT;
			constexpr auto sampledAccess = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
			const std::array dependencies{
				VkSubpassDependency{VK_SUBPASS_EXTERNAL, 0u, motionStages | sampledStages, motionStages,
					VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | sampledAccess,
					VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0u},
				VkSubpassDependency{0u, VK_SUBPASS_EXTERNAL, motionStages, motionStages | sampledStages,
					VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
					VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | sampledAccess, 0u}};
			VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
			pass.attachmentCount = colorCount + 1u;
			pass.pAttachments = attachments.data();
			pass.subpassCount = 1u;
			pass.pSubpasses = &subpass;
			pass.dependencyCount = static_cast<std::uint32_t>(dependencies.size());
			pass.pDependencies = dependencies.data();
			if(vkCreateRenderPass(device, &pass, nullptr, &result->renderPass) != VK_SUCCESS)
			{
				reason = "The depth-preserving motion render pass could not be prepared.";
				return {};
			}
			const auto totalView=four ? result->rasterTotalMotion.view : result->totalMotion.view;
			const auto cameraView=four ? result->rasterCameraMotion.view : result->cameraMotion.view;
			const std::array views{totalView, cameraMotion ? cameraView : depthView, depthView};
			VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
			framebuffer.renderPass = result->renderPass;
			framebuffer.attachmentCount = colorCount + 1u;
			framebuffer.pAttachments = views.data();
			framebuffer.width = extent.width;
			framebuffer.height = extent.height;
			framebuffer.layers = 1u;
			if(vkCreateFramebuffer(device, &framebuffer, nullptr, &result->framebuffer) != VK_SUCCESS)
			{
				reason = "The motion framebuffer could not borrow the current opaque depth view.";
				return {};
			}
			if(four)PrepareSelection(*result,info.sampleZeroShader);
			reason.clear();
			return result;
		}
		catch(const std::exception& error){reason=error.what();return {};}
		catch(...){reason="Motion target preparation failed without replacing the previous owner.";return {};}
	}

	void BeginMotionRasterPass(VkCommandBuffer command, const MotionRasterTargets& targets) noexcept
	{
		const std::array<VkClearValue, 2> clearInvalid{};
		VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
		begin.renderPass = targets.renderPass;
		begin.framebuffer = targets.framebuffer;
		begin.renderArea.extent = targets.extent;
		begin.clearValueCount = targets.usesCameraMotion ? 2u : 1u;
		begin.pClearValues = clearInvalid.data();
		vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
	}
	bool RecordMotionSampleZero(VkCommandBuffer command, const MotionRasterTargets& targets) noexcept
	{
		if(targets.samples==VK_SAMPLE_COUNT_1_BIT)return true;
		if(!command||targets.samples!=VK_SAMPLE_COUNT_4_BIT||!targets.sampleZeroPipeline||!targets.sampleZeroLayout
			||!targets.extent.width||!targets.extent.height||!targets.sampleZeroSets[0]||!targets.totalMotion.image
			||!targets.rasterTotalMotion.image||!targets.sourceDepthOwner
			||(targets.usesCameraMotion&&(!targets.sampleZeroSets[1]||!targets.cameraMotion.image||!targets.rasterCameraMotion.image)))return false;
		vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,targets.sampleZeroPipeline);
		for(std::uint32_t index=0;index<(targets.usesCameraMotion?2u:1u);++index)
		{
			const auto& image=index?targets.cameraMotion:targets.totalMotion;
			VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
			barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;barrier.image=image.image;
			barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};barrier.dstAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
			// Discard the previous output only after ordering its prior consumers;
			// recording never changes CPU layout truth for a discarded command.
			vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
			vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,targets.sampleZeroLayout,0,1,&targets.sampleZeroSets[index],0,nullptr);
			vkCmdDispatch(command,(targets.extent.width+7)/8,(targets.extent.height+7)/8,1);
			barrier.oldLayout=VK_IMAGE_LAYOUT_GENERAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_TRANSFER_READ_BIT;
			vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
		}
		return true;
	}

}
