// Per-view, depth-tested motion outputs for the mesh reconstruction path.
#pragma once

#include "VulkanPostProcessTargets.h"
#include <string>
#include <span>

namespace TerraEngine::Renderer::Vulkan
{
	struct MotionRasterTargets
	{
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		VkRenderPass renderPass = VK_NULL_HANDLE;
		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		VkExtent2D extent{};
		// The caller retains the accepted opaque depth owner through completion.
		VkImageView sourceDepth = VK_NULL_HANDLE;
		VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
		// Four-sample replay borrows the ORIGINAL opaque allocation, not its
		// resolved depth. Retain its actual independent owner through completion.
		std::shared_ptr<const void> sourceDepthOwner;
		PostProcessTargetImage rasterTotalMotion, rasterCameraMotion;
		VkDescriptorSetLayout sampleZeroDescriptorLayout = VK_NULL_HANDLE;
		VkDescriptorPool sampleZeroPool = VK_NULL_HANDLE;
		std::array<VkDescriptorSet, 2> sampleZeroSets{};
		VkPipelineLayout sampleZeroLayout = VK_NULL_HANDLE;
		VkPipeline sampleZeroPipeline = VK_NULL_HANDLE;
		PostProcessTargetImage totalMotion;
		PostProcessTargetImage cameraMotion;
		bool usesCameraMotion = false;

		MotionRasterTargets() = default;
		MotionRasterTargets(const MotionRasterTargets&) = delete;
		MotionRasterTargets& operator=(const MotionRasterTargets&) = delete;
		~MotionRasterTargets();
	};

	struct MotionRasterDepthSource
	{
		PostProcessTargetImage image;
		VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
		VkImageLayout layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		std::shared_ptr<const void> owner;
	};
	struct MotionRasterTargetCreateInfo
	{
		VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		VkExtent2D extent{};
		MotionRasterDepthSource depth;
		bool cameraMotion = false;
		// Actual device feature was enabled, not just advertised by hardware.
		bool sampleZeroMotion4Qualified = false;
		std::span<const std::uint32_t> sampleZeroShader;
	};
	std::shared_ptr<MotionRasterTargets> PrepareMotionRasterTargets(
		const MotionRasterTargetCreateInfo& info, std::string& reason);
	// Call outside a render pass AFTER ending the motion pass. Four-sample
	// images are explicitly fetched at sample zero, never averaged. Empty replay
	// resolves the real cleared invalid values. One-sample is an exact no-op.
	bool RecordMotionSampleZero(VkCommandBuffer command, const MotionRasterTargets& targets) noexcept;

	// Borrow one exact single-sample opaque depth surface. The producer must
	// use the same current deformation, projection, viewport and depth compare
	// convention as the opaque draw. Preparation submits no GPU work.
	std::shared_ptr<MotionRasterTargets> PrepareMotionRasterTargets(
		VkPhysicalDevice physicalDevice, VkDevice device, VmaAllocator allocator,
		VkImageView depthView, VkFormat depthFormat, VkExtent2D extent,
		bool cameraMotion, std::string& reason);

	// Begin the pass after the rendering owner has finished opaque depth.
	// The cleared pixels are explicitly invalid until covered by a valid draw.
	void BeginMotionRasterPass(VkCommandBuffer command, const MotionRasterTargets& targets) noexcept;
}
