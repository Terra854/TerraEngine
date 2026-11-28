#include "VulkanPostProcessScaledCamera.h"

namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		bool MakeImage(ScaledCameraTargets& targets, VkPhysicalDevice physicalDevice,
			PostProcessTargetImage& image, VkFormat format, VkImageAspectFlags aspect, VkImageUsageFlags usage)
		{
			VkImageFormatProperties support{};
			if(vkGetPhysicalDeviceImageFormatProperties(physicalDevice, format, VK_IMAGE_TYPE_2D,
				VK_IMAGE_TILING_OPTIMAL, usage, 0, &support) != VK_SUCCESS
				|| (support.sampleCounts & VK_SAMPLE_COUNT_1_BIT) == 0u
				|| targets.extent.width > support.maxExtent.width || targets.extent.height > support.maxExtent.height) return false;
			image.extent = targets.extent;
			image.usage = usage;
			image.format = format;
			VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
			info.imageType = VK_IMAGE_TYPE_2D;
			info.format = format;
			info.extent = {image.extent.width, image.extent.height, 1u};
			info.arrayLayers = info.mipLevels = 1u;
			info.samples = VK_SAMPLE_COUNT_1_BIT;
			info.usage = usage;
			info.tiling = VK_IMAGE_TILING_OPTIMAL;
			info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			VmaAllocationCreateInfo allocation{};
			allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
			if(vmaCreateImage(targets.allocator, &info, &allocation, &image.image, &image.allocation, nullptr) != VK_SUCCESS)
				return false;
			VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
			view.image = image.image;
			view.viewType = VK_IMAGE_VIEW_TYPE_2D;
			view.format = format;
			view.subresourceRange = {aspect, 0u, 1u, 0u, 1u};
			return vkCreateImageView(targets.device, &view, nullptr, &image.view) == VK_SUCCESS;
		}

		VkResult CreateCameraPass(VkDevice device, VkFormat color, VkFormat depth,
			const CameraRasterRateAttachment* rate, VkRenderPass& result)
		{
			std::array<VkAttachmentDescription2, 4> attachments{};
			for(auto& attachment : attachments)
			{
				attachment.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
				attachment.samples = VK_SAMPLE_COUNT_1_BIT;
				attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			}
			attachments[0].format = color;
			attachments[0].initialLayout = attachments[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			attachments[1].format = VK_FORMAT_R32G32B32A32_UINT;
			attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			attachments[1].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			attachments[2].format = depth;
			attachments[2].initialLayout = attachments[2].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			attachments[3].format = VK_FORMAT_R8_UINT;
			attachments[3].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			attachments[3].initialLayout = attachments[3].finalLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
			const std::array colors{
				VkAttachmentReference2{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT},
				VkAttachmentReference2{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT}};
			const VkAttachmentReference2 depthRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, 2,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT};
			const VkAttachmentReference2 rateRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, 3,
				VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR, VK_IMAGE_ASPECT_COLOR_BIT};
			VkFragmentShadingRateAttachmentInfoKHR shading{VK_STRUCTURE_TYPE_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR};
			shading.pFragmentShadingRateAttachment = &rateRef;
			if(rate) shading.shadingRateAttachmentTexelSize = rate->texelSize;
			VkSubpassDescription2 subpass{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
			subpass.pNext = rate ? &shading : nullptr;
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.colorAttachmentCount = static_cast<std::uint32_t>(colors.size());
			subpass.pColorAttachments = colors.data(); subpass.pDepthStencilAttachment = &depthRef;
			// The camera subpass contains graphics work only. Compute sampling
			// and transfer reads synchronize on its external side, including reuse.
			const VkPipelineStageFlags renderStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT
				| VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | (rate ? VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR : 0u);
			const VkAccessFlags renderAccess = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
				| VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
				| (rate ? VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR : 0u);
			const VkPipelineStageFlags externalStages = renderStages | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
				| VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
			const VkAccessFlags externalAccess = renderAccess | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
			const std::array dependencies{
				VkSubpassDependency2{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, nullptr, VK_SUBPASS_EXTERNAL, 0, externalStages, renderStages, externalAccess, renderAccess, 0, 0},
				VkSubpassDependency2{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, nullptr, 0, VK_SUBPASS_EXTERNAL, renderStages, externalStages, renderAccess, externalAccess, 0, 0}};
			VkRenderPassCreateInfo2 pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
			pass.attachmentCount = rate ? 4u : 3u; pass.pAttachments = attachments.data();
			pass.subpassCount = 1; pass.pSubpasses = &subpass;
			pass.dependencyCount = static_cast<std::uint32_t>(dependencies.size()); pass.pDependencies = dependencies.data();
			return vkCreateRenderPass2(device, &pass, nullptr, &result);
		}
	}

	ScaledCameraTargets::~ScaledCameraTargets()
	{
		if(framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
		if(ownsRenderPass && renderPass) vkDestroyRenderPass(device, renderPass, nullptr);
		if(!ownsImages) return;
		for(auto* image : {&color, &identity, &depth})
		{
			if(image->view) vkDestroyImageView(device, image->view, nullptr);
			if(image->image) vmaDestroyImage(allocator, image->image, image->allocation);
		}
	}

	VkResult CreateCameraSingleSampleRenderPass(VkDevice device, VkFormat color, VkFormat depth,
		VkRenderPass& renderPass, const CameraRasterRateAttachment* rate) noexcept
	{
		if(!device || renderPass || (color != VK_FORMAT_R16G16B16A16_SFLOAT && color != VK_FORMAT_R32G32B32A32_SFLOAT)
			|| (depth != VK_FORMAT_D32_SFLOAT && depth != VK_FORMAT_D16_UNORM)
			|| (rate && !QualifiesCameraRasterRateAttachment(*rate, device, rate->rasterExtent, VK_SAMPLE_COUNT_1_BIT)))
			return VK_ERROR_INITIALIZATION_FAILED;
		return CreateCameraPass(device, color, depth, rate, renderPass);
	}

	std::shared_ptr<ScaledCameraTargets> PrepareScaledCameraTargets(VkPhysicalDevice physicalDevice,
		VkDevice device, VmaAllocator allocator, VkRenderPass renderPass, VkFormat colorFormat, VkFormat depthFormat,
		VkExtent2D internalExtent, std::string& reason)
	{
		// Legacy callers retain the supplied pass and their existing layout path.
		ScaledCameraCreateInfo info;
		info.physicalDevice = physicalDevice; info.device = device; info.allocator = allocator;
		info.compatibleRenderPass = renderPass; info.colorFormat = colorFormat; info.depthFormat = depthFormat;
		info.internalExtent = internalExtent;
		if(!renderPass) { reason = "The legacy internal camera requires a compatible render pass."; return {}; }
		return PrepareScaledCameraTargets(info, reason);
	}

	std::shared_ptr<ScaledCameraTargets> PrepareScaledCameraTargets(const ScaledCameraCreateInfo& info, std::string& reason)
	{
		const auto physicalDevice = info.physicalDevice;
		const auto device = info.device; const auto allocator = info.allocator;
		const auto colorFormat = info.colorFormat; const auto depthFormat = info.depthFormat;
		const auto internalExtent = info.internalExtent;
		if(!physicalDevice || !device || !allocator || !internalExtent.width || !internalExtent.height
			|| (colorFormat != VK_FORMAT_R16G16B16A16_SFLOAT && colorFormat != VK_FORMAT_R32G32B32A32_SFLOAT)
			|| (depthFormat != VK_FORMAT_D32_SFLOAT && depthFormat != VK_FORMAT_D16_UNORM))
		{
			reason = "The renderer cannot provide an internal HDR, identity and depth raster surface.";
			return {};
		}
		VkPhysicalDeviceProperties properties{};
		vkGetPhysicalDeviceProperties(physicalDevice, &properties);
		if(internalExtent.width > properties.limits.maxFramebufferWidth || internalExtent.height > properties.limits.maxFramebufferHeight)
		{
			reason = "The internal camera extent exceeds the framebuffer limits.";
			return {};
		}
		auto targets = std::make_shared<ScaledCameraTargets>();
		targets->device = device;
		targets->allocator = allocator;
		targets->extent = internalExtent;
		constexpr auto colorUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		// Four-sample identity resolve copies into this exact single-sample image.
		// The factory queries this complete usage; metadata alone cannot add it.
		constexpr auto identityUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		constexpr auto depthUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
			| VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
		if(info.borrowedImages)
		{
			const auto& images = *info.borrowedImages;
			const auto qualifies = [&](const PostProcessTargetImage& image, VkFormat format, VkImageUsageFlags required) {
				VkImageFormatProperties support{};
				return image.image && image.view && image.format == format && image.extent.width == internalExtent.width
					&& image.extent.height == internalExtent.height && (image.usage & required) == required
					&& vkGetPhysicalDeviceImageFormatProperties(physicalDevice, format, VK_IMAGE_TYPE_2D,
						VK_IMAGE_TILING_OPTIMAL, image.usage, 0, &support) == VK_SUCCESS
					&& (support.sampleCounts & VK_SAMPLE_COUNT_1_BIT) != 0u
					&& internalExtent.width <= support.maxExtent.width && internalExtent.height <= support.maxExtent.height;
			};
			// Native single-sample picking needs no identity transfer destination;
			// the later MSAA factory independently requires it if coverage is used.
			if(!images.owner || images.samples != VK_SAMPLE_COUNT_1_BIT || !qualifies(images.color, colorFormat, colorUsage)
				|| !qualifies(images.identity, VK_FORMAT_R32G32B32A32_UINT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
				|| !qualifies(images.depth, depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)
				|| images.color.image == images.identity.image || images.color.image == images.depth.image
				|| images.identity.image == images.depth.image)
			{ reason = "Borrowed camera attachments lack exact format, extent, usage or lifetime proof."; return {}; }
			targets->ownsImages = false; targets->borrowedImageOwner = images.owner;
			targets->color = images.color; targets->identity = images.identity; targets->depth = images.depth;
			// Existing native images already have real accepted layout state. Never
			// discard or clear them through the new-image initialization recorder.
			targets->initialized = true;
		}
		else if(!MakeImage(*targets, physicalDevice, targets->color, colorFormat, VK_IMAGE_ASPECT_COLOR_BIT, colorUsage)
			|| !MakeImage(*targets, physicalDevice, targets->identity, VK_FORMAT_R32G32B32A32_UINT, VK_IMAGE_ASPECT_COLOR_BIT, identityUsage)
			|| !MakeImage(*targets, physicalDevice, targets->depth, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT, depthUsage))
		{
			reason = "Could not allocate the exact internal raster attachments.";
			return {};
		}
		if(info.prepareFramebuffer && !PrepareScaledCameraFramebuffer(*targets, info.compatibleRenderPass, info.shadingRate, reason)) return {};
		reason.clear();
		return targets;
	}

	bool PrepareScaledCameraFramebuffer(ScaledCameraTargets& targets, VkRenderPass compatiblePass,
		std::optional<CameraRasterRateAttachment> rate, std::string& reason)
	{
		if(!targets.device || targets.framebuffer || !targets.color.view || !targets.identity.view || !targets.depth.view
			|| (rate && !QualifiesCameraRasterRateAttachment(*rate, targets.device, targets.extent, VK_SAMPLE_COUNT_1_BIT)))
		{ reason = "Camera framebuffer requires unrecorded exact single-sample attachments and a matching rate owner."; return false; }
		VkRenderPass pass = compatiblePass;
		if(!pass && CreateCameraSingleSampleRenderPass(targets.device, targets.color.format, targets.depth.format,
			pass, rate ? &*rate : nullptr) != VK_SUCCESS)
		{ reason = "Could not create the exact single-sample camera render pass."; return false; }
		const std::array views{targets.color.view, targets.identity.view, targets.depth.view, rate ? rate->view : VK_NULL_HANDLE};
		VkFramebufferCreateInfo create{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
		create.renderPass = pass;
		create.attachmentCount = rate ? 4u : 3u;
		create.pAttachments = views.data();
		create.width = targets.extent.width;
		create.height = targets.extent.height;
		create.layers = 1u;
		if(vkCreateFramebuffer(targets.device, &create, nullptr, &targets.framebuffer) != VK_SUCCESS)
		{
			if(!compatiblePass) vkDestroyRenderPass(targets.device, pass, nullptr);
			reason = "The internal framebuffer does not match the accepted camera pass.";
			return false;
		}
		targets.renderPass = pass; targets.ownsRenderPass = !compatiblePass;
		targets.shadingRate = std::move(rate);
		reason.clear();
		return true;
	}

	void RecordScaledCameraInitialization(VkCommandBuffer command, const ScaledCameraTargets& targets) noexcept
	{
		if(targets.initialized) return;
		// The normal offscreen pass expects its persistent layouts on entry.
		// Seed depth to far so first-frame cluster building sees valid depth.
		const auto transition = [command](VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to,
			VkAccessFlags sourceAccess, VkAccessFlags destinationAccess, VkPipelineStageFlags sourceStage, VkPipelineStageFlags targetStage) {
			VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			barrier.srcAccessMask = sourceAccess;
			barrier.dstAccessMask = destinationAccess;
			barrier.oldLayout = from;
			barrier.newLayout = to;
			barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image;
			barrier.subresourceRange = {aspect, 0u, 1u, 0u, 1u};
			vkCmdPipelineBarrier(command, sourceStage, targetStage, 0u, 0u, nullptr, 0u, nullptr, 1u, &barrier);
		};
		transition(targets.color.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			0u, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
		transition(targets.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			0u, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
		const VkClearDepthStencilValue farDepth{1.0f, 0u};
		const VkImageSubresourceRange depth{VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, 1u};
		vkCmdClearDepthStencilImage(command, targets.depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &farDepth, 1u, &depth);
		transition(targets.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);
	}
}
