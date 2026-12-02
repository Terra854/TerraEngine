#include "WaterVisibleDepthNormalWitness.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>
namespace TerraEngine::TestSupport::WaterVisible
{
	namespace
	{
		void Require(bool v, const char *message)
		{
			if (!v)
				throw std::runtime_error(message);
		}

		bool SameExtent(VkExtent2D a, VkExtent2D b) noexcept
		{
			return a.width == b.width && a.height == b.height;
		}
		// Validate instruction bounds and the sole main compute entry/local size before Vulkan admission.
		bool Compute(std::span<const std::uint32_t> w) noexcept
		{
			if (w.size() < 5 || w.size() > 262144 || w[0] != 0x07230203u)
				return false;
			std::uint32_t entry = 0;
			bool local = false;
			for (std::size_t i = 5; i < w.size();)
			{
				auto n = w[i] >> 16, op = w[i] & 65535u;
				if (!n || n > w.size() - i)
					return false;
				if (op == 15 && n >= 5 && w[i + 1] == 5 && w[i + 3] == 0x6e69616du && w[i + 4] == 0)
				{
					if (entry)
						return false;
					entry = w[i + 2];
				}
				if (op == 16 && n == 6 && w[i + 1] == entry && w[i + 2] == 17 && w[i + 3] == 1 && w[i + 4] == 1 &&
					w[i + 5] == 1)
					local = true;
				i += n;
			}
			return entry && local;
		}
		VkImageMemoryBarrier Barrier(VkImage image, VkImageAspectFlags aspect, ImageState before, ImageState after)
		{
			VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			b.image = image;
			b.oldLayout = before.layout;
			b.newLayout = after.layout;
			b.srcAccessMask = before.access;
			b.dstAccessMask = after.access;
			b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			b.subresourceRange = {aspect, 0, 1, 0, 1};
			return b;
		}
		void Transition(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, ImageState before,
						ImageState after)
		{
			auto b = Barrier(image, aspect, before, after);
			vkCmdPipelineBarrier(cmd, before.stages, after.stages, 0, 0, nullptr, 0, nullptr, 1, &b);
		}
		constexpr ImageState color{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
		constexpr ImageState sample{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
									VK_ACCESS_SHADER_READ_BIT};
	} // namespace
	struct Owner
	{
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		Renderer::Vulkan::WaterRasterTarget target;
		std::shared_ptr<const Renderer::Vulkan::WaterSurfaceUpload> upload;
		std::array<Image, 3> images{};
		std::array<VmaAllocation, 3> allocations{};
		Image copiedIdentity{};VmaAllocation copiedIdentityAllocation{};
		std::vector<Pixel> pixels;
		Controls controls{};
		VkBuffer pixelBuffer = VK_NULL_HANDLE, output = VK_NULL_HANDLE, staging = VK_NULL_HANDLE;
		VmaAllocation pixelMemory = VK_NULL_HANDLE, outputMemory = VK_NULL_HANDLE, stagingMemory = VK_NULL_HANDLE;
		VkDescriptorSetLayout descriptorsLayout = VK_NULL_HANDLE;
		VkDescriptorPool pool = VK_NULL_HANDLE;
		VkDescriptorSet descriptors = VK_NULL_HANDLE;
		VkPipelineLayout layout = VK_NULL_HANDLE;
		VkPipeline pipeline = VK_NULL_HANDLE;
		VkCommandBuffer command = VK_NULL_HANDLE;
		bool ended = false, discarded = false, settled = false;
		std::optional<Submission> accepted;
		std::shared_ptr<const Observation> result;
		std::mutex mutex;
		~Owner()
		{
			// The native command ledger normally retains this owner through completion.
			// Early release waits only the real newly-armed covering fence, never device-idle.
			if (accepted && !settled)
			{
				auto r = vkWaitForFences(device, 1, &accepted->fence, VK_TRUE, UINT64_MAX);
				if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST)
					std::terminate();
			}
			if (pipeline)
				vkDestroyPipeline(device, pipeline, nullptr);
			if (layout)
				vkDestroyPipelineLayout(device, layout, nullptr);
			if (pool)
				vkDestroyDescriptorPool(device, pool, nullptr);
			if (descriptorsLayout)
				vkDestroyDescriptorSetLayout(device, descriptorsLayout, nullptr);
			if (pixelBuffer)
				vmaDestroyBuffer(allocator, pixelBuffer, pixelMemory);
			if (output)
				vmaDestroyBuffer(allocator, output, outputMemory);
			if (staging)
				vmaDestroyBuffer(allocator, staging, stagingMemory);
			if(copiedIdentity.view)vkDestroyImageView(device,copiedIdentity.view,nullptr);
			if(copiedIdentity.image)vmaDestroyImage(allocator,copiedIdentity.image,copiedIdentityAllocation);
			for (std::size_t i = 0; i < 3; ++i)
			{
				if (images[i].view)
					vkDestroyImageView(device, images[i].view, nullptr);
				if (images[i].image)
					vmaDestroyImage(allocator, images[i].image, allocations[i]);
			}
		}
	};
	std::array<Image, 3> ReadAttachments(const Owner &o) noexcept
	{
		return o.images;
	}
	std::shared_ptr<Owner> Prepare(const Request &r, std::string &reason)
	{
		VkShaderModule shader = VK_NULL_HANDLE;
		try
		{
			Require(r.physical && r.device && r.allocator && r.target.owner && r.upload,
					"Missing real Vulkan/image/upload owner.");
			const auto &t = r.target;
			const auto &u = *r.upload;
			const auto &e = t.depth.extent;
			auto samples = t.depth.samples;
			Require(CompleteToken(u.token) && u.publication.current &&
						u.identityMode == Renderer::Vulkan::WaterIdentityMode::RequireTypedWater,
					"Exact published typed Water upload required.");
			Require(u.publication.current->publicationRevision == u.token.publicationRevision &&
						u.publication.current->time.epoch == u.token.waterEpoch &&
						u.publication.current->time.tick == u.token.waterTick,
					"Water frame differs from retained publication/time.");
			Require(u.bodies.size() == u.preparedBodyRows.size() && u.bodies.size() == u.renderedRows.size() &&
						!u.bodies.empty(),
					"Missing exact compact retained body rows.");
			for (std::size_t i = 0; i < u.bodies.size(); ++i)
			{
				const auto &body = u.preparedBodyRows[i];
				Require(body && u.renderedRows[i].body == body &&
							std::find(u.publication.current->bodies.begin(), u.publication.current->bodies.end(),
									  body) != u.publication.current->bodies.end(),
						"Compact row is not retained by this exact publication.");
				const auto &key = u.bodies[i].nativeIdentity;
				Require((key[1] & 0x80000000u) && (key[1] & 0x7fffffffu) && key[3] == 0x57415452u,
						"Every observed compact row requires authentic typed identity.");
				for (std::size_t j = 0; j < i; ++j)
					Require(key[1] != u.bodies[j].nativeIdentity[1], "Typed body key is ambiguous.");
			}
			Require(u.view.extents[0] == e.width && u.view.extents[1] == e.height &&
						u.view.recordingTokens[0] == std::uint32_t(u.token.frameId) &&
						u.view.recordingTokens[1] == std::uint32_t(u.token.frameId >> 32),
					"Actual GPU view extent/frame does not match native token.");
			Require(t.rendererGeneration == u.token.rendererGeneration &&
						t.backendGeneration == u.token.backendGeneration && t.viewId == u.token.viewId &&
						t.targetGeneration == u.token.targetGeneration,
					"Target lifetime differs from actual Water frame.");
			Require(e.width && e.height && e.width <= 16384 && e.height <= 16384 &&
						(samples == VK_SAMPLE_COUNT_1_BIT || samples == VK_SAMPLE_COUNT_4_BIT) &&
						SameExtent(e, t.identity.extent) && t.identity.samples == samples,
					"Only exact 1x/4x original raster sources qualify.");
			Require(samples != VK_SAMPLE_COUNT_4_BIT || r.sampleRateShadingEnabled,
					"Actual enabled sampleRateShading is required for per-sample witness.");
			Require(t.depth.image && t.depth.view && t.identity.image && t.identity.view &&
						t.depth.image != t.identity.image && t.depth.format == VK_FORMAT_D32_SFLOAT &&
						t.identity.format == VK_FORMAT_R32G32B32A32_UINT,
					"Expected distinct original D32 depth and typed uint4 identity.");
			const bool identityCopy=(t.identity.usage&VK_IMAGE_USAGE_SAMPLED_BIT)==0;
			Require((t.depth.usage & VK_IMAGE_USAGE_SAMPLED_BIT) &&
				(!identityCopy||(samples==VK_SAMPLE_COUNT_1_BIT&&(t.identity.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT))),
				"Original D32 must be sampled; unsampled native identity needs exact1x transfer source usage.");
			Require(!r.pixels.empty() && r.pixels.size() <= kMaximumPixels && Compute(r.collectorWords),
					"Expected 1..64 pixels and checked compute main/local-size1.");
			for (std::size_t i = 0; i < r.pixels.size(); ++i)
			{
				Require(r.pixels[i].x < e.width && r.pixels[i].y < e.height, "Probe outside original raster.");
				for (std::size_t j = 0; j < i; ++j)
					Require(r.pixels[i] != r.pixels[j], "Duplicate probe pixel.");
			}
			const std::uint64_t bytes = std::uint64_t(e.width) * e.height * (48 * std::uint32_t(samples)+(identityCopy?16u:0u));
			Require(r.byteBudget && r.byteBudget <= kMaximumBytes && bytes <= r.byteBudget,
					"Original-sample MRT budget exceeded; never downscale the witness.");
			VkPhysicalDeviceProperties properties{};
			vkGetPhysicalDeviceProperties(r.physical, &properties);
			Require(properties.limits.maxColorAttachments >= 5 && properties.limits.maxFragmentOutputAttachments >= 5 &&
						properties.limits.maxPerStageDescriptorStorageBuffers >= 5 &&
						properties.limits.maxFragmentCombinedOutputResources >= 10 &&
						properties.limits.maxPerStageDescriptorSampledImages >= 5 &&
						properties.limits.maxPushConstantsSize >= sizeof(Controls),
					"Original five-output material/collector exceeds device limits.");
			auto o = std::make_shared<Owner>();
			o->device = r.device;
			o->allocator = r.allocator;
			o->target = t;
			o->upload = r.upload;
			o->pixels.assign(r.pixels.begin(), r.pixels.end());
			o->controls = {{e.width, e.height},
						   std::uint32_t(r.pixels.size()),
						   std::uint32_t(samples),
						   {std::uint32_t(u.token.frameId), std::uint32_t(u.token.frameId >> 32)},
						   1e-6f,
						   0};
			const std::array formats{VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT,
									 VK_FORMAT_R32G32B32A32_UINT};
			for (std::size_t i = 0; i < 3; ++i)
			{
				auto &im = o->images[i];
				im.format = formats[i];
				im.extent = e;
				im.samples = samples;
				im.usage =
					VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
				VkImageFormatProperties f{};
				Require(
					vkGetPhysicalDeviceImageFormatProperties(r.physical, im.format, VK_IMAGE_TYPE_2D,
															 VK_IMAGE_TILING_OPTIMAL, im.usage, 0, &f) == VK_SUCCESS &&
						(f.sampleCounts & samples) && e.width <= f.maxExtent.width && e.height <= f.maxExtent.height,
					"Original witness MRT format/usage/sample tuple unavailable.");
				VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
				ci.imageType = VK_IMAGE_TYPE_2D;
				ci.format = im.format;
				ci.extent = {e.width, e.height, 1};
				ci.mipLevels = ci.arrayLayers = 1;
				ci.samples = samples;
				ci.tiling = VK_IMAGE_TILING_OPTIMAL;
				ci.usage = im.usage;
				ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				VmaAllocationCreateInfo allocation{};
				allocation.usage = VMA_MEMORY_USAGE_GPU_ONLY;
				Require(vmaCreateImage(r.allocator, &ci, &allocation, &im.image, &o->allocations[i], nullptr) ==
							VK_SUCCESS,
						"Witness MRT allocation failed.");
				VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
				vi.image = im.image;
				vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
				vi.format = im.format;
				vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
				Require(vkCreateImageView(r.device, &vi, nullptr, &im.view) == VK_SUCCESS, "Witness MRT view failed.");
			}
			if(identityCopy)
			{
				// Ordinary native identities deliberately lack SAMPLED usage. Copy the
				// real final attachment exactly; do not change production target usage.
				auto& image=o->copiedIdentity;image.format=t.identity.format;image.extent=e;
				image.samples=VK_SAMPLE_COUNT_1_BIT;image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
				VkImageFormatProperties support{};
				Require(vkGetPhysicalDeviceImageFormatProperties(r.physical,image.format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,image.usage,0,&support)==VK_SUCCESS&&(support.sampleCounts&VK_SAMPLE_COUNT_1_BIT)&&e.width<=support.maxExtent.width&&e.height<=support.maxExtent.height,"Native identity copy tuple unsupported.");
				VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.imageType=VK_IMAGE_TYPE_2D;ci.format=image.format;ci.extent={e.width,e.height,1};ci.mipLevels=ci.arrayLayers=1;ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=image.usage;ci.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
				VmaAllocationCreateInfo allocation{};allocation.usage=VMA_MEMORY_USAGE_GPU_ONLY;
				Require(vmaCreateImage(r.allocator,&ci,&allocation,&image.image,&o->copiedIdentityAllocation,nullptr)==VK_SUCCESS,"Native identity copy allocation failed.");
				VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=image.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=image.format;vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
				Require(vkCreateImageView(r.device,&vi,nullptr,&image.view)==VK_SUCCESS,"Native identity copy view failed.");
			}
			auto buffer =
				[&](VkDeviceSize bytes, VkBufferUsageFlags usage, VmaMemoryUsage memory, VkBuffer &b, VmaAllocation &m)
			{
				VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
				ci.size = bytes;
				ci.usage = usage;
				ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				VmaAllocationCreateInfo a{};
				a.usage = memory;
				Require(vmaCreateBuffer(r.allocator, &ci, &a, &b, &m, nullptr) == VK_SUCCESS,
						"Witness buffer allocation failed.");
			};
			buffer(r.pixels.size() * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU,
				   o->pixelBuffer, o->pixelMemory);
			const auto rowBytes = r.pixels.size() * std::uint32_t(samples) * sizeof(Record);
			buffer(rowBytes,
				   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
					   VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				   VMA_MEMORY_USAGE_GPU_ONLY, o->output, o->outputMemory);
			buffer(rowBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_GPU_TO_CPU, o->staging,
				   o->stagingMemory);
			void *mapped = nullptr;
			Require(vmaMapMemory(r.allocator, o->pixelMemory, &mapped) == VK_SUCCESS, "Witness pixel map failed.");
			for (std::size_t i = 0; i < r.pixels.size(); ++i)
			{
				std::array<std::uint32_t, 4> p{r.pixels[i].x, r.pixels[i].y, 0, 0};
				std::memcpy(static_cast<std::byte *>(mapped) + i * 16, p.data(), 16);
			}
			auto flushed = vmaFlushAllocation(r.allocator, o->pixelMemory, 0, VK_WHOLE_SIZE);
			vmaUnmapMemory(r.allocator, o->pixelMemory);
			Require(flushed == VK_SUCCESS, "Witness pixel flush failed.");
			std::array<VkDescriptorSetLayoutBinding, 7> bindings{};
			for (std::uint32_t i = 0; i < 7; ++i)
				bindings[i] = {i, i < 5 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
							   VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
			VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
			dl.bindingCount = 7;
			dl.pBindings = bindings.data();
			Require(vkCreateDescriptorSetLayout(r.device, &dl, nullptr, &o->descriptorsLayout) == VK_SUCCESS,
					"Collector descriptor layout failed.");
			const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 5},
								   VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}};
			VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
			pool.maxSets = 1;
			pool.poolSizeCount = 2;
			pool.pPoolSizes = sizes.data();
			Require(vkCreateDescriptorPool(r.device, &pool, nullptr, &o->pool) == VK_SUCCESS, "Collector pool failed.");
			VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			da.descriptorPool = o->pool;
			da.descriptorSetCount = 1;
			da.pSetLayouts = &o->descriptorsLayout;
			Require(vkAllocateDescriptorSets(r.device, &da, &o->descriptors) == VK_SUCCESS,
					"Collector descriptors failed.");
			std::array<VkDescriptorImageInfo, 5> infos{};
			for (std::size_t i = 0; i < 3; ++i)
				infos[i] = {VK_NULL_HANDLE, o->images[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			infos[3] = {VK_NULL_HANDLE, t.depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
			infos[4] = {VK_NULL_HANDLE, o->copiedIdentity.image?o->copiedIdentity.view:t.identity.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			const std::array buffers{VkDescriptorBufferInfo{o->pixelBuffer, 0, VK_WHOLE_SIZE},
									 VkDescriptorBufferInfo{o->output, 0, VK_WHOLE_SIZE}};
			std::array<VkWriteDescriptorSet, 7> writes{};
			for (std::uint32_t i = 0; i < 7; ++i)
			{
				auto &w = writes[i];
				w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				w.dstSet = o->descriptors;
				w.dstBinding = i;
				w.descriptorCount = 1;
				w.descriptorType = bindings[i].descriptorType;
				if (i < 5)
					w.pImageInfo = &infos[i];
				else
					w.pBufferInfo = &buffers[i - 5];
			}
			vkUpdateDescriptorSets(r.device, 7, writes.data(), 0, nullptr);
			VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Controls)};
			VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
			pl.setLayoutCount = 1;
			pl.pSetLayouts = &o->descriptorsLayout;
			pl.pushConstantRangeCount = 1;
			pl.pPushConstantRanges = &range;
			Require(vkCreatePipelineLayout(r.device, &pl, nullptr, &o->layout) == VK_SUCCESS,
					"Collector pipeline layout failed.");
			VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			sm.codeSize = r.collectorWords.size_bytes();
			sm.pCode = r.collectorWords.data();
			Require(vkCreateShaderModule(r.device, &sm, nullptr, &shader) == VK_SUCCESS, "Collector shader failed.");
			VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
			cp.layout = o->layout;
			cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
			cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
			cp.stage.module = shader;
			cp.stage.pName = "main";
			Require(vkCreateComputePipelines(r.device, VK_NULL_HANDLE, 1, &cp, nullptr, &o->pipeline) == VK_SUCCESS,
					"Collector pipeline failed.");
			vkDestroyShaderModule(r.device, shader, nullptr);
			reason.clear();
			return o;
		}
		catch (const std::exception &e)
		{
			if (shader)
				vkDestroyShaderModule(r.device, shader, nullptr);
			reason = e.what();
			return {};
		}
	}
	bool RecordBegin(VkCommandBuffer cmd, const std::shared_ptr<Owner> &o, const Token &t, std::string &reason)
	{
		if (!o || !cmd)
		{
			reason = "Missing original Water command/observer.";
			return false;
		}
		std::lock_guard lock(o->mutex);
		if (o->command || o->accepted || o->discarded || t != o->upload->token)
		{
			reason = "Observer cannot be reused across original draws.";
			return false;
		}
		// One immutable owner is used once. Clearing prevents untouched foreground from becoming a Water observation.
		for (const auto &im : o->images)
		{
			Transition(
				cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT,
				{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0},
				{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT});
			VkClearColorValue zero{};
			VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			vkCmdClearColorImage(cmd, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
			Transition(
				cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT,
				{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT},
				{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
				 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT});
		}
		o->command = cmd;
		reason.clear();
		return true;
	}
	bool RecordEnd(VkCommandBuffer cmd, const std::shared_ptr<Owner> &o, const Renderer::Vulkan::WaterRecordedUse &use,
				   ImageState depth, ImageState identity, std::string &reason)
	{
		if (!o || !cmd)
		{
			reason = "Missing original Water command/observer.";
			return false;
		}
		std::lock_guard lock(o->mutex);
		if (o->command != cmd || o->ended || o->discarded || !use.owner || use.command != cmd ||
			use.token != o->upload->token || !use.meshDispatches || !use.triangles ||
			use.identityMode != Renderer::Vulkan::WaterIdentityMode::RequireTypedWater ||
			Renderer::Vulkan::ReadWaterFrameUpload(*use.owner) != o->upload || !depth.stages || !identity.stages ||
			depth.layout == VK_IMAGE_LAYOUT_UNDEFINED || identity.layout == VK_IMAGE_LAYOUT_UNDEFINED)
		{
			reason = "Gather requires exact actually recorded original Water draw and source states.";
			return false;
		}
		for (const auto &im : o->images)
			Transition(cmd, im.image, VK_IMAGE_ASPECT_COLOR_BIT, color, sample);
		const ImageState depthRead{VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
								   VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT};
		Transition(cmd, o->target.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, depth, depthRead);
		if(o->copiedIdentity.image)
		{
			Transition(cmd,o->target.identity.image,VK_IMAGE_ASPECT_COLOR_BIT,identity,{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT});
			Transition(cmd,o->copiedIdentity.image,VK_IMAGE_ASPECT_COLOR_BIT,{VK_IMAGE_LAYOUT_UNDEFINED,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,0},{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT});
			VkImageCopy copy{};copy.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.dstSubresource=copy.srcSubresource;copy.extent={o->target.identity.extent.width,o->target.identity.extent.height,1};
			vkCmdCopyImage(cmd,o->target.identity.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,o->copiedIdentity.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
			Transition(cmd,o->copiedIdentity.image,VK_IMAGE_ASPECT_COLOR_BIT,{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT},sample);
			Transition(cmd,o->target.identity.image,VK_IMAGE_ASPECT_COLOR_BIT,{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT},identity);
		}
		else Transition(cmd, o->target.identity.image, VK_IMAGE_ASPECT_COLOR_BIT, identity, sample);
		vkCmdFillBuffer(cmd, o->output, 0, VK_WHOLE_SIZE, 0);
		std::array<VkBufferMemoryBarrier, 2> b{};
		for (auto &v : b)
		{
			v.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
			v.srcQueueFamilyIndex = v.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			v.size = VK_WHOLE_SIZE;
			v.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
		}
		b[0].buffer = o->output;
		b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b[1].buffer = o->pixelBuffer;
		b[1].srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
							 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 2, b.data(), 0, nullptr);
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, o->pipeline);
		vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, o->layout, 0, 1, &o->descriptors, 0, nullptr);
		vkCmdPushConstants(cmd, o->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Controls), &o->controls);
		vkCmdDispatch(cmd, o->controls.pixelCount, 1, 1);
		b[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		b[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
							 1, b.data(), 0, nullptr);
		VkBufferCopy copy{0, 0, VkDeviceSize(o->controls.pixelCount) * o->controls.samples * sizeof(Record)};
		vkCmdCopyBuffer(cmd, o->output, o->staging, 1, &copy);
		b[0].buffer = o->staging;
		b[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b[0].dstAccessMask = VK_ACCESS_HOST_READ_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
							 b.data(), 0, nullptr);
		Transition(cmd, o->target.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, depthRead, depth);
		if(!o->copiedIdentity.image)Transition(cmd, o->target.identity.image, VK_IMAGE_ASPECT_COLOR_BIT, sample, identity);
		o->ended = true;
		reason.clear();
		return true;
	}
	bool MarkSubmitted(const std::shared_ptr<Owner> &o, const Submission &s, std::string &reason)
	{
		if (!o)
		{
			reason = "Missing observer.";
			return false;
		}
		std::lock_guard lock(o->mutex);
		if (!o->ended || o->discarded || o->accepted || o->command != s.command || o->upload->token != s.token ||
			!MatchesCompletion(s, s))
		{
			reason = "Only exact successful newly-fenced native command may cover observer.";
			return false;
		}
		o->accepted = s;
		reason.clear();
		return true;
	}
	bool Discard(const std::shared_ptr<Owner> &o, VkCommandBuffer cmd) noexcept
	{
		if (!o || !cmd)
			return false;
		std::lock_guard lock(o->mutex);
		if (o->accepted || o->command != cmd)
			return false;
		o->discarded = true;
		return true;
	}
	std::shared_ptr<const Observation> Read(const std::shared_ptr<Owner> &o, const Submission &completed,
											std::string &reason)
	{
		if (!o)
		{
			reason = "Missing observer.";
			return {};
		}
		std::lock_guard lock(o->mutex);
		if (!o->accepted || !MatchesCompletion(*o->accepted, completed))
		{
			reason = "No exact accepted native completion.";
			return {};
		}
		if (o->result)
		{
			reason.clear();
			return o->result;
		}
		if (vkGetFenceStatus(o->device, completed.fence) != VK_SUCCESS)
		{
			reason = "Native covering fence has not completed.";
			return {};
		}
		o->settled = true;
		void *mapped = nullptr;
		if (vmaMapMemory(o->allocator, o->stagingMemory, &mapped) != VK_SUCCESS)
		{
			reason = "Witness readback mapping failed.";
			return {};
		}
		if (vmaInvalidateAllocation(o->allocator, o->stagingMemory, 0, VK_WHOLE_SIZE) != VK_SUCCESS)
		{
			vmaUnmapMemory(o->allocator, o->stagingMemory);
			reason = "Witness readback invalidation failed.";
			return {};
		}
		try
		{
			auto result = std::make_shared<Observation>();
			result->submission = completed;
			result->extent = o->target.depth.extent;
			result->samples = o->target.depth.samples;
			result->identityCopied=bool(o->copiedIdentity.image);
			result->requestedPixels = o->pixels;
			result->upload = o->upload;
			result->records.resize(o->controls.pixelCount * o->controls.samples);
			std::memcpy(result->records.data(), mapped, result->records.size() * sizeof(Record));
			vmaUnmapMemory(o->allocator, o->stagingMemory);
			o->result = result;
			reason.clear();
			return result;
		}
		catch (...)
		{
			vmaUnmapMemory(o->allocator, o->stagingMemory);
			reason = "Witness observation allocation failed.";
			return {};
		}
	}
} // namespace TerraEngine::TestSupport::WaterVisible
