#include "VulkanWaterHistory.h"
#include "VulkanWaterAuxActivity.h"
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/Water/WaterTemporalEventAnchor.h"
#include "VulkanWaterHistoryAnchor.h"
#include "WaterSpillGeometry.h"
#include "Water/WaterWaveEffectsPublication.h"
#include <numbers>
#endif
#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		void Need(bool value, const char *why)
		{
			if (!value)
				throw std::runtime_error(why);
		}
		VkShaderModule Shader(VkDevice device, std::span<const std::uint32_t> words, std::uint32_t model)
		{
			Need(words.size() >= 5 && words[0] == 0x07230203u, "Water history SPIR-V is invalid.");
			bool entry = false;
			for (std::size_t i = 5; i < words.size();)
			{
				auto n = words[i] >> 16, op = words[i] & 65535u;
				Need(n && n <= words.size() - i, "Water history SPIR-V instruction is truncated.");
				if (op == 15u)
				{
					Need(!entry && n >= 5 && words[i + 1] == model && words[i + 3] == 0x6e69616du && words[i + 4] == 0,
						 "Water history shader entry/stage differs.");
					entry = true;
				}
				i += n;
			}
			Need(entry, "Water history shader has no main entry.");
			VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			ci.codeSize = words.size_bytes();
			ci.pCode = words.data();
			VkShaderModule result{};
			Need(vkCreateShaderModule(device, &ci, nullptr, &result) == VK_SUCCESS,
				 "Water history shader module failed.");
			return result;
		}
		void CoverageShader(std::span<const std::uint32_t> words, bool multisample, bool normalize, bool effects = false)
		{
			std::map<std::uint32_t, std::uint32_t> sets, bindings, pointers, types, storage;
			std::uint32_t unsignedType = 0;
			std::map<std::uint32_t, std::array<std::uint32_t, 7>> images;
			bool early = false, sample = false, atomic = false, local = false;
			std::vector<std::uint32_t> pushOffsets;
			for (std::size_t i = 5; i < words.size();)
			{
				const auto n = words[i] >> 16u, op = words[i] & 65535u;
				Need(n && n <= words.size() - i, "Water coverage instruction is truncated.");
				const auto *w = words.data() + i;
				if (op == 16u && n >= 3u)
				{
					early = early || w[2] == 9u;
					if (n == 6u && w[2] == 17u)
						local = w[3] == 8u && w[4] == 8u && w[5] == 1u;
				}
				if (op == 241u)
					atomic = true;
				if (op == 21u && n == 4u && w[2] == 32u && w[3] == 0u)
					unsignedType = w[1];
				if (op == 25u && n >= 9u)
					images[w[1]] = {w[2], w[3], w[4], w[5], w[6], w[7], w[8]};
				if (op == 32u && n == 4u)
					pointers[w[1]] = w[3];
				if (op == 59u && n >= 4u)
				{
					Need(w[3] != 3u, "Water coverage must not write color, identity, depth or sample-mask outputs.");
					types[w[2]] = w[1];
					storage[w[2]] = w[3];
				}
				if (op == 71u && n == 4u)
				{
					if (w[2] == 34u)
						sets[w[1]] = w[3];
					if (w[2] == 33u)
						bindings[w[1]] = w[3];
					if (w[2] == 11u && w[3] == 18u)
						sample = true;
				}
				if (op == 72u && n == 5u && w[3] == 35u)
					pushOffsets.push_back(w[4]);
				i += n;
			}
			Need(normalize ? (local && !sample) : (early && atomic && sample == multisample),
				 "Water coverage shader lost actual early-depth/all-sample/atomic semantics.");
			Need(bindings.size() == (normalize ? 1u : 4u), "Water coverage descriptor count differs.");
			std::uint32_t mask = 0;
			for (const auto &[id, binding] : bindings)
			{
				Need(sets.contains(id), "Water coverage descriptor is missing.");
				const auto set = sets.at(id);
				const bool sidecar = set == (normalize ? 0u : 1u) && binding < (normalize ? 1u : 2u);
				const bool source = !normalize && set == 0 && (effects ? binding < 2u : binding == 3u || binding == 5u);
				Need(sidecar || source, "Water coverage descriptor binding is missing.");
				const auto bit = 1u << (binding + (source ? 2u : 0u));
				Need(!(mask & bit),
					 "Water coverage set/binding differs.");
				mask |= bit;
				Need(types.contains(id) && pointers.contains(types.at(id)),
					 "Water coverage descriptor type is missing.");
				if (binding == 0 && sidecar)
				{
					const auto type = pointers.at(types.at(id));
					Need(images.contains(type), "Water coverage has no storage image.");
					const auto &image = images.at(type);
					Need(unsignedType && image[0] == unsignedType && image[1] == 1 &&
							 (image[2] == 0 || image[2] == 2) && image[3] == 0 && image[4] == 0 && image[5] == 2 &&
							 image[6] == 33,
						 "Water coverage must be an unarrayed R32_UINT storage image.");
				}
				else
					Need(storage.at(id) == 12u, "Water coverage rows must be an immutable storage buffer.");
			}
			if (normalize)
			{
				std::sort(pushOffsets.begin(), pushOffsets.end());
				Need(pushOffsets == std::vector<std::uint32_t>{0, 8, 12}, "Water coverage normalize push ABI differs.");
			}
		}
		bool Extent(VkExtent2D a, VkExtent2D b)
		{
			return a.width == b.width && a.height == b.height;
		}
		void Barrier(VkCommandBuffer command, VkImage image, VkImageAspectFlags aspect, WaterImageState before,
					 WaterImageState after)
		{
			VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			barrier.oldLayout = before.layout;
			barrier.newLayout = after.layout;
			barrier.srcAccessMask = before.access;
			barrier.dstAccessMask = after.access;
			barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image;
			barrier.subresourceRange = {aspect, 0, 1, 0, 1};
			vkCmdPipelineBarrier(command, before.stages, after.stages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
		}
	} // namespace
	struct WaterHistoryPipeline
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Owner activity{WaterAuxActivity::OwnerKind::HistoryPipeline};
#endif
		WaterHistoryPipelineRequest source;
		VkDevice device{};
		VmaAllocator allocator{};
		VkRenderPass pass{};
		VkFramebuffer framebuffer{};
		std::array<VkDescriptorSetLayout, 2> rasterSets{};
		VkDescriptorSetLayout normalizeSet{};
		VkPipelineLayout rasterLayout{}, normalizeLayout{};
		std::array<VkPipeline, 2> raster{};
		VkPipeline effectRaster{};
		VkPipeline normalize{};
		std::uint32_t maximumGroups = 0;
		VkDeviceSize maximumStorage = 0;
		~WaterHistoryPipeline()
		{
			for (auto p : raster)
				if (p)
					vkDestroyPipeline(device, p, nullptr);
			if (effectRaster)
				vkDestroyPipeline(device, effectRaster, nullptr);
			if (normalize)
				vkDestroyPipeline(device, normalize, nullptr);
			if (rasterLayout)
				vkDestroyPipelineLayout(device, rasterLayout, nullptr);
			if (normalizeLayout)
				vkDestroyPipelineLayout(device, normalizeLayout, nullptr);
			if (framebuffer)
				vkDestroyFramebuffer(device, framebuffer, nullptr);
			if (pass)
				vkDestroyRenderPass(device, pass, nullptr);
			for (auto s : rasterSets)
				if (s)
					vkDestroyDescriptorSetLayout(device, s, nullptr);
			if (normalizeSet)
				vkDestroyDescriptorSetLayout(device, normalizeSet, nullptr);
		}
	};
	std::shared_ptr<WaterHistoryPipeline> PrepareWaterHistoryPipeline(const WaterHistoryPipelineRequest &in,
																	  std::string &reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Prepare(WaterAuxActivity::PrepareKind::HistoryPipeline);
#endif
		VkShaderModule mesh{}, fragment{}, compute{}, effectMesh{}, effectFragment{};
		try
		{
			const auto &t = in.target;
			const auto &depth = t.depth;
			Need(in.physicalDevice && in.device && in.allocator && t.owner && depth.image && depth.view &&
					 depth.extent.width && depth.extent.height && t.rendererGeneration && t.backendGeneration &&
					 t.viewId && t.targetGeneration && in.meshShaderEnabled && vkCmdDrawMeshTasksEXT,
				 "Water history requires exact native target/device ownership.");
			Need((depth.samples == VK_SAMPLE_COUNT_1_BIT || depth.samples == VK_SAMPLE_COUNT_4_BIT) &&
					 (depth.format == VK_FORMAT_D32_SFLOAT || depth.format == VK_FORMAT_D16_UNORM) &&
					 (depth.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT),
				 "Water history has no actual native depth sample tuple.");
			VkPhysicalDeviceFeatures features{};
			vkGetPhysicalDeviceFeatures(in.physicalDevice, &features);
			Need(in.fragmentStoresAndAtomicsEnabled && features.fragmentStoresAndAtomics,
				 "Water coverage requires actually enabled fragment stores/atomics.");
			Need(depth.samples != VK_SAMPLE_COUNT_4_BIT || (in.sampleRateShadingEnabled && features.sampleRateShading),
				 "Water history4x needs actual all-sample shading.");
			VkFormatProperties format{};
			vkGetPhysicalDeviceFormatProperties(in.physicalDevice, VK_FORMAT_R32_UINT, &format);
			Need((format.optimalTilingFeatures &
				  (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT |
				   VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) ==
					 (VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT |
					  VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT),
				 "R32_UINT transient history atomics/sampling is unsupported.");
			VkImageFormatProperties supported{};
			constexpr auto usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
								   VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
			Need(vkGetPhysicalDeviceImageFormatProperties(in.physicalDevice, VK_FORMAT_R32_UINT, VK_IMAGE_TYPE_2D,
														  VK_IMAGE_TILING_OPTIMAL, usage, 0,
														  &supported) == VK_SUCCESS &&
					 depth.extent.width <= supported.maxExtent.width &&
					 depth.extent.height <= supported.maxExtent.height,
				 "Water transient image usage/extent is unsupported.");
			auto out = std::make_shared<WaterHistoryPipeline>();
			out->source = in;
			out->source.meshWords = {};
			out->source.coverageWords = {};
			out->source.normalizeWords = {};
			out->source.effectMeshWords = {};
			out->source.effectCoverageWords = {};
			out->device = in.device;
			out->allocator = in.allocator;
			VkPhysicalDeviceMeshShaderPropertiesEXT limits{
				VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT};
			VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
			properties.pNext = &limits;
			vkGetPhysicalDeviceProperties2(in.physicalDevice, &properties);
			Need(limits.maxMeshOutputVertices >= 48 && limits.maxMeshOutputPrimitives >= 16 &&
					 limits.maxMeshWorkGroupInvocations >= 16 && limits.maxMeshWorkGroupSize[0] >= 16,
				 "Water history mesh group is unsupported.");
			out->maximumGroups = std::min(limits.maxMeshWorkGroupCount[0], limits.maxMeshWorkGroupTotalCount);
			out->maximumStorage = properties.properties.limits.maxStorageBufferRange;
			Need(out->maximumGroups && out->maximumStorage, "Water history dispatch/storage limits are absent.");
			VkAttachmentDescription attachment{};
			attachment.format = depth.format;
			attachment.samples = depth.samples;
			attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
			attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
			attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
			attachment.initialLayout = attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
			VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
			VkSubpassDescription subpass{};
			subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.pDepthStencilAttachment = &reference;
			constexpr auto stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
									VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
			constexpr auto access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
									VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
									VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT; // STORE preserves the borrowed values.
			const std::array<VkSubpassDependency, 2> dependencies{
				{{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, stages,
				  VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT, access, 0},
				 {0, VK_SUBPASS_EXTERNAL, stages, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, access,
				  VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT, 0}}};
			VkRenderPassCreateInfo ri{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
			ri.attachmentCount = ri.subpassCount = 1;
			ri.pAttachments = &attachment;
			ri.pSubpasses = &subpass;
			ri.dependencyCount = 2;
			ri.pDependencies = dependencies.data();
			Need(vkCreateRenderPass(in.device, &ri, nullptr, &out->pass) == VK_SUCCESS,
				 "Water history depth-only pass failed.");
			VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
			fi.renderPass = out->pass;
			fi.attachmentCount = 1;
			fi.pAttachments = &depth.view;
			fi.width = depth.extent.width;
			fi.height = depth.extent.height;
			fi.layers = 1;
			Need(vkCreateFramebuffer(in.device, &fi, nullptr, &out->framebuffer) == VK_SUCCESS,
				 "Water history exact depth framebuffer failed.");
			std::array<VkDescriptorSetLayoutBinding, 5> storage{};
			for (std::uint32_t i = 0; i < 4; ++i)
				storage[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
							  VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
			storage.back() = {5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
			VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
			si.bindingCount = static_cast<std::uint32_t>(storage.size());
			si.pBindings = storage.data();
			Need(vkCreateDescriptorSetLayout(in.device, &si, nullptr, &out->rasterSets[0]) == VK_SUCCESS,
				 "Water coverage source layout failed.");
			const std::array<VkDescriptorSetLayoutBinding, 2> sidecar{
				{{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
				 {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}}};
			si.bindingCount = 2;
			si.pBindings = sidecar.data();
			Need(vkCreateDescriptorSetLayout(in.device, &si, nullptr, &out->rasterSets[1]) == VK_SUCCESS,
				 "Water coverage private layout failed.");
			const VkDescriptorSetLayoutBinding normalizeBinding{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
																VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
			si.bindingCount = 1;
			si.pBindings = &normalizeBinding;
			Need(vkCreateDescriptorSetLayout(in.device, &si, nullptr, &out->normalizeSet) == VK_SUCCESS,
				 "Water coverage normalize layout failed.");
			VkPushConstantRange push{VK_SHADER_STAGE_MESH_BIT_EXT, 0, 16};
			VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
			li.setLayoutCount = 2;
			li.pSetLayouts = out->rasterSets.data();
			li.pushConstantRangeCount = 1;
			li.pPushConstantRanges = &push;
			Need(vkCreatePipelineLayout(in.device, &li, nullptr, &out->rasterLayout) == VK_SUCCESS,
				 "Water coverage raster layout failed.");
			push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
			li.setLayoutCount = 1;
			li.pSetLayouts = &out->normalizeSet;
			Need(vkCreatePipelineLayout(in.device, &li, nullptr, &out->normalizeLayout) == VK_SUCCESS,
				 "Water coverage normalize pipeline layout failed.");
			mesh = Shader(in.device, in.meshWords, 5365u);
			CoverageShader(in.coverageWords, depth.samples == VK_SAMPLE_COUNT_4_BIT, false);
			CoverageShader(in.normalizeWords, false, true);
			fragment = Shader(in.device, in.coverageWords, 4u);
			compute = Shader(in.device, in.normalizeWords, 5u);
			std::array<VkPipelineShaderStageCreateInfo, 2> shaders{};
			shaders[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
			shaders[0].stage = VK_SHADER_STAGE_MESH_BIT_EXT;
			shaders[0].module = mesh;
			shaders[0].pName = "main";
			shaders[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
			shaders[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
			shaders[1].module = fragment;
			shaders[1].pName = "main";
			VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
			viewport.viewportCount = viewport.scissorCount = 1;
			VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
			raster.polygonMode = VK_POLYGON_MODE_FILL;
			raster.cullMode = VK_CULL_MODE_NONE;
			raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
			raster.lineWidth = 1;
			VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
			samples.rasterizationSamples = depth.samples;
			samples.sampleShadingEnable = depth.samples == VK_SAMPLE_COUNT_4_BIT;
			samples.minSampleShading = 1; // All native samples, no sample-zero mask.
			VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			VkPipelineColorBlendStateCreateInfo color{
				VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; // No color/identity attachments.
			const std::array dynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
			VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
			dy.dynamicStateCount = 2;
			dy.pDynamicStates = dynamic.data();
			VkGraphicsPipelineCreateInfo graphics{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
			graphics.stageCount = 2;
			graphics.pStages = shaders.data();
			graphics.pViewportState = &viewport;
			graphics.pRasterizationState = &raster;
			graphics.pMultisampleState = &samples;
			graphics.pDepthStencilState = &ds;
			graphics.pColorBlendState = &color;
			graphics.pDynamicState = &dy;
			graphics.layout = out->rasterLayout;
			graphics.renderPass = out->pass;
			for (std::size_t i = 0; i < 2; ++i)
			{
				ds.depthCompareOp = i ? (in.reverseDepth ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL)
									  : VK_COMPARE_OP_EQUAL;
				Need(vkCreateGraphicsPipelines(in.device, VK_NULL_HANDLE, 1, &graphics, nullptr, &out->raster[i]) ==
						 VK_SUCCESS,
					 "Water coverage all-sample mesh pipeline failed.");
			}
			if (!in.effectMeshWords.empty() || !in.effectCoverageWords.empty())
			{
				Need(limits.maxMeshOutputVertices >= 34 && limits.maxMeshOutputPrimitives >= 64 &&
					limits.maxMeshWorkGroupInvocations >= 32 && limits.maxMeshWorkGroupSize[0] >= 32,
					"Water effect coverage mesh group is unsupported.");
				// Capsules use the same descriptor subsets as surface draws. They
				// are translucent and use the color pass's near-or-equal test.
				CoverageShader(in.effectCoverageWords, depth.samples == VK_SAMPLE_COUNT_4_BIT, false, true);
				effectMesh = Shader(in.device, in.effectMeshWords, 5365u);
				effectFragment = Shader(in.device, in.effectCoverageWords, 4u);
				shaders[0].module = effectMesh;
				shaders[1].module = effectFragment;
				Need(vkCreateGraphicsPipelines(in.device, VK_NULL_HANDLE, 1, &graphics, nullptr,
					&out->effectRaster) == VK_SUCCESS, "Water effect coverage pipeline failed.");
			}
			VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
			ci.layout = out->normalizeLayout;
			ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
			ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
			ci.stage.module = compute;
			ci.stage.pName = "main";
			Need(vkCreateComputePipelines(in.device, VK_NULL_HANDLE, 1, &ci, nullptr, &out->normalize) == VK_SUCCESS,
				 "Water coverage normalize pipeline failed.");
			for (auto shader : {mesh, fragment, compute, effectMesh, effectFragment})
				if (shader)
					vkDestroyShaderModule(in.device, shader, nullptr);
			reason.clear();
			return out;
		}
		catch (const std::exception &error)
		{
			for (auto shader : {mesh, fragment, compute, effectMesh, effectFragment})
				if (shader)
					vkDestroyShaderModule(in.device, shader, nullptr);
			reason = error.what();
			return {};
		}
	}
	struct WaterHistoryFrame
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Owner activity{WaterAuxActivity::OwnerKind::HistoryFrame};
		// The normal owner never retains these diagnostic children.
		WaterHistoryValidationRole validationRole=WaterHistoryValidationRole::Normal;
		std::shared_ptr<const WaterHistoryFrame> validationNormal;
		std::shared_ptr<const TestSupport::WaterTemporal::CarriedAnchorGeometry> validationAnchor;
		std::shared_ptr<const WaterHistoryCrestAnchor> validationCrest;
#endif
		struct Buffer
		{
			VkBuffer buffer{};
			VmaAllocation allocation{};
			VkDeviceSize bytes = 0;
		};
		struct Draw
		{
			WaterHistorySourceBuffers source;
			std::array<Buffer, 3> buffers{};
			std::array<VkDescriptorSet, 2> sets{};
			std::uint32_t effectGroups = 0;
			bool previous = false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			std::vector<WaterHistoryTriangleRange> validationTriangles;
			bool validationNearDepth=false;
#endif
		};
		std::shared_ptr<WaterHistoryPipeline> pipeline;
		std::shared_ptr<const WaterHistoryPlan> plan;
		mutable VkCommandBuffer recordedCommand{};
		VkImage image{};
		VmaAllocation allocation{};
		VkImageView view{};
		VkDescriptorPool pool{};
		VkDescriptorSet normalizeSet{};
		std::vector<Draw> draws;
		~WaterHistoryFrame()
		{
			if (pool)
				vkDestroyDescriptorPool(pipeline->device, pool, nullptr);
			if (view)
				vkDestroyImageView(pipeline->device, view, nullptr);
			if (image)
				vmaDestroyImage(pipeline->allocator, image, allocation);
			for (auto &draw : draws)
				for (auto &buffer : draw.buffers)
					if (buffer.buffer)
						vmaDestroyBuffer(pipeline->allocator, buffer.buffer, buffer.allocation);
		}
	};
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryFrame(
		std::shared_ptr<WaterHistoryPipeline> pipeline, std::shared_ptr<const WaterHistoryPlan> plan,
		std::shared_ptr<const WaterFrameResources> currentSurface,
		std::shared_ptr<const WaterFrameResources> previousSurface, std::string &reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Prepare(WaterAuxActivity::PrepareKind::HistoryFrame);
#endif
		reason.clear();
		if (!plan)
			return {};
		try
		{
			Need(pipeline && (!plan->draws.empty() || !plan->effects.empty()) && plan->draws.size() <= 2 &&
					 plan->effects.size() <= 4 && (plan->effects.empty() || pipeline->effectRaster),
				 "Water history frame has no qualified native plan.");
			const auto &id = plan->identity;
			const auto &target = pipeline->source.target;
			Need(id.currentHistory && id.nativeTargetGeneration == target.targetGeneration &&
					 id.nativeViewId == target.viewId &&
					 id.currentHistory->scope.lifecycle.rendererSessionGeneration == target.rendererGeneration &&
					 id.currentHistory->scope.lifecycle.backendResourceGeneration == target.backendGeneration &&
					 id.samples == std::uint32_t(target.depth.samples) && id.reverseDepth == pipeline->source.reverseDepth &&
					 Extent(target.depth.extent, {id.currentView.extents[0], id.currentView.extents[1]}),
				 "Water history frame/pipeline belongs to another native view.");
			auto out = std::make_shared<WaterHistoryFrame>();
			out->pipeline = std::move(pipeline);
			out->plan = std::move(plan);
			VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
			image.imageType = VK_IMAGE_TYPE_2D;
			image.format = VK_FORMAT_R32_UINT;
			image.extent = {target.depth.extent.width, target.depth.extent.height, 1};
			image.mipLevels = image.arrayLayers = 1;
			image.samples = VK_SAMPLE_COUNT_1_BIT;
			image.tiling = VK_IMAGE_TILING_OPTIMAL;
			image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
						  VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
			VmaAllocationCreateInfo ai{};
			ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
			Need(vmaCreateImage(out->pipeline->allocator, &image, &ai, &out->image, &out->allocation, nullptr) ==
					 VK_SUCCESS,
				 "Water coverage image allocation failed.");
			VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
			vi.image = out->image;
			vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
			vi.format = image.format;
			vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			Need(vkCreateImageView(out->pipeline->device, &vi, nullptr, &out->view) == VK_SUCCESS,
				 "Water coverage view failed.");
			const auto count = std::uint32_t(out->plan->draws.size() + out->plan->effects.size());
			const std::array<VkDescriptorPoolSize, 2> sizes{
				{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count * 6u}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count + 1u}}};
			VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
			pi.maxSets = count * 2 + 1;
			pi.poolSizeCount = 2;
			pi.pPoolSizes = sizes.data();
			Need(vkCreateDescriptorPool(out->pipeline->device, &pi, nullptr, &out->pool) == VK_SUCCESS,
				 "Water coverage descriptor pool failed.");
			const auto writeBuffer = [&](WaterHistoryFrame::Draw &draw, std::size_t index, const void *data, std::size_t bytes)
			{
				Need(bytes && bytes <= out->pipeline->maximumStorage,
					 "Water coverage packet exceeds native storage limits.");
				auto &b = draw.buffers[index];
				b.bytes = bytes;
				VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
				bi.size = bytes;
				bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
				VmaAllocationCreateInfo ai{};
				ai.usage = VMA_MEMORY_USAGE_AUTO;
				ai.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
				ai.flags =
					VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
				VmaAllocationInfo mapped{};
				Need(vmaCreateBuffer(out->pipeline->allocator, &bi, &ai, &b.buffer, &b.allocation, &mapped) ==
							 VK_SUCCESS &&
						 mapped.pMappedData,
					 "Water coverage immutable buffer allocation failed.");
				std::memcpy(mapped.pMappedData, data, bytes);
				Need(vmaFlushAllocation(out->pipeline->allocator, b.allocation, 0, bytes) == VK_SUCCESS,
					 "Water coverage buffer flush failed.");
			};
			for (const auto &packet : out->plan->draws)
			{
				out->draws.emplace_back();
				auto &draw = out->draws.back();
				draw.source = ReadWaterHistorySourceBuffers(packet.acceptedPrevious ? previousSurface : currentSurface);
				draw.previous = packet.acceptedPrevious;
				Need(packet.rows.size() == packet.bodies.size() &&
						 packet.bodies.size() == packet.source->bodies.size() &&
						 packet.source->triangles.size() <= 1'048'576 && draw.source.owner &&
						 draw.source.upload == packet.source &&
						 draw.source.target.color.samples == target.depth.samples,
					 "Water coverage did not borrow its actual immutable GPU source.");
				const std::array<VkDeviceSize, 4> expected{
					sizeof(WaterDraft::WaterViewGpu),
					packet.source->vertices.size() * sizeof(WaterDraft::WaterVertexGpu),
					packet.source->triangles.size() * sizeof(WaterDraft::WaterTriangleGpu),
					packet.source->bodies.size() * sizeof(WaterDraft::WaterBodyGpu)};
				for (std::size_t i = 0; i < 4; ++i)
					Need(draw.source.buffers[i].buffer && draw.source.buffers[i].bytes == expected[i],
						 "Water coverage source buffer ABI/size differs from its retained upload.");
				const auto& foam = draw.source.foamGrid;
				Need(foam.buffer && foam.bytes == std::max<std::size_t>(1, packet.source->foamGridWords.size()) * sizeof(std::uint32_t),
					 "Water coverage has no retained native foam grid.");
				writeBuffer(draw, 0, &packet.view, sizeof(packet.view));
				writeBuffer(draw, 1, packet.bodies.data(), packet.bodies.size() * sizeof(packet.bodies[0]));
				writeBuffer(draw, 2, packet.rows.data(), packet.rows.size() * sizeof(packet.rows[0]));
				VkDescriptorSetAllocateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
				si.descriptorPool = out->pool;
				si.descriptorSetCount = 2;
				si.pSetLayouts = out->pipeline->rasterSets.data();
				Need(vkAllocateDescriptorSets(out->pipeline->device, &si, draw.sets.data()) == VK_SUCCESS,
					 "Water coverage source descriptors failed.");
				const std::array<VkDescriptorBufferInfo, 6> buffers{
					{{draw.buffers[0].buffer, 0, draw.buffers[0].bytes},
					 {draw.source.buffers[1].buffer, draw.source.buffers[1].offset, draw.source.buffers[1].bytes},
					 {draw.source.buffers[2].buffer, draw.source.buffers[2].offset, draw.source.buffers[2].bytes},
					 {draw.buffers[1].buffer, 0, draw.buffers[1].bytes},
					 {draw.buffers[2].buffer, 0, draw.buffers[2].bytes},
					 {foam.buffer, foam.offset, foam.bytes}}};
				const VkDescriptorImageInfo mask{VK_NULL_HANDLE, out->view, VK_IMAGE_LAYOUT_GENERAL};
				std::array<VkWriteDescriptorSet, 7> writes{};
				for (std::uint32_t i = 0; i < 6; ++i)
				{
					auto &w = writes[i];
					w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
					w.descriptorCount = 1;
					w.dstSet = i < 4 ? draw.sets[0] : draw.sets[1];
					w.dstBinding = i < 4 ? i : i - 4;
					w.descriptorType = i == 4 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					if (i == 4)
						w.pImageInfo = &mask;
					else
						w.pBufferInfo = &buffers[i < 4 ? i : 4];
				}
				auto& gridWrite = writes.back();
				gridWrite = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
				gridWrite.dstSet = draw.sets[0];
				gridWrite.dstBinding = 5;
				gridWrite.descriptorCount = 1;
				gridWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				gridWrite.pBufferInfo = &buffers.back();
				vkUpdateDescriptorSets(out->pipeline->device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
			}
			for (const auto &packet : out->plan->effects)
			{
				out->draws.emplace_back();
				auto &draw = out->draws.back();
				draw.previous = packet.previous;
				draw.effectGroups = std::uint32_t(packet.segments.size());
				Need(draw.effectGroups && draw.effectGroups <= out->pipeline->maximumGroups &&
					packet.rows.size() == packet.segments.size(), "Water effect coverage dispatch exceeds its device limits.");
				writeBuffer(draw, 0, &packet.view, sizeof(packet.view));
				writeBuffer(draw, 1, packet.segments.data(), packet.segments.size() * sizeof(packet.segments[0]));
				writeBuffer(draw, 2, packet.rows.data(), packet.rows.size() * sizeof(packet.rows[0]));
				VkDescriptorSetAllocateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
				descriptors.descriptorPool = out->pool;
				descriptors.descriptorSetCount = 2;
				descriptors.pSetLayouts = out->pipeline->rasterSets.data();
				Need(vkAllocateDescriptorSets(out->pipeline->device, &descriptors, draw.sets.data()) == VK_SUCCESS,
					"Water effect coverage descriptors failed.");
				std::array<VkDescriptorBufferInfo, 3> buffers{};
				std::array<VkWriteDescriptorSet, 4> writes{};
				for (std::uint32_t i = 0; i < buffers.size(); ++i)
				{
					buffers[i] = {draw.buffers[i].buffer, 0, draw.buffers[i].bytes};
					writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
					writes[i].dstSet = draw.sets[i < 2 ? 0 : 1];
					writes[i].dstBinding = i == 0 ? 0 : 1;
					writes[i].descriptorCount = 1;
					writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					writes[i].pBufferInfo = &buffers[i];
				}
				const VkDescriptorImageInfo mask{VK_NULL_HANDLE, out->view, VK_IMAGE_LAYOUT_GENERAL};
				auto &imageWrite = writes.back();
				imageWrite = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
				imageWrite.dstSet = draw.sets[1];
				imageWrite.descriptorCount = 1;
				imageWrite.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
				imageWrite.pImageInfo = &mask;
				vkUpdateDescriptorSets(out->pipeline->device, std::uint32_t(writes.size()), writes.data(), 0, nullptr);
			}
			VkDescriptorSetAllocateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			si.descriptorPool = out->pool;
			si.descriptorSetCount = 1;
			si.pSetLayouts = &out->pipeline->normalizeSet;
			Need(vkAllocateDescriptorSets(out->pipeline->device, &si, &out->normalizeSet) == VK_SUCCESS,
				 "Water coverage normalize descriptor failed.");
			VkDescriptorImageInfo mask{VK_NULL_HANDLE, out->view, VK_IMAGE_LAYOUT_GENERAL};
			VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			write.dstSet = out->normalizeSet;
			write.descriptorCount = 1;
			write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			write.pImageInfo = &mask;
			vkUpdateDescriptorSets(out->pipeline->device, 1, &write, 0, nullptr);
			return out;
		}
		catch (const std::exception &error)
		{
			reason = error.what();
			return {};
		}
	}
	bool RecordWaterHistoryFrame(VkCommandBuffer command, std::shared_ptr<const WaterHistoryFrame> frame,
								 WaterImageState depthState, WaterHistoryRecordedUse &use) noexcept
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Record(WaterAuxActivity::RecordKind::History);
#endif
		use = {};
		if (!command || !frame || !frame->pipeline || !depthState.stages || !frame->plan || frame->draws.empty() ||
			frame->recordedCommand)
			return false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// A diagnostic child cannot migrate to another primary. Its copied view,
		// source depth and export metadata belong to this exact normal command.
		if(frame->validationRole!=WaterHistoryValidationRole::Normal
			&&(!frame->validationNormal||!IsWaterHistoryRecordedForValidation(*frame->validationNormal,command)))return false;
#endif
		const auto &p = *frame->pipeline;
		const auto extent = p.source.target.depth.extent;
		const WaterImageState transfer{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
									   VK_ACCESS_TRANSFER_WRITE_BIT};
		Barrier(command, frame->image, VK_IMAGE_ASPECT_COLOR_BIT,
				{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0}, transfer);
		const VkClearColorValue zero{};
		const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		vkCmdClearColorImage(command, frame->image, transfer.layout, &zero, 1, &range);
		const WaterImageState rasterWrite{VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
										  VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
		Barrier(command, frame->image, VK_IMAGE_ASPECT_COLOR_BIT, transfer, rasterWrite);
		const WaterImageState depthRead{VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
										VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
											VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
										VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT};
		Barrier(command, p.source.target.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, depthState, depthRead);
		VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
		begin.renderPass = p.pass;
		begin.framebuffer = p.framebuffer;
		begin.renderArea.extent = extent;
		vkCmdBeginRenderPass(command, &begin, VK_SUBPASS_CONTENTS_INLINE);
		const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
		const VkRect2D scissor{{0, 0}, extent};
		vkCmdSetViewport(command, 0, 1, &viewport);
		vkCmdSetScissor(command, 0, 1, &scissor);
		for (const auto &draw : frame->draws)
		{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			const auto raster=draw.effectGroups?p.effectRaster:p.raster[(draw.previous||draw.validationNearDepth)?1:0];
			vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,raster);
#else
			vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, draw.effectGroups ? p.effectRaster : p.raster[draw.previous ? 1 : 0]);
#endif
			vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, p.rasterLayout, 0, 2, draw.sets.data(), 0,
									nullptr);
			if (draw.effectGroups)
			{
				const WaterDraft::UInt4 push{draw.effectGroups, 0, 0, 0};
				vkCmdPushConstants(command, p.rasterLayout, VK_SHADER_STAGE_MESH_BIT_EXT, 0, sizeof(push), push.data());
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::MeshCommand();
#endif
				vkCmdDrawMeshTasksEXT(command, draw.effectGroups, 1, 1);
				++(draw.previous ? use.previousEffectDraws : use.currentEffectDraws);
				continue;
			}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			if(!draw.validationTriangles.empty())
			{
				// Preserve original global primitive IDs and original immutable GPU
				// buffers. Only diagnostic draw ranges change; shaders are unchanged.
				for(const auto& range:draw.validationTriangles)
				{
					const auto end=range.firstTriangle+range.triangleCount;
					for(auto first=range.firstTriangle;first<end;)
					{
						const auto count=std::uint32_t(std::min<std::uint64_t>(end-first,std::uint64_t(p.maximumGroups)*16));
						const WaterDraft::WaterSurfaceDraw push{first,count,std::uint32_t(draw.source.upload->bodies.size()),0};
						vkCmdPushConstants(command,p.rasterLayout,VK_SHADER_STAGE_MESH_BIT_EXT,0,sizeof(push),&push);
						WaterAuxActivity::MeshCommand();vkCmdDrawMeshTasksEXT(command,(count+15)/16,1,1);first+=count;
						++use.currentDraws; // Private diagnostic support, never a prior-history ACK.
					}
				}
				continue;
			}
#endif
			const auto triangles = std::uint32_t(draw.source.upload->triangles.size());
			for (std::uint32_t first = 0; first < triangles;)
			{
				const auto count =
					std::uint32_t(std::min<std::uint64_t>(triangles - first, std::uint64_t(p.maximumGroups) * 16));
				const WaterDraft::WaterSurfaceDraw push{first, count, std::uint32_t(draw.source.upload->bodies.size()),
														0};
				vkCmdPushConstants(command, p.rasterLayout, VK_SHADER_STAGE_MESH_BIT_EXT, 0, sizeof(push), &push);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::MeshCommand();
#endif
				vkCmdDrawMeshTasksEXT(command, (count + 15) / 16, 1, 1);
				first += count;
				if (draw.previous)
					++use.previousDraws;
				else
					++use.currentDraws;
			}
		}
		vkCmdEndRenderPass(command);
		const WaterImageState compute{VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
									  VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
		Barrier(command, frame->image, VK_IMAGE_ASPECT_COLOR_BIT, rasterWrite, compute);
		vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, p.normalize);
		vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, p.normalizeLayout, 0, 1, &frame->normalizeSet,
								0, nullptr);
		const std::array<std::uint32_t, 4> constants{extent.width, extent.height, frame->plan->identity.samples, 0};
		vkCmdPushConstants(command, p.normalizeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, constants.data());
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::ComputeCommand();
#endif
		vkCmdDispatch(command, (extent.width + 7) / 8, (extent.height + 7) / 8, 1);
		use.coverage = {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
						VK_ACCESS_SHADER_READ_BIT};
		Barrier(command, frame->image, VK_IMAGE_ASPECT_COLOR_BIT, compute, use.coverage);
		auto depthStored = depthRead;
		depthStored.access |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		Barrier(command, p.source.target.depth.image, VK_IMAGE_ASPECT_DEPTH_BIT, depthStored, depthState);
		frame->recordedCommand = command;
		use.command = command;
		use.frameId = frame->plan->identity.currentHistory->frameId;
		use.recordingId = frame->plan->identity.currentHistory->recordingId;
		use.depth = depthState;
		use.owner = std::move(frame);
		return true;
	}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)

	// The witness inventories original appended primitives, never a resampled
	// crest mesh. Failure to attribute even one triangle makes the union unknown.
	namespace
	{
		struct CrestInventory
		{
			WaterHistorySourceBuffers source;
			std::vector<WaterHistoryTriangleRange> selected,all;
			std::vector<std::uint64_t> actors;
			std::uint64_t allActors=0,selectedCount=0,allCount=0;
			Water::WaterCrestReason phaseReason=Water::WaterCrestReason::InvalidInput;
		};
		const WaterHistoryFrame::Draw& CrestSourceDraw(const WaterHistoryFrame& normal,bool previous)
		{
			const WaterHistoryFrame::Draw* found=nullptr;
			for(const auto& draw:normal.draws)if(!draw.effectGroups&&draw.previous==previous){
				Need(!found,"Crest witness has ambiguous native surface owners.");found=&draw;}
			Need(found&&found->source.owner&&found->source.upload,"Crest witness has no actual native surface source.");
			return *found;
		}
		// Bound the complete X/Z rectangle, not just sampled vertices: cross-shore
		// prepared phase is monotone on every validated multi-row profile.
		double CrestPhase(const Water::PreparedWave& wave,double x,double z,double seconds)
		{
			const auto sample=Water::SamplePreparedWaveSpatial(wave,{x,z});
			Need(sample.Succeeded()&&sample.value.has_value(),"Crest support leaves its prepared phase domain.");
			const double phase=sample.value->phase+wave.alongWaveNumber*z-wave.angularFrequency*seconds+wave.phaseRadians;
			Need(std::isfinite(phase),"Crest support has a nonfinite phase.");return phase;
		}
		bool SelectCrestSupport(const Water::PreparedWave& wave,const WaterHistoryCrestSelector& selector,
			double seconds,glm::dvec2 actor,double minX,double maxX,double minZ,double maxZ)
		{
			const double desired=2*std::numbers::pi*double(selector.phase.ordinal);
			const double phase=CrestPhase(wave,actor.x,actor.y,seconds);
			if(std::abs(phase-desired)>=std::numbers::pi||maxZ<selector.minimumAlongshoreMetres||minZ>selector.maximumAlongshoreMetres)return false;
			Need(std::abs(phase-desired)<=selector.maximumActorPhaseResidualRadians,"Target ordinal has an ambiguous off-crest actor.");
			Need(minZ>=selector.minimumAlongshoreMetres&&maxZ<=selector.maximumAlongshoreMetres,"Target spill straddles the predeclared alongshore interval.");
			const auto bound=[&](double x){for(double z:{minZ,maxZ})Need(std::abs(CrestPhase(wave,x,z,seconds)-desired)<std::numbers::pi,
				"Target native support crosses an adjacent conserved ordinal.");};
			// Check prepared row junctions as well as endpoints, so any roundoff
			// discontinuity in the integral cannot hide between the four corners.
			for(const auto& row:wave.rows){Need(std::isfinite(row.crossWaveNumber)&&(wave.rows.size()==1||row.crossWaveNumber>0),"Crest profile is not monotone.");
				if(row.distanceMetres>minX&&row.distanceMetres<maxX)bound(row.distanceMetres);}
			bound(minX);bound(maxX);return true;
		}

		CrestInventory InventoryCrest(const WaterHistoryFrame& normal,bool previous,const WaterHistoryCrestSelector* selector)
		{
			CrestInventory out;out.source=CrestSourceDraw(normal,previous).source;
			const auto& u=*out.source.upload;const auto root=u.publication.current;
			Need(root&&u.publication.effects&&u.publication.effects->currentWater==root&&u.renderedRows.size()==u.preparedBodyRows.size(),
				"Crest inventory has no exact current effects/Water publication.");
			Need(u.vertices.size()<=std::numeric_limits<std::uint32_t>::max()&&u.triangles.size()<=1'048'576,
				"Crest inventory exceeds original native bounds.");
			std::shared_ptr<const Water::WaterPreparedBody> target;
			if(selector){
				Need(selector->field&&selector->phase.band==Water::WaveBand::Swell&&selector->phase.componentIndex==0&&
					selector->field->swell.size()==1&&selector->field->wind.empty()&&std::isfinite(selector->minimumAlongshoreMetres)&&
					std::isfinite(selector->maximumAlongshoreMetres)&&selector->minimumAlongshoreMetres<selector->maximumAlongshoreMetres&&
					std::isfinite(selector->maximumActorPhaseResidualRadians)&&selector->maximumActorPhaseResidualRadians>0&&selector->maximumActorPhaseResidualRadians<=.2,
					"Crest selector requires a bounded single-swell conserved phase and alongshore interval.");
				for(const auto& body:u.preparedBodyRows)if(body&&body->identity==selector->body){Need(!target,"Duplicate crest body row.");target=body;}
				Need(target&&target->componentGeneration==selector->componentGeneration&&target->transformRevision==selector->transformRevision&&
					target->outdoor&&target->outdoor->waveField==selector->field,"Crest body/field lease changed.");
				const auto observed=Water::ObserveWaterCrestPhase(root,target,root->time,selector->phase);out.phaseReason=observed.reason;
				Need(observed.reason==Water::WaterCrestReason::None||observed.reason==Water::WaterCrestReason::Dry||observed.reason==Water::WaterCrestReason::OutsideProfile,
					"Crest phase observation is unavailable or stale.");
			}
			std::size_t vertexOffset=u.spillBase?u.spillBase->vertices.size():u.vertices.size();
			std::size_t triangleOffset=u.spillBase?u.spillBase->triangles.size():u.triangles.size();
			if(u.spillBase)Need(u.spillBase->token==u.token&&u.spillBase->publication.current==root&&
				u.spillNormals.size()==u.vertices.size()&&vertexOffset<=u.vertices.size()&&triangleOffset<=u.triangles.size(),"Crest append base differs from native upload.");
			for(std::size_t rowIndex=0;rowIndex<u.renderedRows.size();++rowIndex){
				const auto& row=u.renderedRows[rowIndex];
				Need(row.body&&row.body==u.preparedBodyRows[rowIndex]&&ReadWaterHistoryRenderedAnchor(u,rowIndex).has_value(),"Crest native body row lost its anchor.");
				const Water::WaveEffectsBody* effect=nullptr;
				for(const auto& e:u.publication.effects->bodies)if(e.body==row.body){Need(!effect,"Duplicate crest effects owner.");effect=&e;}
				// A target with missing/pending producers is not a complete zero.
				if(selector&&row.body==target)Need(effect&&effect->spillsEnabled&&effect->crests&&effect->crests->publication==root&&
					effect->crests->body==target&&effect->crests->field==selector->field&&effect->crests->time.epoch==u.token.waterEpoch&&
					effect->crests->time.tick==u.token.waterTick&&effect->crests->time.seconds==root->time.seconds,"Current target crest producer is unavailable.");
				if(!row.spillGeometry)continue;
				const auto& g=*row.spillGeometry;const auto packet=g.source;
				Need(u.spillBase&&packet&&effect&&effect->spillsEnabled&&effect->crests==packet&&packet->publication==root&&
					packet->body==row.body&&row.body->outdoor&&packet->field==row.body->outdoor->waveField&&g.key.token==u.token&&
					packet->time.epoch==u.token.waterEpoch&&packet->time.tick==u.token.waterTick&&packet->time.seconds==root->time.seconds,
					"Spill geometry is not its exact retained native packet.");
				Need(g.alongSegments&&g.alongSegments<=32&&g.lateralSegments&&g.lateralSegments<=16&&g.actorIds.size()<=256&&
					g.actorIds.size()==packet->spills.size(),"Spill actor layout is unbounded or incomplete.");
				const std::size_t block=(std::size_t(g.alongSegments)+1)*(std::size_t(g.lateralSegments)+1);
				Need(g.vertices.size()==block*g.actorIds.size()&&g.normals.size()==g.vertices.size()&&vertexOffset+g.vertices.size()<=u.vertices.size()&&
					triangleOffset+g.triangles.size()<=u.triangles.size(),"Spill actor blocks exceed their actual append.");
				std::size_t triangle=0;
				for(std::size_t actor=0;actor<g.actorIds.size();++actor){
					Need(g.actorIds[actor]==packet->spills[actor].probeId,"Spill native actor key differs from phase packet.");
					for(std::size_t prior=0;prior<actor;++prior)Need(g.actorIds[prior]!=g.actorIds[actor],"Duplicate spill actor key.");
					const auto first=triangle;
					double minX=std::numeric_limits<double>::infinity(),maxX=-minX,minZ=minX,maxZ=-minX;
					while(triangle<g.triangles.size()){
						const auto& local=g.triangles[triangle].indicesAndBody;if(std::size_t(local[0])/block!=actor)break;
						for(unsigned c=0;c<3;++c){const auto v=local[c];
							Need(v<g.vertices.size()&&std::size_t(v)/block==actor&&u.triangles[triangleOffset+triangle].indicesAndBody[c]==vertexOffset+v&&
								u.vertices[vertexOffset+v].currentPosition==g.vertices[v].currentPosition,"Spill primitive differs from original GPU append.");
							if(selector&&row.body==target){const auto& p=u.vertices[vertexOffset+v].currentPosition;const auto& origin=u.bodies[rowIndex].currentOriginLocal;
								Need(p[3]==1,"Spill triangle references an invalid vertex.");
								// Repeat the native float addition before canonical localization.
								const glm::vec3 localDraw{p[0]+origin[0],p[1]+origin[1],p[2]+origin[2]};
								const auto world=Scene::ApplyWorldDelta(u.currentReference,{{},glm::dvec3(localDraw)});
								Need(world.Succeeded(),"Spill emitted vertex cannot be canonicalized.");
								const auto at=Scene::LocalizeWorldPosition(world.position,selector->field->anchor,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
								Need(at.Succeeded(),"Spill emitted vertex cannot be placed in its original field.");
								minX=std::min(minX,at.offsetMetres.x);maxX=std::max(maxX,at.offsetMetres.x);minZ=std::min(minZ,at.offsetMetres.z);maxZ=std::max(maxZ,at.offsetMetres.z);}
						}
						Need(u.triangles[triangleOffset+triangle].indicesAndBody[3]==rowIndex,"Spill primitive changed body row.");++triangle;
					}
					if(first==triangle)continue;
					const WaterHistoryTriangleRange range{std::uint32_t(triangleOffset+first),std::uint32_t(triangle-first)};
					out.all.push_back(range);++out.allActors;out.allCount+=range.triangleCount;
					if(!selector||row.body!=target)continue;
					const auto& wave=selector->field->swell.front();
					const auto at=Scene::LocalizeWorldPosition(packet->spills[actor].position,selector->field->anchor,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
					Need(at.Succeeded(),"Spill actor cannot be placed in its field.");
					if(!SelectCrestSupport(wave,*selector,packet->time.seconds,{at.offsetMetres.x,at.offsetMetres.z},minX,maxX,minZ,maxZ))continue;
					out.selected.push_back(range);out.actors.push_back(g.actorIds[actor]);out.selectedCount+=range.triangleCount;
				}
				Need(triangle==g.triangles.size(),"Spill triangles have unattributed or unordered actor ranges.");vertexOffset+=g.vertices.size();triangleOffset+=g.triangles.size();
			}
			Need(vertexOffset==u.vertices.size()&&triangleOffset==u.triangles.size(),"Native spill append has unattributed geometry.");return out;
		}

		bool CurrentCrestExhaustsNativeSpills(std::span<const WaterHistoryTriangleRange> selected,
			std::span<const WaterHistoryTriangleRange> all,std::uint64_t selectedActors,std::uint64_t allActors) noexcept
		{
			// Exact ordered ranges avoid silently hiding another actor, body or
			// clipped primitive; counts alone are not a competitor-coverage proof.
			return !selected.empty()&&selectedActors&&selectedActors==allActors&&selected.size()==all.size()&&
				std::equal(selected.begin(),selected.end(),all.begin());
		}

		std::shared_ptr<WaterHistoryFrame> RasterCrestRanges(const std::shared_ptr<const WaterHistoryFrame>& normal,
			const WaterHistorySourceBuffers& buffers,const std::vector<WaterHistoryTriangleRange>& ranges,bool nearDepth,std::string& reason)
		{
			Need(buffers.owner&&buffers.upload&&!ranges.empty(),"Crest raster has no retained original buffers/ranges.");
			auto plan=std::make_shared<WaterHistoryPlan>();plan->identity=normal->plan->identity;
			WaterHistoryDrawPlan draw;draw.source=buffers.upload;draw.view=plan->identity.currentView;draw.bodies=draw.source->bodies;
			for(std::size_t row=0;row<draw.bodies.size();++row){
				const auto anchor=ReadWaterHistoryRenderedAnchor(*draw.source,row);Need(anchor.has_value(),"Crest retained rendered anchor changed.");
				const auto local=Scene::LocalizeWorldPosition(*anchor,plan->identity.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				Need(local.Succeeded(),"Crest anchor cannot localize in current native reference.");
				draw.bodies[row].currentOriginLocal={float(local.offsetMetres.x),float(local.offsetMetres.y),float(local.offsetMetres.z),1};
				draw.rows.push_back({plan->identity.samples,0,std::uint32_t(WaterTransientClass::Surface),0});
			}
			plan->draws.push_back(std::move(draw));
			auto frame=PrepareWaterHistoryFrame(normal->pipeline,std::move(plan),buffers.owner,{},reason);
			if(frame){frame->validationNormal=normal;frame->draws.front().validationTriangles=ranges;frame->draws.front().validationNearDepth=nearDepth;}
			return frame;
		}
	}
	struct WaterHistoryCrestAnchorBuilder
	{
		static std::shared_ptr<const WaterHistoryCrestAnchor> Make(WaterHistoryCrestAnchorData data)
		{return std::shared_ptr<const WaterHistoryCrestAnchor>(new WaterHistoryCrestAnchor(std::move(data)));}
	};
	WaterHistoryCrestPresence ClassifyWaterHistoryCurrentCrestForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& normal,const WaterHistoryCrestSelector& selector,std::string& reason)
	{
		reason.clear();try{Need(normal&&IsWaterHistoryRecordedForValidation(*normal,command),"Crest classification requires same-command recorded normal owner.");
			const auto inventory=InventoryCrest(*normal,false,&selector);return {true,inventory.actors.size(),inventory.selectedCount,inventory.source.upload->token,inventory.phaseReason};
		}catch(const std::exception& e){reason=e.what();return {};}
	}

	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryCurrentCrestForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& normal,const WaterHistoryCrestSelector& selector,std::string& reason)
	{
		reason.clear();try
		{
			Need(normal&&IsWaterHistoryRecordedForValidation(*normal,command)&&normal->plan->identity.currentHistory,
				"Current crest control requires same-command recorded normal history.");
			auto inventory=InventoryCrest(*normal,false,&selector);
			Need(inventory.phaseReason==Water::WaterCrestReason::None&&inventory.selectedCount==inventory.allCount&&
				CurrentCrestExhaustsNativeSpills(inventory.selected,inventory.all,inventory.actors.size(),inventory.allActors),
				"Current crest control is empty, ambiguous or leaves other actual current spill coverage unreported.");
			Need(normal->plan->identity.currentSurface==inventory.source.upload&&
				inventory.source.upload->token.frameId==normal->plan->identity.currentHistory->frameId,
				"Current crest control source differs from actual current native history.");
			auto frame=RasterCrestRanges(normal,inventory.source,inventory.selected,true,reason);
			if(!frame)return {};
			frame->validationCrest=WaterHistoryCrestAnchorBuilder::Make({selector,normal,normal->plan->identity.currentHistory,
				inventory.source,std::move(inventory.selected),std::move(inventory.actors),inventory.selectedCount,
				WaterHistoryCrestSourceRole::CurrentNativeControl});
			frame->validationRole=WaterHistoryValidationRole::CurrentCrest;
			return frame;
		}catch(const std::exception& e){reason=e.what();return {};}
	}

	std::shared_ptr<const WaterHistoryCrestAnchor> FreezeWaterHistoryCrestAnchorForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& normal,const WaterHistoryCrestSelector& selector,std::string& reason)
	{
		reason.clear();try{Need(normal&&IsWaterHistoryRecordedForValidation(*normal,command)&&normal->plan->identity.previousHistory,
			"Crest freeze requires exact accepted previous native history.");auto inventory=InventoryCrest(*normal,true,&selector);
			Need(inventory.selectedCount&&inventory.phaseReason==Water::WaterCrestReason::None,"Accepted previous native source has no unambiguous target crest triangles.");
			Need(normal->plan->identity.acceptedPreviousSurface==inventory.source.upload&&inventory.source.upload->token.frameId==normal->plan->identity.previousHistory->frameId,
				"Crest freeze does not identify normal accepted predecessor.");
			return WaterHistoryCrestAnchorBuilder::Make({selector,normal,normal->plan->identity.previousHistory,inventory.source,std::move(inventory.selected),std::move(inventory.actors),inventory.selectedCount});
		}catch(const std::exception& e){reason=e.what();return {};}
	}
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryCrestAnchorForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& normal,std::shared_ptr<const WaterHistoryCrestAnchor> anchor,std::string& reason)
	{
		reason.clear();try{Need(normal&&IsWaterHistoryRecordedForValidation(*normal,command)&&anchor,"Crest anchor requires current same-command native owner.");
			const auto& saved=anchor->Data();const auto& current=normal->plan->identity;
			Need(saved.sourceRole==WaterHistoryCrestSourceRole::AcceptedHistoricalAnchor&&saved.sourceHistory&&current.currentHistory&&current.currentSurface&&saved.sourceHistory->frameId<current.currentHistory->frameId&&
				saved.sourceHistory->scope==current.currentHistory->scope&&saved.sourceHistory->signature==current.currentHistory->signature&&
				saved.sourceBuffers.upload&&saved.sourceBuffers.upload->token.waterEpoch==current.currentSurface->token.waterEpoch,
				"Crest anchor native view/lifecycle/raster or Water epoch changed.");
			Need(saved.sourceBuffers.upload&&ReadWaterHistorySourceBuffers(saved.sourceBuffers.owner).upload==saved.sourceBuffers.upload,"Crest anchor lost original GPU source ownership.");
			// A real current source lease is required; native absence itself is allowed.
			InventoryCrest(*normal,false,&saved.selector);
			auto frame=RasterCrestRanges(normal,saved.sourceBuffers,saved.triangles,true,reason);
			if(frame){frame->validationRole=WaterHistoryValidationRole::FrozenCrestAnchor;frame->validationCrest=std::move(anchor);}return frame;
		}catch(const std::exception& e){reason=e.what();return {};}
	}
	WaterHistorySpillUnion PrepareWaterHistoryCurrentSpillUnionForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& normal,std::string& reason)
	{
		reason.clear();try{Need(normal&&IsWaterHistoryRecordedForValidation(*normal,command),"Current spill union requires same-command normal owner.");
			const auto inventory=InventoryCrest(*normal,false,nullptr);WaterHistorySpillUnion out;
			if(inventory.allCount){out.frame=RasterCrestRanges(normal,inventory.source,inventory.all,true,reason);Need(bool(out.frame),reason.c_str());out.frame->validationRole=WaterHistoryValidationRole::CurrentSpillUnion;}
			out.complete=true;out.actorCount=inventory.allActors;out.triangleCount=inventory.allCount;out.sourceNormal=normal;return out;
		}catch(const std::exception& e){reason=e.what();return {};}
	}
	std::shared_ptr<const WaterHistoryCrestAnchor> ReadWaterHistoryValidationCrestAnchor(const WaterHistoryFrame& frame) noexcept
	{return frame.validationCrest;}

	bool IsWaterHistoryRecordedForValidation(const WaterHistoryFrame& frame,VkCommandBuffer command) noexcept
	{return command&&frame.recordedCommand==command&&frame.plan&&frame.pipeline&&frame.validationRole==WaterHistoryValidationRole::Normal;}
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryEffectSubsetForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& source,std::span<const WaterHistoryEffectSelection> selections,std::string& reason)
	{
		reason.clear();
		if(!source||!IsWaterHistoryRecordedForValidation(*source,command)||selections.empty()||selections.size()>64){reason="Effect witness has no exact same-command normal history owner or bounded selection.";return {};}
		try{
			auto subset=std::make_shared<WaterHistoryPlan>();subset->identity=source->plan->identity;
			for(std::size_t i=0;i<selections.size();++i){const auto& selected=selections[i];
				Need(selected.drawIndex<source->plan->effects.size(),"Effect witness draw is outside its real plan.");
				const auto& packet=source->plan->effects[selected.drawIndex];
				Need(selected.segmentIndex<packet.segments.size()&&packet.rows.size()==packet.segments.size(),"Effect witness segment is outside its retained packet.");
				for(std::size_t j=0;j<i;++j)Need(selections[j].drawIndex!=selected.drawIndex||selections[j].segmentIndex!=selected.segmentIndex,"Effect witness repeats a segment.");
			}
			for(std::uint32_t draw=0;draw<source->plan->effects.size();++draw){
				const auto& packet=source->plan->effects[draw];auto copy=packet;copy.segments.clear();copy.rows.clear();
				for(std::uint32_t segment=0;segment<packet.segments.size();++segment)
					if(std::any_of(selections.begin(),selections.end(),[&](const auto& selected){return selected.drawIndex==draw&&selected.segmentIndex==segment;})){
						copy.segments.push_back(packet.segments[segment]);copy.rows.push_back(packet.rows[segment]);}
				if(!copy.segments.empty()){copy.view.extentAndCount[2]=std::uint32_t(copy.segments.size());subset->effects.push_back(std::move(copy));}
			}
			auto frame=PrepareWaterHistoryFrame(source->pipeline,std::move(subset),{},{},reason);
			if(frame){frame->validationRole=WaterHistoryValidationRole::EventSubset;frame->validationNormal=source;}
			return frame;
		}catch(const std::exception& error){reason=error.what();return {};}
	}
	WaterHistoryValidationRole ReadWaterHistoryValidationRole(const WaterHistoryFrame& frame) noexcept
	{return frame.validationRole;}
	std::shared_ptr<const TestSupport::WaterTemporal::CarriedAnchorGeometry>
		ReadWaterHistoryValidationAnchor(const WaterHistoryFrame& frame) noexcept
	{return frame.validationAnchor;}
	std::shared_ptr<WaterHistoryFrame> PrepareWaterHistoryAnchorForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& normal,
		std::shared_ptr<const TestSupport::WaterTemporal::EventAnchor> anchor,
		const TestSupport::WaterTemporal::CurrentSourceLease& lease,std::string& reason)
	{
		reason.clear();
		try
		{
			using namespace TestSupport::WaterTemporal;
			Need(normal&&IsWaterHistoryRecordedForValidation(*normal,command),"Historical anchor requires its exact same-command NORMAL history frame.");
			Need(anchor&&anchor->Data().source.nativeFrame,"Historical anchor lost its retained original native effect frame.");
			const auto& saved=anchor->Data().source;
			Need(ReadWaterContactFrameUpload(*saved.nativeFrame)==saved.contact&&ReadWaterEffectFrameUpload(*saved.nativeFrame)==saved.stream,
				"Historical anchor native frame no longer identifies its immutable source upload.");
			const auto carried=PrepareCarriedAnchorGeometry(std::move(anchor),*normal->plan,lease);
			Need(carried.reason==AnchorReason::Ready&&carried.geometry&&carried.geometry->role==AnchorGeometryRole::FrozenHistoricalEventAnchor,
				"Historical anchor failed current immutable view/source/body validation.");
			const auto& geometry=*carried.geometry;
			Need(geometry.currentHistory==normal->plan->identity.currentHistory&&geometry.immediatePredecessor==normal->plan->identity.previousHistory,
				"Historical anchor substituted a different native current/predecessor view.");
			auto plan=std::make_shared<WaterHistoryPlan>();plan->identity=normal->plan->identity;
			WaterHistoryEffectDraw packet;packet.source=geometry.anchor->Data().source.nativeFrame;
			packet.view=geometry.currentView;packet.segments=geometry.segments;
			// Current lanes encode private anchor support only. The explicit role
			// prevents old bytes impersonating current input or immediate history.
			packet.previous=false;
			const auto* contact=std::get_if<ContactEventKey>(&geometry.anchor->Data().event);
			const auto classes=std::uint32_t(contact?(contact->kind==WaterContactVisualKind::Wake?WaterTransientClass::Wake:WaterTransientClass::Splash):WaterTransientClass::Pour);
			const auto impact=!contact&&std::get<StreamEventKey>(geometry.anchor->Data().event).impactStep.has_value();
			packet.rows.assign(packet.segments.size(),WaterDraft::UInt4{plan->identity.samples,0,classes|(impact?std::uint32_t(WaterTransientClass::Splash):0u),contact?1u:0u});
			plan->effects.push_back(std::move(packet));
			auto frame=PrepareWaterHistoryFrame(normal->pipeline,std::move(plan),{},{},reason);
			if(frame){frame->validationRole=WaterHistoryValidationRole::FrozenHistoricalAnchor;frame->validationNormal=normal;frame->validationAnchor=carried.geometry;}
			return frame;
		}catch(const std::exception& error){reason=error.what();return {};}
	}
	WaterHistoryCompetitorUnion PrepareWaterHistoryCurrentCompetitorUnionForValidation(VkCommandBuffer command,
		const std::shared_ptr<const WaterHistoryFrame>& normal,std::span<const WaterHistoryEffectSelection> excluded,std::string& reason)
	{
		reason.clear();WaterHistoryCompetitorUnion result;
		try
		{
			using namespace TestSupport::WaterTemporal;
			Need(normal&&IsWaterHistoryRecordedForValidation(*normal,command),"Current union requires its exact same-command NORMAL history frame.");
			Need(excluded.size()<=kMaximumAnchorSegments,"Current union exclusion exceeds bounded anchor selection.");
			std::optional<EventKey> excludedKey;
			for(std::size_t index=0;index<excluded.size();++index)
			{
				const auto& selected=excluded[index];Need(selected.drawIndex<normal->plan->effects.size(),"Current exclusion has no actual normal effect draw.");
				const auto& draw=normal->plan->effects[selected.drawIndex];
				Need(!draw.previous&&draw.source&&selected.segmentIndex<draw.segments.size(),"Current exclusion is previous geometry or outside its normal packet.");
				for(std::size_t prior=0;prior<index;++prior)Need(excluded[prior].drawIndex!=selected.drawIndex||excluded[prior].segmentIndex!=selected.segmentIndex,"Current exclusion repeats a segment.");
				const auto contact=ReadWaterContactFrameUpload(*draw.source);const auto stream=ReadWaterEffectFrameUpload(*draw.source);
				Need(bool(contact)!=bool(stream),"Current exclusion has ambiguous original upload.");
				const auto key=contact?ReadEventKey(*contact,selected.segmentIndex):ReadEventKey(*stream,selected.segmentIndex);
				Need(key&&(!excludedKey||*excludedKey==*key),"Current exclusions must identify one complete exact event.");excludedKey=key;
			}
			auto plan=std::make_shared<WaterHistoryPlan>();plan->identity=normal->plan->identity;
			for(std::uint32_t drawIndex=0;drawIndex<normal->plan->effects.size();++drawIndex)
			{
				const auto& original=normal->plan->effects[drawIndex];if(original.previous)continue;
				Need(original.source&&original.rows.size()==original.segments.size(),"Current union has incomplete actual normal source rows.");
				const auto contact=ReadWaterContactFrameUpload(*original.source);const auto stream=ReadWaterEffectFrameUpload(*original.source);
				Need(bool(contact)!=bool(stream),"Current union has ambiguous original upload.");
				Need((contact?contact->segments.size():stream->segments.size())==original.segments.size(),"Current union source indices do not span the original packet.");
				auto packet=original;packet.segments.clear();packet.rows.clear();
				for(std::uint32_t segment=0;segment<original.segments.size();++segment)
				{
					++result.currentSegmentCount;const auto key=contact?ReadEventKey(*contact,segment):ReadEventKey(*stream,segment);
					Need(key.has_value()&&original.rows[segment][1]==0,"Current union contains an unqualified key or prior lane.");
					const bool omitted=std::any_of(excluded.begin(),excluded.end(),[&](const auto& selected){return selected.drawIndex==drawIndex&&selected.segmentIndex==segment;});
					Need(omitted==(excludedKey&&*key==*excludedKey),"Current exclusion omits a partial event or a different event.");
					if(omitted){++result.excludedSegmentCount;continue;}
					packet.segments.push_back(original.segments[segment]);packet.rows.push_back(original.rows[segment]);++result.competitorSegmentCount;
				}
				if(!packet.segments.empty()){packet.view.extentAndCount[2]=std::uint32_t(packet.segments.size());plan->effects.push_back(std::move(packet));}
			}
			// Genuine zero is recorded-plan elision, not fabricated zero pixels.
			// Even an empty result still requires the parent's exact normal fence.
			if(result.competitorSegmentCount)
			{
				result.frame=PrepareWaterHistoryFrame(normal->pipeline,std::move(plan),{},{},reason);Need(bool(result.frame),reason.c_str());
				result.frame->validationRole=WaterHistoryValidationRole::CurrentCompetitorUnion;result.frame->validationNormal=normal;
			}
			result.sourceNormal=normal;result.complete=true;return result;
		}catch(const std::exception& error){reason=error.what();return {};}
	}

#endif
	WaterBorrowedImage ReadWaterHistoryImage(const WaterHistoryFrame &frame) noexcept
	{
		WaterBorrowedImage image;
		image.image = frame.image;
		image.view = frame.view;
		image.format = VK_FORMAT_R32_UINT;
		image.extent = frame.pipeline->source.target.depth.extent;
		image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
					  VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
		return image;
	}
	std::shared_ptr<const WaterHistoryPlan> ReadWaterHistoryPlan(const WaterHistoryFrame &frame) noexcept
	{
		return frame.plan;
	}
} // namespace TerraEngine::Renderer::Vulkan
