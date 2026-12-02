// Native mesh-only transparent capsules. All allocations precede command recording.
#include "VulkanWaterEffects.h"
#include "VulkanWaterAuxActivity.h"
#include "VulkanWaterContactFrame.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		void Need(bool b, const char *s)
		{
			if (!b)
				throw std::runtime_error(s);
		}
		VkShaderModule Module(VkDevice d, std::span<const std::uint32_t> w, std::uint32_t model)
		{
			Need(w.size() >= 5 && w[0] == 0x07230203u, "Invalid effect SPIR-V header.");
			bool entry = false;
			for (std::size_t i = 5; i < w.size();)
			{
				auto n = w[i] >> 16, op = w[i] & 65535;
				Need(n && n <= w.size() - i, "Truncated effect SPIR-V.");
				if (op == 15)
				{
					Need(!entry && n >= 5 && w[i + 1] == model && w[i + 3] == 0x6e69616du && !w[i + 4],
						 "Effect stage must expose exact native main.");
					entry = true;
				}
				i += n;
			}
			Need(entry, "Required effect stage absent.");
			VkShaderModule m{};
			VkShaderModuleCreateInfo c{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
			c.codeSize = w.size_bytes();
			c.pCode = w.data();
			Need(vkCreateShaderModule(d, &c, nullptr, &m) == VK_SUCCESS, "Effect shader module creation failed.");
			return m;
		}
	} // namespace
	struct WaterEffectPipeline
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Owner activity{WaterAuxActivity::OwnerKind::EffectPipeline};
#endif
		VkDevice device{};
		WaterRasterTarget target;
		WaterEffectGeometryKind geometryKind=WaterEffectGeometryKind::SourceStream;
		std::shared_ptr<const void> currentOnlyPreparedOwner;
		VkDescriptorSetLayout descriptors{};
		VkPipelineLayout layout{};
		VkPipeline pipeline{};
		std::uint32_t maximumGroups = 0;
		VkDeviceSize maximumStorage = 0;
		~WaterEffectPipeline()
		{
			if (pipeline)
				vkDestroyPipeline(device, pipeline, nullptr);
			if (layout)
				vkDestroyPipelineLayout(device, layout, nullptr);
			if (descriptors)
				vkDestroyDescriptorSetLayout(device, descriptors, nullptr);
		}
	};
	std::shared_ptr<WaterEffectPipeline> PrepareWaterEffectPipeline(const WaterEffectPipelineRequest &r,
																	std::string &reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Prepare(WaterAuxActivity::PrepareKind::EffectPipeline);
#endif
		VkShaderModule mesh{}, fragment{};
		try
		{
			const auto &t = r.target;
			Need(r.geometryKind==WaterEffectGeometryKind::SourceStream||r.geometryKind==WaterEffectGeometryKind::ContactObservation,
				 "Unknown Water effect geometry family.");
			if(r.geometryKind==WaterEffectGeometryKind::ContactObservation)
				if(!QualifiesWaterContactEffectShaders(r.meshWords,r.fragmentWords,reason))throw std::runtime_error(reason);
			Need(r.temporalRoute == WaterEffectTemporalRoute::NonTemporal ||
					 (r.temporalRoute == WaterEffectTemporalRoute::QualifiedCurrentOnly && r.currentOnlyPreparedOwner &&
					  r.currentOnlyTargetGeneration == t.targetGeneration),
				 "Effect temporal route needs a real current-only prepared target until retained transient coverage is "
				 "commissioned.");
			Need(r.physical && r.device && t.owner && t.renderPass && t.viewId && t.targetGeneration &&
					 t.rendererGeneration && t.backendGeneration && r.meshShaderEnabled && r.independentBlendEnabled &&
					 vkCmdDrawMeshTasksEXT,
				 "Effect needs retained actual mesh target and enabled device blend features.");
			Need(r.colorAttachmentCount == 2,
				 "Effect requires the actual two-color normal LOAD pass; sparse observer passes are unavailable.");
			Need((t.color.format == VK_FORMAT_R16G16B16A16_SFLOAT || t.color.format == VK_FORMAT_R32G32B32A32_SFLOAT) &&
					 t.identity.format == VK_FORMAT_R32G32B32A32_UINT &&
					 (t.depth.format == VK_FORMAT_D32_SFLOAT || t.depth.format == VK_FORMAT_D16_UNORM) &&
					 (t.color.samples == VK_SAMPLE_COUNT_1_BIT || t.color.samples == VK_SAMPLE_COUNT_4_BIT) &&
					 t.identity.samples == t.color.samples && t.depth.samples == t.color.samples &&
					 t.color.extent.width && t.color.extent.height && t.identity.extent.width == t.color.extent.width &&
					 t.identity.extent.height == t.color.extent.height &&
					 t.depth.extent.width == t.color.extent.width && t.depth.extent.height == t.color.extent.height,
				 "Effect raster tuple differs from exact 1x/4x Water LOAD target.");
			Need(t.color.image && t.color.view && t.identity.image && t.identity.view && t.depth.image &&
					 t.depth.view && t.color.image != t.identity.image && t.color.image != t.depth.image &&
					 t.identity.image != t.depth.image && (t.color.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
					 (t.identity.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
					 (t.depth.usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT),
				 "Effect requires genuine distinct attachment handles/usages.");
			VkPhysicalDeviceFeatures f{};
			vkGetPhysicalDeviceFeatures(r.physical, &f);
			Need(f.independentBlend, "Physical independent blend unavailable.");
			Need(t.color.samples == VK_SAMPLE_COUNT_1_BIT || (f.sampleRateShading && r.sampleRateShadingEnabled),
				 "Effect4x requires actual enabled sample shading.");
			VkFormatProperties fp{};
			vkGetPhysicalDeviceFormatProperties(r.physical, t.color.format, &fp);
			Need((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) != 0,
				 "Effect HDR blending unsupported.");
			VkPhysicalDeviceMeshShaderPropertiesEXT mp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT};
			VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
			p.pNext = &mp;
			vkGetPhysicalDeviceProperties2(r.physical, &p);
			Need(mp.maxMeshOutputVertices >= 34 && mp.maxMeshOutputPrimitives >= 64 &&
					 mp.maxMeshWorkGroupInvocations >= 32 && mp.maxMeshWorkGroupSize[0] >= 32,
				 "Effect capsule exceeds actual mesh limits.");
			auto out = std::make_shared<WaterEffectPipeline>();
			out->device = r.device;
			out->target = t;
			out->geometryKind=r.geometryKind;
			out->currentOnlyPreparedOwner = r.currentOnlyPreparedOwner;
			out->maximumGroups = std::min(mp.maxMeshWorkGroupCount[0], mp.maxMeshWorkGroupTotalCount);
			out->maximumStorage = p.properties.limits.maxStorageBufferRange;
			Need(out->maximumGroups && out->maximumStorage >= sizeof(WaterEffectViewGpu),
				 "Effect dispatch/storage limits absent.");
			const std::array<VkDescriptorSetLayoutBinding, 2> bindings{
				{{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT,
				  nullptr},
				 {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT,
				  nullptr}}};
			VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
			dl.bindingCount = 2;
			dl.pBindings = bindings.data();
			Need(vkCreateDescriptorSetLayout(r.device, &dl, nullptr, &out->descriptors) == VK_SUCCESS,
				 "Effect descriptors failed.");
			const VkPushConstantRange range{VK_SHADER_STAGE_MESH_BIT_EXT, 0, 16};
			VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
			pl.setLayoutCount = 1;
			pl.pSetLayouts = &out->descriptors;
			pl.pushConstantRangeCount = 1;
			pl.pPushConstantRanges = &range;
			Need(vkCreatePipelineLayout(r.device, &pl, nullptr, &out->layout) == VK_SUCCESS,
				 "Effect pipeline layout failed.");
			mesh = Module(r.device, r.meshWords, 5365);
			fragment = Module(r.device, r.fragmentWords, 4);
			std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
			stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
			stages[0].stage = VK_SHADER_STAGE_MESH_BIT_EXT;
			stages[0].module = mesh;
			stages[0].pName = "main";
			stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
			stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
			stages[1].module = fragment;
			stages[1].pName = "main";
			VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
			vp.viewportCount = vp.scissorCount = 1;
			VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
			rs.polygonMode = VK_POLYGON_MODE_FILL;
			rs.cullMode = VK_CULL_MODE_NONE;
			rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
			rs.lineWidth = 1;
			VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
			ms.rasterizationSamples = t.color.samples;
			ms.sampleShadingEnable = t.color.samples == VK_SAMPLE_COUNT_4_BIT;
			ms.minSampleShading = 1;
			VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
			ds.depthTestEnable = VK_TRUE;
			ds.depthWriteEnable = VK_FALSE;
			ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
			// Color is premultiplied. Integer picking is explicitly masked and its
			// original opaque/water value survives even when a droplet is in front.
			std::array<VkPipelineColorBlendAttachmentState, 2> blend{};
			blend[0].blendEnable = VK_TRUE;
			blend[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
			blend[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			blend[0].colorBlendOp = VK_BLEND_OP_ADD;
			blend[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
			blend[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			blend[0].alphaBlendOp = VK_BLEND_OP_ADD;
			blend[0].colorWriteMask = 15;
			VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
			bs.attachmentCount = 2;
			bs.pAttachments = blend.data();
			const std::array dynamic{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
			VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
			dy.dynamicStateCount = 2;
			dy.pDynamicStates = dynamic.data();
			VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
			pi.stageCount = 2;
			pi.pStages = stages.data();
			pi.pViewportState = &vp;
			pi.pRasterizationState = &rs;
			pi.pMultisampleState = &ms;
			pi.pDepthStencilState = &ds;
			pi.pColorBlendState = &bs;
			pi.pDynamicState = &dy;
			pi.layout = out->layout;
			pi.renderPass = t.renderPass;
			// No rate attachment in the Water LOAD pass; this effect remains1x1.
			Need(vkCreateGraphicsPipelines(r.device, VK_NULL_HANDLE, 1, &pi, nullptr, &out->pipeline) == VK_SUCCESS,
				 "Effect native mesh pipeline failed.");
			vkDestroyShaderModule(r.device, mesh, nullptr);
			vkDestroyShaderModule(r.device, fragment, nullptr);
			reason.clear();
			return out;
		}
		catch (const std::exception &e)
		{
			if (mesh)
				vkDestroyShaderModule(r.device, mesh, nullptr);
			if (fragment)
				vkDestroyShaderModule(r.device, fragment, nullptr);
			reason = e.what();
			return {};
		}
	}
	struct WaterEffectFrame
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Owner activity{WaterAuxActivity::OwnerKind::EffectFrame};
#endif
		VmaAllocator allocator{};
		std::shared_ptr<const WaterEffectPipeline> pipeline;
		std::shared_ptr<const WaterEffectUpload> upload;
		// Exact independent contact provenance; never dummy stream source rows.
		std::shared_ptr<const WaterContactEffectUpload> contactUpload;
		std::array<VkBuffer, 2> buffers{};
		std::array<VmaAllocation, 2> memory{};
		VkDescriptorPool pool{};
		VkDescriptorSet descriptors{};
		~WaterEffectFrame()
		{
			if (pool)
				vkDestroyDescriptorPool(pipeline->device, pool, nullptr);
			for (unsigned i = 0; i < 2; ++i)
				if (buffers[i])
					vmaDestroyBuffer(allocator, buffers[i], memory[i]);
		}
	};
	static std::shared_ptr<WaterEffectFrame> PrepareWaterEffectFrameImpl(VmaAllocator allocator,
															  std::shared_ptr<const WaterEffectPipeline> p,
															  std::shared_ptr<const WaterEffectUpload> u,
		std::shared_ptr<const WaterContactEffectUpload> contact,
															  std::string &reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Prepare(WaterAuxActivity::PrepareKind::EffectFrame);
#endif
		try
		{
			Need(allocator && p && bool(u)!=bool(contact),"Effect native admission needs one exact typed packet owner.");
			Need(p->geometryKind==(contact?WaterEffectGeometryKind::ContactObservation:WaterEffectGeometryKind::SourceStream),
				 "Effect pipeline/packet families differ.");
			if(contact&&!ValidateWaterContactEffectUpload(*contact,reason))throw std::runtime_error(reason);
			const auto& view=contact?contact->view:u->view;
			const auto segments=contact?std::span<const WaterEffectSegmentGpu>(contact->segments):std::span<const WaterEffectSegmentGpu>(u->segments);
			Need(!segments.empty() && (contact?!contact->historyReuseAllowed:!u->historyReuseAllowed),
				 "Effect native admission needs current-only nonempty immutable packet.");
			const auto &t = p->target;
			const auto &token = contact?contact->token:u->token;
			Need(token.rendererGeneration == t.rendererGeneration && token.backendGeneration == t.backendGeneration &&
					 token.viewId == t.viewId && token.targetGeneration == t.targetGeneration &&
					 view.extentAndCount[0] == t.color.extent.width &&
					 view.extentAndCount[1] == t.color.extent.height && segments.size() <= p->maximumGroups &&
					 segments.size() * sizeof(WaterEffectSegmentGpu) <= p->maximumStorage &&
					 (contact?segments.size()==contact->rows.size():segments.size()==u->sourceRows.size()) && view.extentAndCount[2] == segments.size() &&
					 !view.extentAndCount[3] &&
					 view.recordingTokens ==
						 WaterDraft::UInt4{unsigned(token.frameId), unsigned(token.frameId >> 32), 0, 0},
				 "Effect view/dispatch differs from exact native owner.");
			auto out = std::make_shared<WaterEffectFrame>();
			out->allocator = allocator;
			out->pipeline = std::move(p);
			out->upload = std::move(u);
			out->contactUpload=std::move(contact);
			const std::array<VkDeviceSize, 2> sizes{sizeof(WaterEffectViewGpu),
													segments.size() * sizeof(WaterEffectSegmentGpu)};
			const std::array<const void *, 2> data{&view, segments.data()};
			for (unsigned i = 0; i < 2; ++i)
			{
				VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
				b.size = sizes[i];
				b.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
				b.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
				VmaAllocationCreateInfo a{};
				a.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
				Need(vmaCreateBuffer(allocator, &b, &a, &out->buffers[i], &out->memory[i], nullptr) == VK_SUCCESS,
					 "Effect immutable buffer allocation failed.");
				void *dst{};
				Need(vmaMapMemory(allocator, out->memory[i], &dst) == VK_SUCCESS, "Effect buffer map failed.");
				std::memcpy(dst, data[i], sizes[i]);
				auto result = vmaFlushAllocation(allocator, out->memory[i], 0, VK_WHOLE_SIZE);
				vmaUnmapMemory(allocator, out->memory[i]);
				Need(result == VK_SUCCESS, "Effect flush failed.");
			}
			const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
			VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
			pool.maxSets = 1;
			pool.poolSizeCount = 1;
			pool.pPoolSizes = &size;
			Need(vkCreateDescriptorPool(out->pipeline->device, &pool, nullptr, &out->pool) == VK_SUCCESS,
				 "Effect descriptor pool failed.");
			VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			allocate.descriptorPool = out->pool;
			allocate.descriptorSetCount = 1;
			allocate.pSetLayouts = &out->pipeline->descriptors;
			Need(vkAllocateDescriptorSets(out->pipeline->device, &allocate, &out->descriptors) == VK_SUCCESS,
				 "Effect descriptor allocation failed.");
			std::array<VkDescriptorBufferInfo, 2> info{};
			std::array<VkWriteDescriptorSet, 2> writes{};
			for (unsigned i = 0; i < 2; ++i)
			{
				info[i] = {out->buffers[i], 0, sizes[i]};
				writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
				writes[i].dstSet = out->descriptors;
				writes[i].dstBinding = i;
				writes[i].descriptorCount = 1;
				writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				writes[i].pBufferInfo = &info[i];
			}
			vkUpdateDescriptorSets(out->pipeline->device, 2, writes.data(), 0, nullptr);
			reason.clear();
			return out;
		}
		catch (const std::exception &e)
		{
			reason = e.what();
			return {};
		}
	}
	std::shared_ptr<WaterEffectFrame> PrepareWaterEffectFrame(VmaAllocator allocator,std::shared_ptr<const WaterEffectPipeline> pipeline,
		std::shared_ptr<const WaterEffectUpload> upload,std::string& reason)
	{return PrepareWaterEffectFrameImpl(allocator,std::move(pipeline),std::move(upload),{},reason);}
	std::shared_ptr<WaterEffectFrame> PrepareWaterEffectFrame(VmaAllocator allocator,std::shared_ptr<const WaterEffectPipeline> pipeline,
		std::shared_ptr<const WaterContactEffectUpload> upload,std::string& reason)
	{return PrepareWaterEffectFrameImpl(allocator,std::move(pipeline),{},std::move(upload),reason);}
	std::shared_ptr<const WaterContactEffectUpload> ReadWaterContactFrameUpload(const WaterEffectFrame& frame) noexcept
	{return frame.contactUpload;}
	std::shared_ptr<const WaterEffectUpload> ReadWaterEffectFrameUpload(const WaterEffectFrame &f) noexcept
	{
		return f.upload;
	}

	bool RecordWaterEffectsInsidePass(VkCommandBuffer command, std::shared_ptr<const WaterEffectFrame> frame,
									  const WaterFrameToken &token, WaterEffectRecordedUse &out) noexcept
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::Record(WaterAuxActivity::RecordKind::Effect);
#endif
		out = {};
		if (!command || !frame || bool(frame->upload)==bool(frame->contactUpload))
			return false;
		const auto& recordedToken=frame->contactUpload?frame->contactUpload->token:frame->upload->token;
		const auto& segments=frame->contactUpload?frame->contactUpload->segments:frame->upload->segments;
		if(recordedToken!=token||segments.empty())
			return false;
		const auto &p = *frame->pipeline;
		const auto count = std::uint32_t(segments.size());
		const WaterDraft::UInt4 push{count, 0, 0, 0};
		// Buffers are immutable and flushed before queue submission, which performs
		// the host-domain operation. No illegal HOST barrier is placed inside a pass.
		const VkViewport viewport{0, 0, float(p.target.color.extent.width), float(p.target.color.extent.height), 0, 1};
		const VkRect2D scissor{{0, 0}, p.target.color.extent};
		vkCmdSetViewport(command, 0, 1, &viewport);
		vkCmdSetScissor(command, 0, 1, &scissor);
		vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, p.pipeline);
		vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, p.layout, 0, 1, &frame->descriptors, 0,
								nullptr);
		vkCmdPushConstants(command, p.layout, VK_SHADER_STAGE_MESH_BIT_EXT, 0, 16, push.data());
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterAuxActivity::MeshCommand();
#endif
		vkCmdDrawMeshTasksEXT(command, count, 1, 1);
		out = {std::move(frame), command, token, count, count * 64u};
		return true;
	}
	bool RecordWaterContactEffectsInsidePass(VkCommandBuffer command,std::shared_ptr<const WaterEffectFrame> frame,
		const WaterFrameToken& token,WaterEffectRecordedUse& out) noexcept
	{if(!frame||!frame->contactUpload){out={};return false;}return RecordWaterEffectsInsidePass(command,std::move(frame),token,out);}
} // namespace TerraEngine::Renderer::Vulkan
