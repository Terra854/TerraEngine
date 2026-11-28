#include "VulkanViewShadingRate.h"
#include "Resource/ResourceManager.h"
#include <array>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		struct Constants { std::uint32_t raster[2], tile[2], rate[2], mask, reserved; };
		static_assert(sizeof(Constants) == 32 && offsetof(Constants, tile) == 8 && offsetof(Constants, rate) == 16 && offsetof(Constants, mask) == 24);
		constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;
		constexpr auto kReadRate = ViewShadingRateImageState{VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR,
			VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR, VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR};
		constexpr auto kWriteRate = ViewShadingRateImageState{VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT};
		constexpr auto kReadColor = ViewShadingRateImageState{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT};
		constexpr std::uint32_t kValidCodes = (1u << 0u) | (1u << 1u) | (1u << 2u) | (1u << 4u) | (1u << 5u) | (1u << 6u) | (1u << 8u) | (1u << 9u) | (1u << 10u);
		void Require(bool valid, const char* message) { if(!valid) throw std::runtime_error(message); }
		bool RateState(ViewShadingRateImageState state) noexcept
		{
			return state.stage && (state.layout == VK_IMAGE_LAYOUT_UNDEFINED || state.layout == VK_IMAGE_LAYOUT_GENERAL
				|| state.layout == VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
		}
		bool ColorState(ViewShadingRateImageState state) noexcept
		{
			return state.stage && (state.layout == VK_IMAGE_LAYOUT_GENERAL || state.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
				|| state.layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL || state.layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
				|| state.layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		}
		void Barrier(VkCommandBuffer command, VkImage image, ViewShadingRateImageState before, ViewShadingRateImageState after) noexcept
		{
			VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			barrier.srcAccessMask = before.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0u : before.access; barrier.dstAccessMask = after.access;
			barrier.oldLayout = before.layout; barrier.newLayout = after.layout; barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			vkCmdPipelineBarrier(command, before.layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : before.stage,
				after.stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		}
		void MakeLayout(VkDevice device, bool seed, VkDescriptorSetLayout& descriptor, VkPipelineLayout& pipeline)
		{
			const std::array bindings{VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
				VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
			VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; set.bindingCount = seed ? 1u : 2u;
			set.pBindings = seed ? &bindings[1] : bindings.data();
			Require(vkCreateDescriptorSetLayout(device, &set, nullptr, &descriptor) == VK_SUCCESS, "Per-view VRS descriptor layout creation failed.");
			const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Constants)};
			VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; info.setLayoutCount = 1; info.pSetLayouts = &descriptor;
			info.pushConstantRangeCount = 1; info.pPushConstantRanges = &push;
			Require(vkCreatePipelineLayout(device, &info, nullptr, &pipeline) == VK_SUCCESS, "Per-view VRS pipeline layout creation failed.");
		}
		void MakePipeline(VkDevice device, const char* path, const char* entry, VkPipelineLayout layout, VkPipeline& pipeline)
		{
			auto& resources = ResourceManager::Instance(); const auto bytes = resources.ReadFileBytes(resources.ResolveEngineAssetPath(path));
			Require(bytes.size() >= 20u && bytes.size() % 4u == 0u, "Per-view VRS SPIR-V is missing or truncated.");
			std::vector<std::uint32_t> words(bytes.size() / 4u); std::memcpy(words.data(), bytes.data(), bytes.size());
			Require(words[0] == 0x07230203u, "Per-view VRS shader has invalid SPIR-V magic.");
			VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; moduleInfo.codeSize = bytes.size(); moduleInfo.pCode = words.data();
			VkShaderModule module = VK_NULL_HANDLE; Require(vkCreateShaderModule(device, &moduleInfo, nullptr, &module) == VK_SUCCESS, "Per-view VRS shader module creation failed.");
			VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO}; info.layout = layout;
			info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; info.stage.module = module; info.stage.pName = entry;
			const auto result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline); vkDestroyShaderModule(device, module, nullptr);
			Require(result == VK_SUCCESS, "Per-view VRS compute pipeline creation failed.");
		}
		void Dispatch(VkCommandBuffer command, const ViewShadingRateResources& owner, VkPipeline pipeline, VkPipelineLayout layout, VkDescriptorSet descriptors) noexcept
		{
			const Constants constants{{owner.rasterExtent.width, owner.rasterExtent.height}, {owner.tileSize.width, owner.tileSize.height},
				{owner.rateExtent.width, owner.rateExtent.height}, owner.allowedCodeMask, 0u};
			vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
			vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &descriptors, 0, nullptr);
			vkCmdPushConstants(command, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
			vkCmdDispatch(command, (owner.rateExtent.width + 7u) / 8u, (owner.rateExtent.height + 7u) / 8u, 1);
		}
	}
	struct ViewShadingRateResources::Impl
	{
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;
		VkImage sourceImage = VK_NULL_HANDLE;
		VkDescriptorPool pool = VK_NULL_HANDLE;
		VkDescriptorSetLayout seedDescriptor = VK_NULL_HANDLE, refreshDescriptor = VK_NULL_HANDLE;
		VkPipelineLayout seedLayout = VK_NULL_HANDLE, refreshLayout = VK_NULL_HANDLE;
		VkPipeline seed = VK_NULL_HANDLE, refresh = VK_NULL_HANDLE;
		VkDescriptorSet seedSet = VK_NULL_HANDLE, refreshSet = VK_NULL_HANDLE;
	};
	ViewShadingRateResources::ViewShadingRateResources() : impl(std::make_unique<Impl>()) {}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	ViewShadingRateResources::AllocationSnapshot ViewShadingRateResources::ReadAllocationForValidation() const noexcept
	{
		// The private owner allocates only this rate image. Its source color is
		// borrowed from the camera and is counted through that camera's owner.
		return impl ? AllocationSnapshot{impl->allocator, image, impl->allocation} : AllocationSnapshot{};
	}
#endif
	ViewShadingRateResources::~ViewShadingRateResources()
	{
		// No hidden queue wait. Parent retains this shared owner and borrowed
		// scene image until every recorded/submitted/descriptor borrower retires.
		if(!impl || !impl->device) return; const auto device = impl->device;
		if(impl->seed) vkDestroyPipeline(device, impl->seed, nullptr);
		if(impl->refresh) vkDestroyPipeline(device, impl->refresh, nullptr);
		if(impl->seedLayout) vkDestroyPipelineLayout(device, impl->seedLayout, nullptr);
		if(impl->refreshLayout) vkDestroyPipelineLayout(device, impl->refreshLayout, nullptr);
		if(impl->pool) vkDestroyDescriptorPool(device, impl->pool, nullptr);
		if(impl->seedDescriptor) vkDestroyDescriptorSetLayout(device, impl->seedDescriptor, nullptr);
		if(impl->refreshDescriptor) vkDestroyDescriptorSetLayout(device, impl->refreshDescriptor, nullptr);
		if(view) vkDestroyImageView(device, view, nullptr);
		if(image) vmaDestroyImage(impl->allocator, image, impl->allocation);
	}
	std::shared_ptr<ViewShadingRateResources> CreateViewShadingRateResources(const ViewShadingRateCreateInfo& info, std::string& reason)
	{
		reason.clear();
		try {
			const auto& caps = info.capabilities;
			Require(info.physicalDevice && info.device && info.allocator && info.sourceImage && info.sourceView, "Per-view VRS requires live device and resolved color owners.");
			Require(info.profileGeneration && caps.backendResourceGeneration && caps.vrsAttachmentQualified, "Per-view VRS capability/profile ownership is unavailable.");
			Require(info.sourceSamples == VK_SAMPLE_COUNT_1_BIT && (info.sourceFormat == VK_FORMAT_R16G16B16A16_SFLOAT || info.sourceFormat == VK_FORMAT_R32G32B32A32_SFLOAT)
				&& (info.sourceUsage & VK_IMAGE_USAGE_SAMPLED_BIT), "Per-view VRS source must be sampled single-sample resolved HDR.");
			Require(info.rasterSamples == VK_SAMPLE_COUNT_1_BIT || (info.rasterSamples == VK_SAMPLE_COUNT_4_BIT && caps.coverage4Qualified), "Per-view VRS raster coverage is unqualified.");
			const auto mask = info.rasterSamples == VK_SAMPLE_COUNT_4_BIT ? caps.rateCodeMask4 : caps.rateCodeMask1;
			Require((mask & 1u) && (mask & ~1u) && !(mask & ~kValidCodes), "Per-view VRS has no legal coarse rate/sample pair.");
			Require(info.sourceExtent.width && info.sourceExtent.height && caps.tileWidth && caps.tileHeight, "Per-view VRS source/tile extent is empty.");
			const VkExtent2D rateExtent{info.sourceExtent.width / caps.tileWidth + (info.sourceExtent.width % caps.tileWidth != 0u),
				info.sourceExtent.height / caps.tileHeight + (info.sourceExtent.height % caps.tileHeight != 0u)};
			Require(rateExtent.width <= caps.maxRateImageWidth && rateExtent.height <= caps.maxRateImageHeight, "Per-view VRS map exceeds copied device limits.");
			VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(info.physicalDevice, &properties);
			Require(properties.limits.maxComputeWorkGroupInvocations >= 64u && properties.limits.maxComputeWorkGroupSize[0] >= 8u && properties.limits.maxComputeWorkGroupSize[1] >= 8u
				&& (rateExtent.width + 7u) / 8u <= properties.limits.maxComputeWorkGroupCount[0] && (rateExtent.height + 7u) / 8u <= properties.limits.maxComputeWorkGroupCount[1], "Per-view VRS dispatch exceeds actual compute limits.");
			VkFormatProperties rateFormat{}; vkGetPhysicalDeviceFormatProperties(info.physicalDevice, VK_FORMAT_R8_UINT, &rateFormat);
			constexpr auto required = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;
			Require((rateFormat.optimalTilingFeatures & required) == required, "Per-view VRS R8 storage/rate format features are unavailable.");
			VkImageFormatProperties rateLimits{}, sourceLimits{};
			Require(vkGetPhysicalDeviceImageFormatProperties(info.physicalDevice, VK_FORMAT_R8_UINT, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, kUsage, 0, &rateLimits) == VK_SUCCESS
				&& rateExtent.width <= rateLimits.maxExtent.width && rateExtent.height <= rateLimits.maxExtent.height && rateLimits.maxExtent.depth >= 1u
				&& rateLimits.maxMipLevels && rateLimits.maxArrayLayers && (rateLimits.sampleCounts & VK_SAMPLE_COUNT_1_BIT), "Per-view VRS exact rate-image usage/extent is unsupported.");
			Require(vkGetPhysicalDeviceImageFormatProperties(info.physicalDevice, info.sourceFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, info.sourceUsage, 0, &sourceLimits) == VK_SUCCESS
				&& info.sourceExtent.width <= sourceLimits.maxExtent.width && info.sourceExtent.height <= sourceLimits.maxExtent.height
				&& sourceLimits.maxExtent.depth >= 1u && sourceLimits.maxMipLevels && sourceLimits.maxArrayLayers && (sourceLimits.sampleCounts & VK_SAMPLE_COUNT_1_BIT), "Per-view VRS exact resolved source usage/extent is unsupported.");
			auto owner = std::make_shared<ViewShadingRateResources>(); auto& native = *owner->impl;
			native.device = info.device; native.allocator = info.allocator; native.sourceImage = info.sourceImage;
			owner->rasterExtent = info.sourceExtent; owner->tileSize = {caps.tileWidth, caps.tileHeight}; owner->rateExtent = rateExtent;
			owner->allowedCodeMask = mask; owner->rasterSamples = info.rasterSamples; owner->profileGeneration = info.profileGeneration;
			VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; image.imageType = VK_IMAGE_TYPE_2D; image.format = VK_FORMAT_R8_UINT;
			image.extent = {rateExtent.width, rateExtent.height, 1}; image.mipLevels = image.arrayLayers = 1; image.samples = VK_SAMPLE_COUNT_1_BIT;
			image.tiling = VK_IMAGE_TILING_OPTIMAL; image.usage = kUsage; image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			VmaAllocationCreateInfo allocation{}; allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
			Require(vmaCreateImage(native.allocator, &image, &allocation, &owner->image, &native.allocation, nullptr) == VK_SUCCESS, "Per-view VRS rate-image allocation failed.");
			VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; view.image = owner->image; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = VK_FORMAT_R8_UINT;
			view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}; Require(vkCreateImageView(info.device, &view, nullptr, &owner->view) == VK_SUCCESS, "Per-view VRS image view creation failed.");
			MakeLayout(info.device, true, native.seedDescriptor, native.seedLayout); MakeLayout(info.device, false, native.refreshDescriptor, native.refreshLayout);
			const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1}, VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2}};
			VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pool.maxSets = 2; pool.poolSizeCount = static_cast<std::uint32_t>(sizes.size()); pool.pPoolSizes = sizes.data();
			Require(vkCreateDescriptorPool(info.device, &pool, nullptr, &native.pool) == VK_SUCCESS, "Per-view VRS private descriptor pool creation failed.");
			const std::array layouts{native.seedDescriptor, native.refreshDescriptor}; std::array<VkDescriptorSet, 2> sets{};
			VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; allocate.descriptorPool = native.pool; allocate.descriptorSetCount = 2; allocate.pSetLayouts = layouts.data();
			Require(vkAllocateDescriptorSets(info.device, &allocate, sets.data()) == VK_SUCCESS, "Per-view VRS private descriptor allocation failed."); native.seedSet = sets[0]; native.refreshSet = sets[1];
			const VkDescriptorImageInfo output{VK_NULL_HANDLE, owner->view, VK_IMAGE_LAYOUT_GENERAL}, source{VK_NULL_HANDLE, info.sourceView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			std::array<VkWriteDescriptorSet, 3> writes{};
			for(auto& write : writes) { write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; write.descriptorCount = 1; }
			writes[0].dstSet = native.seedSet; writes[0].dstBinding = 1; writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; writes[0].pImageInfo = &output;
			writes[1].dstSet = native.refreshSet; writes[1].dstBinding = 0; writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; writes[1].pImageInfo = &source;
			writes[2].dstSet = native.refreshSet; writes[2].dstBinding = 1; writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; writes[2].pImageInfo = &output;
			vkUpdateDescriptorSets(info.device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
			MakePipeline(info.device, "Shaders/PostProcess/VRSSeedView.comp.spv", "SeedFine", native.seedLayout, native.seed);
			MakePipeline(info.device, "Shaders/PostProcess/VRSGenerateView.comp.spv", "main", native.refreshLayout, native.refresh);
			return owner;
		} catch(const std::exception& error) { reason = error.what(); return {}; }
	}
	bool RecordViewShadingRateFineInit(VkCommandBuffer command, const ViewShadingRateResources& owner, ViewShadingRateImageState before, ViewShadingRateRecordedUse& recorded) noexcept
	{
		recorded = {}; if(!command || !owner.impl || !owner.image || !owner.impl->seed || !RateState(before)) return false;
		Barrier(command, owner.image, before, kWriteRate); Dispatch(command, owner, owner.impl->seed, owner.impl->seedLayout, owner.impl->seedSet);
		Barrier(command, owner.image, kWriteRate, kReadRate); recorded.rateState = kReadRate; recorded.initializedFine = true; recorded.allowedCodeMask = owner.allowedCodeMask; return true;
	}
	bool RecordViewShadingRateRefresh(VkCommandBuffer command, const ViewShadingRateResources& owner, ViewShadingRateImageState sourceBefore, ViewShadingRateImageState rateBefore, ViewShadingRateRecordedUse& recorded) noexcept
	{
		recorded = {}; if(!command || !owner.impl || !owner.image || !owner.impl->refresh || !ColorState(sourceBefore)
			|| !RateState(rateBefore) || rateBefore.layout == VK_IMAGE_LAYOUT_UNDEFINED) return false;
		// Called after this camera's resolved pre-AA color exists. All work stays
		// on the parent's graphics queue; future raster reads observe this write.
		Barrier(command, owner.impl->sourceImage, sourceBefore, kReadColor); Barrier(command, owner.image, rateBefore, kWriteRate);
		Dispatch(command, owner, owner.impl->refresh, owner.impl->refreshLayout, owner.impl->refreshSet); Barrier(command, owner.image, kWriteRate, kReadRate);
		recorded.rateState = kReadRate; recorded.sourceState = kReadColor; recorded.sourceRead = true; recorded.allowedCodeMask = owner.allowedCodeMask; return true;
	}
}
