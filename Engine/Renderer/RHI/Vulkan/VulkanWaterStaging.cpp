// Scratch native1x/4x staging. Water reads distinct immutable opaque snapshots;
// only the dedicated LOAD pass writes the retained camera attachments.
#include "VulkanWaterPass.h"
#include "VulkanWaterAuxActivity.h"
#include <array>
#include <stdexcept>
namespace TerraEngine::Renderer::Vulkan
{
	struct WaterStagingResources
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Owner activity{WaterAuxActivity::OwnerKind::Staging};
#endif
		struct OwnedImage
		{
			WaterBorrowedImage image;
			VmaAllocation allocation{};
		};
		VkDevice device{};
		VmaAllocator allocator{};
		WaterRasterTarget borrowed;
		std::array<OwnedImage, 2> opaque;
		VkRenderPass pass{};
		VkFramebuffer framebuffer{};
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		std::shared_ptr<const WaterStagingResources> visibleSource;
		std::shared_ptr<const void> visibleAttachmentsOwner;
#endif
		~WaterStagingResources()
		{
			if (framebuffer)
				vkDestroyFramebuffer(device, framebuffer, nullptr);
			if (pass)
				vkDestroyRenderPass(device, pass, nullptr);
			for (auto& entry : opaque)
			{
				if (entry.image.view)
					vkDestroyImageView(device, entry.image.view, nullptr);
				if (entry.image.image)
					vmaDestroyImage(allocator, entry.image.image, entry.allocation);
			}
		}
	};
	namespace
	{
		void Need(bool ok, const char* reason)
		{
			if (!ok)
				throw std::runtime_error(reason);
		}
		bool SameExtent(const WaterBorrowedImage& a, const WaterBorrowedImage& b) noexcept
		{
			return a.extent.width == b.extent.width && a.extent.height == b.extent.height;
		}
		bool HasUsage(const WaterBorrowedImage& image, VkImageUsageFlags usage) noexcept
		{
			return (image.usage & usage) == usage;
		}
		bool ValidState(WaterImageState state) noexcept
		{
			return state.stages && state.layout != VK_IMAGE_LAYOUT_UNDEFINED;
		}
		const WaterBorrowedImage& OpaqueSource(const WaterRasterTarget& target, std::size_t index)
		{
			if (target.color.samples == VK_SAMPLE_COUNT_4_BIT)
				return index == 0 ? target.resolvedColor : target.resolvedDepth;
			return index == 0 ? target.color : target.depth;
		}
		void CheckImageSupport(VkPhysicalDevice physical, const WaterBorrowedImage& image)
		{
			VkImageFormatProperties support{};
			Need(vkGetPhysicalDeviceImageFormatProperties(physical, image.format, VK_IMAGE_TYPE_2D,
					 VK_IMAGE_TILING_OPTIMAL, image.usage, 0, &support) == VK_SUCCESS &&
					 (support.sampleCounts & image.samples) && support.maxExtent.depth >= 1 &&
					 support.maxMipLevels >= 1 && support.maxArrayLayers >= 1 &&
					 image.extent.width <= support.maxExtent.width &&
					 image.extent.height <= support.maxExtent.height,
				"Water attachment format/usage/sample/extent is unsupported.");
		}
		void CreateFourSampleLoadPass(WaterStagingResources& owner)
		{
			// Keep integer identity at attachment1; Vulkan cannot average it. Color
			// averages into3, depth resolves sample zero into4, identity computes later.
			const auto& target = owner.borrowed;
			const std::array formats{target.color.format, target.identity.format, target.depth.format,
				target.resolvedColor.format, target.resolvedDepth.format};
			const std::array<VkImageLayout, 5> finalLayouts{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
			std::array<VkAttachmentDescription2, 5> attachments{};
			for (std::size_t index = 0; index < attachments.size(); ++index)
			{
				auto& entry = attachments[index];
				entry.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;
				entry.format = formats[index];
				entry.samples = index < 3 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
				entry.loadOp = index < 3 ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				entry.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				entry.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				entry.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				entry.initialLayout = index >= 3
										  ? VK_IMAGE_LAYOUT_UNDEFINED
										  : (index == 2 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
														: VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
				entry.finalLayout = finalLayouts[index];
			}
			const auto reference = [](std::uint32_t index, VkImageLayout layout, VkImageAspectFlags aspect)
			{
				return VkAttachmentReference2{
					VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, nullptr, index, layout, aspect};
			};
			const std::array colors{
				reference(0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT),
				reference(1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT)};
			const std::array resolves{
				reference(3, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT),
				reference(VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED, 0)};
			const auto depth =
				reference(2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
			const auto resolvedDepth =
				reference(4, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
			VkSubpassDescriptionDepthStencilResolve depthResolve{
				VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE};
			depthResolve.depthResolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
			depthResolve.stencilResolveMode = VK_RESOLVE_MODE_NONE;
			depthResolve.pDepthStencilResolveAttachment = &resolvedDepth;
			VkSubpassDescription2 subpass{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
			subpass.pNext = &depthResolve;
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.colorAttachmentCount = 2;
			subpass.pColorAttachments = colors.data();
			subpass.pResolveAttachments = resolves.data();
			subpass.pDepthStencilAttachment = &depth;
			constexpr VkPipelineStageFlags raster = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
													VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
													VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			constexpr VkAccessFlags rasterAccess =
				VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
				VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			const std::array dependencies{
				VkSubpassDependency2{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, nullptr, VK_SUBPASS_EXTERNAL, 0,
					VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, raster,
					VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, rasterAccess, 0, 0},
				VkSubpassDependency2{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, nullptr, 0, VK_SUBPASS_EXTERNAL,
					raster, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, rasterAccess,
					VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | rasterAccess, 0, 0}};
			VkRenderPassCreateInfo2 create{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
			create.attachmentCount = 5;
			create.pAttachments = attachments.data();
			create.subpassCount = 1;
			create.pSubpasses = &subpass;
			create.dependencyCount = 2;
			create.pDependencies = dependencies.data();
			// This pass deliberately has no rate attachment. Water uses its fine
			// pipeline; the opaque pass keeps its separate qualified VRS owner.
			Need(vkCreateRenderPass2(owner.device, &create, nullptr, &owner.pass) == VK_SUCCESS,
				"Water four-sample LOAD/resolve pass creation failed.");
			const std::array views{target.color.view, target.identity.view, target.depth.view,
				target.resolvedColor.view, target.resolvedDepth.view};
			VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
			framebuffer.renderPass = owner.pass;
			framebuffer.attachmentCount = 5;
			framebuffer.pAttachments = views.data();
			framebuffer.width = target.color.extent.width;
			framebuffer.height = target.color.extent.height;
			framebuffer.layers = 1;
			Need(vkCreateFramebuffer(owner.device, &framebuffer, nullptr, &owner.framebuffer) == VK_SUCCESS,
				"Water four-sample matching framebuffer creation failed.");
		}
		void Barrier(VkCommandBuffer command, VkImage image, VkImageAspectFlags aspect,
			WaterImageState before, WaterImageState after)
		{
			VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			barrier.srcAccessMask = before.access;
			barrier.dstAccessMask = after.access;
			barrier.oldLayout = before.layout;
			barrier.newLayout = after.layout;
			barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image;
			barrier.subresourceRange = {aspect, 0, 1, 0, 1};
			vkCmdPipelineBarrier(
				command, before.stages, after.stages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		}
		void CreateSnapshot(VkPhysicalDevice physical, WaterStagingResources& owner, std::size_t index,
			const WaterBorrowedImage& source)
		{
			auto& destination = owner.opaque[index];
			destination.image = source;
			destination.image.image = {};
			destination.image.view = {};
			destination.image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
			destination.image.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			VkImageFormatProperties support{};
			Need(vkGetPhysicalDeviceImageFormatProperties(physical, source.format, VK_IMAGE_TYPE_2D,
					 VK_IMAGE_TILING_OPTIMAL, destination.image.usage, 0, &support) == VK_SUCCESS &&
					 (support.sampleCounts & VK_SAMPLE_COUNT_1_BIT) &&
					 source.extent.width <= support.maxExtent.width &&
					 source.extent.height <= support.maxExtent.height,
				"Water opaque snapshot format/usage is unsupported.");
			VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
			image.imageType = VK_IMAGE_TYPE_2D;
			image.format = source.format;
			image.extent = {source.extent.width, source.extent.height, 1};
			image.mipLevels = image.arrayLayers = 1;
			image.samples = VK_SAMPLE_COUNT_1_BIT;
			image.tiling = VK_IMAGE_TILING_OPTIMAL;
			image.usage = destination.image.usage;
			image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			VmaAllocationCreateInfo allocation{};
			allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
			Need(vmaCreateImage(owner.allocator, &image, &allocation, &destination.image.image,
					 &destination.allocation, nullptr) == VK_SUCCESS,
				"Water opaque snapshot allocation failed.");
			VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
			view.image = destination.image.image;
			view.viewType = VK_IMAGE_VIEW_TYPE_2D;
			view.format = source.format;
			view.subresourceRange = {static_cast<VkImageAspectFlags>(
										 index == 1 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT),
				0, 1, 0, 1};
			Need(vkCreateImageView(owner.device, &view, nullptr, &destination.image.view) == VK_SUCCESS,
				"Water opaque snapshot view creation failed.");
		}
	} // namespace
	std::shared_ptr<WaterStagingResources> PrepareWaterStaging(VkPhysicalDevice physical, VkDevice device,
		VmaAllocator allocator, const WaterRasterTarget& borrowed, std::string& reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Prepare(WaterAuxActivity::PrepareKind::Staging);
#endif
		try
		{
			Need(physical && device && allocator && borrowed.rendererGeneration &&
					 borrowed.backendGeneration && borrowed.viewId && borrowed.targetGeneration,
				"Water staging target lifetime is absent.");
			const auto& color = borrowed.color;
			const auto& identity = borrowed.identity;
			const auto& depth = borrowed.depth;
			const bool four = color.samples == VK_SAMPLE_COUNT_4_BIT;
			Need((color.samples == VK_SAMPLE_COUNT_1_BIT || four) && identity.samples == color.samples &&
					 depth.samples == color.samples,
				"Water staging requires matching native one- or four-sample attachments.");
			Need(color.image && color.view && identity.image && identity.view && depth.image && depth.view &&
					 color.extent.width && color.extent.height &&
					 color.extent.width == identity.extent.width &&
					 color.extent.height == identity.extent.height &&
					 color.extent.width == depth.extent.width && color.extent.height == depth.extent.height,
				"Water staging attachments are incomplete or resized.");
			Need(HasUsage(color, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
					 HasUsage(identity, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
					 HasUsage(depth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT),
				"Water staging attachments cannot be loaded for surface writes.");
			Need((color.format == VK_FORMAT_R16G16B16A16_SFLOAT ||
					 color.format == VK_FORMAT_R32G32B32A32_SFLOAT) &&
					 identity.format == VK_FORMAT_R32G32B32A32_UINT &&
					 (depth.format == VK_FORMAT_D32_SFLOAT || depth.format == VK_FORMAT_D16_UNORM),
				"Water staging attachment formats differ from native HDR/identity/depth.");
			const auto& sourceColor = OpaqueSource(borrowed, 0);
			const auto& sourceDepth = OpaqueSource(borrowed, 1);
			Need(sourceColor.image && sourceColor.view && sourceDepth.image && sourceDepth.view &&
					 sourceColor.samples == VK_SAMPLE_COUNT_1_BIT &&
					 sourceDepth.samples == VK_SAMPLE_COUNT_1_BIT && SameExtent(color, sourceColor) &&
					 SameExtent(color, sourceDepth) && sourceColor.format == color.format &&
					 sourceDepth.format == depth.format &&
					 HasUsage(sourceColor, VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
					 HasUsage(sourceDepth, VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
				"Water opaque snapshot sources must be exact matching single-sample color/depth images.");
			if (four)
			{
				Need(borrowed.owner && borrowed.waterStaging,
					"Water four-sample attachment owner did not qualify opaque color STORE retention.");
				Need(HasUsage(sourceColor, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
						 HasUsage(sourceDepth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT),
					"Water final resolve destinations lack attachment usage.");
				VkPhysicalDeviceDepthStencilResolveProperties resolve{
					VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
				VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
				properties.pNext = &resolve;
				vkGetPhysicalDeviceProperties2(physical, &properties);
				Need((resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) != 0,
					"Water four-sample depth resolve does not support sample zero.");
				const std::array images{&color, &identity, &depth, &sourceColor, &sourceDepth};
				for (std::size_t i = 0; i < images.size(); ++i)
				{
					CheckImageSupport(physical, *images[i]);
					for (std::size_t j = 0; j < i; ++j)
						Need(images[i]->image != images[j]->image,
							"Water raster and resolve attachments must be distinct.");
				}
			}
			auto result = std::make_shared<WaterStagingResources>();
			result->device = device;
			result->allocator = allocator;
			result->borrowed = borrowed;
			CreateSnapshot(physical, *result, 0, sourceColor);
			CreateSnapshot(physical, *result, 1, sourceDepth);
			if (four)
			{
				CreateFourSampleLoadPass(*result);
				reason.clear();
				return result;
			}
			std::array<VkAttachmentDescription, 3> attachments{};
			for (std::size_t i = 0; i < attachments.size(); ++i)
			{
				auto& entry = attachments[i];
				entry.format = i == 0 ? color.format : (i == 1 ? identity.format : depth.format);
				entry.samples = VK_SAMPLE_COUNT_1_BIT;
				entry.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
				entry.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				entry.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
				entry.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
				entry.initialLayout = i == 2 ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
											 : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				entry.finalLayout = i == 0 ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : entry.initialLayout;
			}
			const std::array<VkAttachmentReference, 2> colors{{{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
				{1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}}};
			const VkAttachmentReference depthRef{2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
			VkSubpassDescription subpass{};
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.colorAttachmentCount = 2;
			subpass.pColorAttachments = colors.data();
			subpass.pDepthStencilAttachment = &depthRef;
			constexpr auto rasterStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
										  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
										  VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			constexpr auto rasterAccess =
				VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
				VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			const std::array<VkSubpassDependency, 2> dependencies{
				{{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, rasterStages,
					 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
						 rasterAccess,
					 rasterAccess, 0},
					{0, VK_SUBPASS_EXTERNAL, rasterStages, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, rasterAccess,
						VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | rasterAccess, 0}}};
			VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
			pass.attachmentCount = 3;
			pass.pAttachments = attachments.data();
			pass.subpassCount = 1;
			pass.pSubpasses = &subpass;
			pass.dependencyCount = 2;
			pass.pDependencies = dependencies.data();
			Need(vkCreateRenderPass(device, &pass, nullptr, &result->pass) == VK_SUCCESS,
				"Water dedicated LOAD render pass creation failed.");
			const std::array views{color.view, identity.view, depth.view};
			VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
			framebuffer.renderPass = result->pass;
			framebuffer.attachmentCount = 3;
			framebuffer.pAttachments = views.data();
			framebuffer.width = color.extent.width;
			framebuffer.height = color.extent.height;
			framebuffer.layers = 1;
			Need(vkCreateFramebuffer(device, &framebuffer, nullptr, &result->framebuffer) == VK_SUCCESS,
				"Water dedicated matching framebuffer creation failed.");
			reason.clear();
			return result;
		}
		catch (const std::exception& error)
		{
			reason = error.what();
			return {};
		}
	}

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	std::shared_ptr<WaterStagingResources> PrepareWaterVisibleStaging(VkPhysicalDevice physical,VkDevice device,VmaAllocator allocator,
		std::shared_ptr<const WaterStagingResources> original,const std::array<WaterBorrowedImage,3>&extra,
		std::shared_ptr<const void> attachmentOwner,std::string&reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Prepare(WaterAuxActivity::PrepareKind::VisibleStaging);
#endif
		try
		{
			Need(physical&&device&&allocator&&original&&attachmentOwner&&original->device==device&&original->allocator==allocator
				&&!original->visibleAttachmentsOwner,"Witness requires the exact original normal Water staging owner.");
			const auto&target=original->borrowed;const bool four=target.color.samples==VK_SAMPLE_COUNT_4_BIT;
			const std::array formats{VK_FORMAT_R32G32B32A32_SFLOAT,VK_FORMAT_R32G32B32A32_SFLOAT,VK_FORMAT_R32G32B32A32_UINT};
			for(std::size_t i=0;i<3;++i){Need(extra[i].image&&extra[i].view&&extra[i].format==formats[i]&&extra[i].samples==target.color.samples
				&&SameExtent(extra[i],target.color)&&HasUsage(extra[i],VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT),"Witness MRT facts differ from original raster.");
				CheckImageSupport(physical,extra[i]);for(std::size_t j=0;j<i;++j)Need(extra[i].image!=extra[j].image,"Witness MRTs alias.");
				for(auto old:{target.color.image,target.identity.image,target.depth.image,target.resolvedColor.image,target.resolvedDepth.image})Need(extra[i].image!=old,"Witness MRT aliases a native source.");}
			auto result=std::make_shared<WaterStagingResources>();result->device=device;result->allocator=allocator;result->borrowed=target;
			result->visibleSource=std::move(original);result->visibleAttachmentsOwner=std::move(attachmentOwner);
			// There are no duplicate opaque snapshots. The recorder uses the exact
			// old opaque inputs already copied before creating this sparse variant.
			std::vector<VkAttachmentDescription2> a(four?8:6);std::vector<VkImageView>views;
			const std::array native{target.color,target.identity,target.depth,target.resolvedColor,target.resolvedDepth};
			const auto oldCount=four?5u:3u;for(std::uint32_t i=0;i<oldCount;++i)views.push_back(native[i].view);for(const auto&e:extra)views.push_back(e.view);
			for(std::uint32_t i=0;i<a.size();++i){auto&v=a[i];v.sType=VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2;const bool added=i>=oldCount;
				v.format=added?extra[i-oldCount].format:native[i].format;v.samples=added?target.color.samples:native[i].samples;
				v.loadOp=(four&&i>=3&&i<5)?VK_ATTACHMENT_LOAD_OP_DONT_CARE:VK_ATTACHMENT_LOAD_OP_LOAD;v.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
				v.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;v.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
				v.initialLayout=(four&&i>=3&&i<5)?VK_IMAGE_LAYOUT_UNDEFINED:(i==2?VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
				v.finalLayout=added?VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:(i==0?(four?VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL):
					(i==1?(four?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL):(i==2?(four?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL):
					(i==3?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL))));}
			const auto ref=[](std::uint32_t i,VkImageLayout l,VkImageAspectFlags aspect){return VkAttachmentReference2{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2,nullptr,i,l,aspect};};
			const std::array colors{ref(0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_COLOR_BIT),ref(1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_COLOR_BIT),
				ref(oldCount,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_COLOR_BIT),ref(oldCount+1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_COLOR_BIT),ref(oldCount+2,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_COLOR_BIT)};
			const auto unused=ref(VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_UNDEFINED,0);const std::array resolves{ref(3,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_COLOR_BIT),unused,unused,unused,unused};
			const auto depth=ref(2,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_DEPTH_BIT),resolved=ref(4,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,VK_IMAGE_ASPECT_DEPTH_BIT);
			VkSubpassDescriptionDepthStencilResolve dr{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE};dr.depthResolveMode=VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;dr.pDepthStencilResolveAttachment=&resolved;
			VkSubpassDescription2 sub{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};sub.pNext=four?&dr:nullptr;sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;sub.colorAttachmentCount=5;sub.pColorAttachments=colors.data();sub.pResolveAttachments=four?resolves.data():nullptr;sub.pDepthStencilAttachment=&depth;
			constexpr auto stages=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			constexpr auto access=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			const std::array deps{VkSubpassDependency2{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2,nullptr,VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,stages,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,access,0,0},
				VkSubpassDependency2{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2,nullptr,0,VK_SUBPASS_EXTERNAL,stages,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,access,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,0,0}};
			VkRenderPassCreateInfo2 rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};rp.attachmentCount=std::uint32_t(a.size());rp.pAttachments=a.data();rp.subpassCount=1;rp.pSubpasses=&sub;rp.dependencyCount=2;rp.pDependencies=deps.data();
			Need(vkCreateRenderPass2(device,&rp,nullptr,&result->pass)==VK_SUCCESS,"Witness matching original-pass renderpass failed.");
			VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=result->pass;fb.attachmentCount=std::uint32_t(views.size());fb.pAttachments=views.data();fb.width=target.color.extent.width;fb.height=target.color.extent.height;fb.layers=1;
			Need(vkCreateFramebuffer(device,&fb,nullptr,&result->framebuffer)==VK_SUCCESS,"Witness original-pass framebuffer failed.");reason.clear();return result;
		}catch(const std::exception&e){reason=e.what();return {};}
	}
#endif
	WaterRasterTarget ReadWaterRasterTarget(std::shared_ptr<const WaterStagingResources> stage)
	{
		if (!stage)
			return {};
		auto result = stage->borrowed;
		result.renderPass = stage->pass;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		result.visibleDepthNormalAttachments=bool(stage->visibleAttachmentsOwner);
#endif
		result.owner = std::move(stage);
		return result;
	}
	bool RecordWaterOpaqueInputs(VkCommandBuffer command, std::shared_ptr<const WaterStagingResources> stage,
		const WaterFrameToken& token, WaterImageState color, WaterImageState identity, WaterImageState depth,
		WaterOpaqueInputs& output, const WaterResolvedOpaqueState* resolved) noexcept
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Record(WaterAuxActivity::RecordKind::OpaqueInputs);
#endif
		output = {};
		if (!command || !stage || !token.frameId ||
			token.rendererGeneration != stage->borrowed.rendererGeneration ||
			token.backendGeneration != stage->borrowed.backendGeneration ||
			token.viewId != stage->borrowed.viewId ||
			token.targetGeneration != stage->borrowed.targetGeneration || !color.stages || !identity.stages ||
			!depth.stages || color.layout == VK_IMAGE_LAYOUT_UNDEFINED ||
			identity.layout == VK_IMAGE_LAYOUT_UNDEFINED || depth.layout == VK_IMAGE_LAYOUT_UNDEFINED)
			return false;
		const bool four = stage->borrowed.color.samples == VK_SAMPLE_COUNT_4_BIT;
		if (four && (!resolved || resolved->token != token || resolved->recordedCommand != command ||
						!resolved->opaqueDepthConsumersRecorded || !ValidState(resolved->color) ||
						!ValidState(resolved->depth)))
			return false;
		const auto copy = [&](std::size_t index, WaterImageState sourceState)
		{
			const auto& source = OpaqueSource(stage->borrowed, index);
			const auto& destination = stage->opaque[index].image;
			const VkImageAspectFlags aspect =
				index == 0 ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
			Barrier(command, source.image, aspect, sourceState,
				{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_ACCESS_TRANSFER_READ_BIT});
			// Fully overwrite the snapshot. ALL_COMMANDS also orders prior shader
			// readers before reuse, without trusting a discarded CPU layout update.
			Barrier(command, destination.image, aspect,
				{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0},
				{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_ACCESS_TRANSFER_WRITE_BIT});
			VkImageCopy region{};
			region.srcSubresource = {aspect, 0, 0, 1};
			region.dstSubresource = region.srcSubresource;
			region.extent = {source.extent.width, source.extent.height, 1};
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::ImageCopy();
#endif
			vkCmdCopyImage(command, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination.image,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
			Barrier(command, destination.image, aspect,
				{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_ACCESS_TRANSFER_WRITE_BIT},
				{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
					VK_ACCESS_SHADER_READ_BIT});
			const WaterImageState raster =
				index == 0 ? WaterImageState{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
								 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT}
						   : WaterImageState{VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
								 VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
									 VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
								 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
									 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
			// At 4x, the copied source is a separate resolve destination. Restore its
			// known state; Water will discard/overwrite it only after its snapshot is
			// immutable. At 1x, the source itself becomes the loaded raster target.
			Barrier(command, source.image, aspect,
				{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_ACCESS_TRANSFER_READ_BIT},
				four ? sourceState : raster);
		};
		copy(0, four ? resolved->color : color);
		copy(1, four ? resolved->depth : depth);
		if (four)
		{
			Barrier(command, stage->borrowed.color.image, VK_IMAGE_ASPECT_COLOR_BIT, color,
				{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
					VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT});
			Barrier(command, stage->borrowed.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, depth,
				{VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
					VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
					VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
						VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT});
		}
		Barrier(command, stage->borrowed.identity.image, VK_IMAGE_ASPECT_COLOR_BIT, identity,
			{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT});
		output.color = stage->opaque[0].image;
		output.depth = stage->opaque[1].image;
		output.color.producedFrameId = output.depth.producedFrameId = token.frameId;
		output.color.producedViewId = output.depth.producedViewId = token.viewId;
		output.owner = std::move(stage);
		output.recordedCommand = command;
		output.token = token;
		return true;
	}
	bool BeginWaterSurfacePass(VkCommandBuffer command, const WaterStagingResources& stage) noexcept
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Record(WaterAuxActivity::RecordKind::SurfaceBegin);
#endif
		if (!command || !stage.pass || !stage.framebuffer)
			return false;
		VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
		begin.renderPass = stage.pass;
		begin.framebuffer = stage.framebuffer;
		begin.renderArea.extent = stage.borrowed.color.extent;
		vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
		return true;
	}
	void EndWaterSurfacePass(VkCommandBuffer command) noexcept
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Record(WaterAuxActivity::RecordKind::SurfaceEnd);
#endif
		vkCmdEndRenderPass(command);
	}
} // namespace TerraEngine::Renderer::Vulkan
