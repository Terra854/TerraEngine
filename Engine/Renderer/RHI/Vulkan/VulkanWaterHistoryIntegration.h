// Protected camera glue for the independently qualified native Water coverage kernel.
#pragma once
#include "VulkanWaterHistory.h"
#include "VulkanPostProcessTemporalView.h"
#include "VulkanPostProcessPasses.h"
namespace TerraEngine::Renderer::Vulkan
{
	// Retain already commissioned topology only for this exact unchanged native
	// surface/raster tuple. Actual Water demand still decides every draw/dispatch.
	bool KeepCommissionedWaterTopology(const PostProcessTargetBundle *, const RenderViewPresentationInput &,
									   const GraphicsSettings::GraphicsSettingsSnapshot &,
									   const PreparedPostProcessViewResources &) noexcept;
	struct WaterHistoryCameraCache;
	struct WaterHistoryCameraInput
	{
		bool temporalEnabled = false;
		VkPhysicalDevice physical = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		bool meshShaderEnabled = false, fragmentStoresAndAtomicsEnabled = false, sampleRateShadingEnabled = false;
		WaterRasterTarget depth;
		const TemporalViewFramePlan *temporal = nullptr;
		std::shared_ptr<const PostProcessMotionBuffers> motion;
		std::shared_ptr<const WaterFrameResources> current, acceptedPrevious;
		WaterHistoryEffectSources currentEffects, acceptedPreviousEffects;
		std::shared_ptr<TemporalPass> resolve;
	};
	struct WaterHistoryCameraPrepared
	{
		std::shared_ptr<const WaterHistoryFrame> frame;
		std::shared_ptr<const TemporalWaterBindings> bindings;
	};
	// No work is a successful empty output; a real obligation that cannot be
	// qualified fails before coverage commands, preserving prior native owners.
	bool PrepareCameraWaterHistory(const WaterHistoryCameraInput &, std::shared_ptr<WaterHistoryCameraCache> &cache,
								   WaterHistoryCameraPrepared &, std::string &reason);
} // namespace TerraEngine::Renderer::Vulkan
