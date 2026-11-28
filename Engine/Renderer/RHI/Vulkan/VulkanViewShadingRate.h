#pragma once
#include "VulkanCommonIncludes.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include <cstdint>
#include <memory>
#include <string>

namespace TerraEngine::Renderer::Vulkan
{
	// Borrowed source belongs to the same retained camera target as this owner.
	// It is the single-sample, resolved HDR image before AA/effects/HUD.
	struct ViewShadingRateCreateInfo
	{
		VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		VkImage sourceImage = VK_NULL_HANDLE;
		VkImageView sourceView = VK_NULL_HANDLE;
		VkFormat sourceFormat = VK_FORMAT_UNDEFINED;
		VkImageUsageFlags sourceUsage = 0;
		VkSampleCountFlagBits sourceSamples = VK_SAMPLE_COUNT_1_BIT;
		VkExtent2D sourceExtent{};
		GraphicsSettings::GraphicsCameraRasterCapabilities capabilities;
		VkSampleCountFlagBits rasterSamples = VK_SAMPLE_COUNT_1_BIT;
		std::uint64_t profileGeneration = 0;
	};
	struct ViewShadingRateImageState
	{
		VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
		VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		VkAccessFlags access = 0;
	};
	struct ViewShadingRateRecordedUse
	{
		// Recording facts only. Parent submission/fence ownership decides when
		// these commands become accepted initialization or next-frame rate data.
		ViewShadingRateImageState rateState, sourceState;
		bool initializedFine = false;
		bool sourceRead = false;
		std::uint32_t allowedCodeMask = 0;
	};
	struct ViewShadingRateResources
	{
		VkImage image = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkExtent2D tileSize{}, rasterExtent{}, rateExtent{};
		std::uint32_t allowedCodeMask = 0;
		VkSampleCountFlagBits rasterSamples = VK_SAMPLE_COUNT_1_BIT;
		std::uint64_t profileGeneration = 0;
		ViewShadingRateResources();
		~ViewShadingRateResources();
		ViewShadingRateResources(const ViewShadingRateResources&) = delete;
		ViewShadingRateResources& operator=(const ViewShadingRateResources&) = delete;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// Borrowed read-only allocation metadata for an explicitly selected test.
		// The caller must retain this camera owner while querying VMA; no GPU
		// completion, image contents or total device memory is implied.
		struct AllocationSnapshot { VmaAllocator allocator; VkImage image; VmaAllocation allocation; };
		AllocationSnapshot ReadAllocationForValidation() const noexcept;
#endif
	private:
		struct Impl;
		std::unique_ptr<Impl> impl;
		friend std::shared_ptr<ViewShadingRateResources> CreateViewShadingRateResources(const ViewShadingRateCreateInfo&, std::string&);
		friend bool RecordViewShadingRateFineInit(VkCommandBuffer, const ViewShadingRateResources&, ViewShadingRateImageState, ViewShadingRateRecordedUse&) noexcept;
		friend bool RecordViewShadingRateRefresh(VkCommandBuffer, const ViewShadingRateResources&, ViewShadingRateImageState, ViewShadingRateImageState, ViewShadingRateRecordedUse&) noexcept;
	};
	// No submit/wait/initialization commands. Failure destroys only this candidate;
	// the parent retains the previous usable camera/descriptor owner unchanged.
	std::shared_ptr<ViewShadingRateResources> CreateViewShadingRateResources(const ViewShadingRateCreateInfo&, std::string& reason);
	// Outside a render pass. Seed touches only storage, so first-frame color may
	// still be undefined. Refresh requires caller-proven initialized source and
	// actual source/rate prior layouts. Both finish rate in attachment-read state.
	bool RecordViewShadingRateFineInit(VkCommandBuffer, const ViewShadingRateResources&, ViewShadingRateImageState rateBefore, ViewShadingRateRecordedUse&) noexcept;
	bool RecordViewShadingRateRefresh(VkCommandBuffer, const ViewShadingRateResources&, ViewShadingRateImageState sourceBefore, ViewShadingRateImageState rateBefore, ViewShadingRateRecordedUse&) noexcept;
}
