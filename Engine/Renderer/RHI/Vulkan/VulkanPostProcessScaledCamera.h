// Native internal-resolution camera raster owner.
#pragma once
#include "VulkanPostProcessTargets.h"
#include "VulkanCameraRasterConfiguration.h"
#include <string>

namespace TerraEngine::Renderer::Vulkan
{
	struct ScaledCameraTargets
	{
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		VkRenderPass renderPass = VK_NULL_HANDLE;
		bool ownsRenderPass = false;
		bool ownsImages = true;
		std::shared_ptr<const void> borrowedImageOwner;
		std::optional<CameraRasterRateAttachment> shadingRate;
		VkExtent2D extent{};
		bool initialized = false; // Set only by the queue-accepted output boundary.
		PostProcessTargetImage color;
		PostProcessTargetImage identity;
		PostProcessTargetImage depth;

		ScaledCameraTargets() = default;
		ScaledCameraTargets(const ScaledCameraTargets&) = delete;
		ScaledCameraTargets& operator=(const ScaledCameraTargets&) = delete;
		~ScaledCameraTargets();
	};

	struct ScaledCameraBorrowedImages
	{
		PostProcessTargetImage color, identity, depth;
		VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
		std::shared_ptr<const void> owner;
	};
	struct ScaledCameraCreateInfo
	{
		VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		VkFormat colorFormat = VK_FORMAT_UNDEFINED, depthFormat = VK_FORMAT_UNDEFINED;
		VkExtent2D internalExtent{};
		// A supplied pass is a trusted exact compatible owner retained by caller.
		// Otherwise the factory creates its own optional-rate camera pass.
		VkRenderPass compatibleRenderPass = VK_NULL_HANDLE;
		std::optional<CameraRasterRateAttachment> shadingRate;
		std::optional<ScaledCameraBorrowedImages> borrowedImages;
		// Allocate resolved images first when a 4x raster owner or rate producer
		// must consume them before its exact framebuffer can be assembled.
		bool prepareFramebuffer = true;
	};
	// Candidate-only installation, before any commands or accepted publication.
	// No replacement of a framebuffer already borrowed by native work is allowed.
	bool PrepareScaledCameraFramebuffer(ScaledCameraTargets& targets,
		VkRenderPass compatiblePass, std::optional<CameraRasterRateAttachment> rate, std::string& reason);
	// The backend caches this pass for its device generation. A rate pointer
	// requires previously qualified and enabled fragment-rate features.
	VkResult CreateCameraSingleSampleRenderPass(VkDevice device, VkFormat color, VkFormat depth,
		VkRenderPass& renderPass, const CameraRasterRateAttachment* rate = nullptr) noexcept;
	std::shared_ptr<ScaledCameraTargets> PrepareScaledCameraTargets(
		const ScaledCameraCreateInfo& info, std::string& reason);

	// Legacy preparation requires the actual single-sample offscreen pass with typed
	// identity. No VRS attachment, color upscaling or capture is done here.
	std::shared_ptr<ScaledCameraTargets> PrepareScaledCameraTargets(VkPhysicalDevice physicalDevice,
		VkDevice device, VmaAllocator allocator, VkRenderPass renderPass, VkFormat colorFormat,
		VkFormat depthFormat, VkExtent2D internalExtent, std::string& reason);
	void RecordScaledCameraInitialization(VkCommandBuffer command, const ScaledCameraTargets& targets) noexcept;
}
