#include "GameViewHudRateWitness.h"
#include "GameViewRateWitnessGpu.h"
#include "Renderer/RenderTypes.h"
#include <array>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace TerraEngine::TestSupport
{
	namespace
	{
		void Need(bool condition, const char* detail) { if (!condition) throw std::runtime_error(detail); }
		void Fail(std::string& reason, const char* detail) noexcept { try { reason = detail; } catch (...) { reason.clear(); } }
		// Validate the bounded SPIR-V instruction stream and expected entry, not
		// just its magic. Fragment proof also needs a real builtin and atomic.
		bool ShaderShape(std::span<const std::uint32_t> words, std::uint32_t model, const char* name, bool observation) noexcept
		{
			if (words.size() < 5 || words[0] != 0x07230203u) return false;
			bool entry = false, builtin = false, capability = false, atomic = false;
			for (std::size_t offset = 5; offset < words.size();)
			{
				const auto count = words[offset] >> 16u, opcode = words[offset] & 65535u;
				if (!count || count > words.size() - offset) return false;
				if (opcode == 15u && count >= 5u && words[offset + 1] == model)
				{
					const auto* actualName = reinterpret_cast<const char*>(words.data() + offset + 3u);
					entry = std::memchr(actualName, 0, (count - 3u) * 4u) && std::strcmp(actualName, name) == 0;
				}
				if (opcode == 71u && count == 4u && words[offset + 2u] == 11u && words[offset + 3u] == 4444u) builtin = true;
				if (opcode == 17u && count == 2u && words[offset + 1u] == 4422u) capability = true;
				if (opcode == 234u) atomic = true;
				offset += count;
			}
			return entry && (!observation || (builtin && capability && atomic));
		}
	}
	struct GameViewHudRateWitness::State
	{
		VkDevice device = VK_NULL_HANDLE;
		VkPipeline pipeline = VK_NULL_HANDLE;
		VkPipelineLayout layout = VK_NULL_HANDLE;
		VkExtent2D extent{};
		std::shared_ptr<GameViewRateWitnessGpu> histogram;
		~State()
		{
			// The parent's actual capture/submission ledger retires this owner only
			// after completion or discard. This destructor never waits for the GPU.
			if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
			if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
		}
	};
	GameViewHudRateWitness::GameViewHudRateWitness(std::unique_ptr<State> value) : state(std::move(value)) {}
	GameViewHudRateWitness::~GameViewHudRateWitness() = default;
	VkPipeline GameViewHudRateWitness::Pipeline() const noexcept { return state->pipeline; }
	VkPipelineLayout GameViewHudRateWitness::Layout() const noexcept { return state->layout; }
	const std::shared_ptr<GameViewRateWitnessGpu>& GameViewHudRateWitness::Histogram() const noexcept { return state->histogram; }
	bool GameViewHudRateWitness::MatchesExtent(VkExtent2D extent) const noexcept { return extent.width == state->extent.width && extent.height == state->extent.height; }

	std::shared_ptr<GameViewHudRateWitness> GameViewHudRateWitness::Create(const GameViewHudRateWitnessCreateInfo& info, std::string& reason) noexcept
	{
		try
		{
			Need(info.device && info.renderPass && info.globalLayout && info.uiStreamLayout && info.histogram, "HUD witness requires the actual overlay pass, layouts and histogram owner.");
			Need(info.rateObservationEnabled && info.outputExtent.width >= 32u && info.outputExtent.height >= 32u, "HUD witness requires enabled rate observation and a valid fixed-marker extent.");
			Need(info.colorAttachmentCount == 1u || info.colorAttachmentCount == 2u, "HUD witness requires the actual one/two-attachment overlay shape.");
			const auto& header = info.histogram->Header();
			const auto mask = MakeGameViewHudRateMask(info.outputExtent);
			Need(header.rasterWidth == info.outputExtent.width && header.rasterHeight == info.outputExtent.height
				&& header.rasterSamples == 1u && header.allowedRateMask == 1u
				&& std::equal(mask.begin(), mask.end(), info.histogram->EligibleMask().begin(), info.histogram->EligibleMask().end()),
				"HUD histogram must describe the exact independent output-resolution fine marker.");

			Need(ShaderShape(info.meshShader, 5365u, "main", false) && ShaderShape(info.fragmentShader, 4u, "PSMain", true), "HUD witness shader entry or observed-rate/atomic ABI is invalid.");
			auto candidate = std::make_unique<State>();
			candidate->device = info.device; candidate->extent = info.outputExtent; candidate->histogram = info.histogram;
			const std::array layouts{info.globalLayout, info.uiStreamLayout, info.histogram->DescriptorSetLayout()};
			// UI_Overlay's real shared push ABI is float2 + four uints (24 bytes).
			const VkPushConstantRange push{VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT, 0u, 24u};
			VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
			layout.setLayoutCount = static_cast<std::uint32_t>(layouts.size()); layout.pSetLayouts = layouts.data(); layout.pushConstantRangeCount = 1; layout.pPushConstantRanges = &push;
			Need(vkCreatePipelineLayout(info.device, &layout, nullptr, &candidate->layout) == VK_SUCCESS, "HUD witness pipeline layout creation failed.");
			struct Modules
			{
				VkDevice device; VkShaderModule mesh = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
				~Modules() { if (mesh) vkDestroyShaderModule(device, mesh, nullptr); if (fragment) vkDestroyShaderModule(device, fragment, nullptr); }
			} modules{info.device};
			const auto makeModule = [&](std::span<const std::uint32_t> words, VkShaderModule& module) {
				VkShaderModuleCreateInfo shader{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; shader.codeSize = words.size_bytes(); shader.pCode = words.data();
				Need(vkCreateShaderModule(info.device, &shader, nullptr, &module) == VK_SUCCESS, "HUD witness shader module creation failed.");
			};
			makeModule(info.meshShader, modules.mesh); makeModule(info.fragmentShader, modules.fragment);
			std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
			stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_MESH_BIT_EXT, modules.mesh, "main", nullptr};
			stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0u, VK_SHADER_STAGE_FRAGMENT_BIT, modules.fragment, "PSMain", nullptr};
			VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; viewport.viewportCount = viewport.scissorCount = 1u;
			const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
			VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dynamic.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size()); dynamic.pDynamicStates = dynamicStates.data();
			VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; raster.polygonMode = VK_POLYGON_MODE_FILL; raster.cullMode = VK_CULL_MODE_NONE; raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; raster.lineWidth = 1.0f;
			VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
			VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO}; depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
			std::array<VkPipelineColorBlendAttachmentState, 2> attachments{};
			attachments[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
			attachments[0].blendEnable = VK_TRUE; attachments[0].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA; attachments[0].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; attachments[0].colorBlendOp = VK_BLEND_OP_ADD;
			attachments[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; attachments[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO; attachments[0].alphaBlendOp = VK_BLEND_OP_ADD;
			// Like the ordinary UI pass, the identity attachment is preserved.
			VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; blend.attachmentCount = info.colorAttachmentCount; blend.pAttachments = attachments.data();
			VkPipelineFragmentShadingRateStateCreateInfoKHR rate{VK_STRUCTURE_TYPE_PIPELINE_FRAGMENT_SHADING_RATE_STATE_CREATE_INFO_KHR}; rate.fragmentSize = {1u, 1u}; rate.combinerOps[0] = rate.combinerOps[1] = VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR;
			VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; pipeline.pNext = &rate; pipeline.stageCount = static_cast<std::uint32_t>(stages.size()); pipeline.pStages = stages.data(); pipeline.pViewportState = &viewport; pipeline.pRasterizationState = &raster; pipeline.pMultisampleState = &samples; pipeline.pDepthStencilState = &depth; pipeline.pColorBlendState = &blend; pipeline.pDynamicState = &dynamic; pipeline.layout = candidate->layout; pipeline.renderPass = info.renderPass;
			Need(vkCreateGraphicsPipelines(info.device, VK_NULL_HANDLE, 1u, &pipeline, nullptr, &candidate->pipeline) == VK_SUCCESS, "HUD witness graphics pipeline creation failed.");
			reason.clear(); return std::shared_ptr<GameViewHudRateWitness>(new GameViewHudRateWitness(std::move(candidate)));
		}
		catch (const std::exception& error) { Fail(reason, error.what()); return {}; }
		catch (...) { Fail(reason, "HUD witness preparation failed."); return {}; }
	}

	bool AppendGameViewHudRateMarker(UIRenderBatch& batch, VkExtent2D extent)
	{
		if (extent.width < 32u || extent.height < 32u || batch.viewportSize.x != static_cast<float>(extent.width) || batch.viewportSize.y != static_cast<float>(extent.height)) return false;
		// Reserve before either append: an allocation failure cannot publish half
		// an authored marker. This opt-in helper never changes ordinary batches.
		batch.immediateQuads.reserve(batch.immediateQuads.size() + 2u);
		UIImmediateQuad black; black.position = {8.0f, 8.0f}; black.size = {8.0f, 16.0f}; black.color = {0.0f, 0.0f, 0.0f, 1.0f};
		UIImmediateQuad white; white.position = {16.0f, 8.0f}; white.size = {8.0f, 16.0f}; white.color = {1.0f, 1.0f, 1.0f, 1.0f};
		batch.immediateQuads.push_back(black); batch.immediateQuads.push_back(white); return true;
	}
	std::vector<std::uint32_t> MakeGameViewHudRateMask(VkExtent2D extent)
	{
		const auto layout = GameViewRateWitness::MakeLayout(extent.width, extent.height);
		if (!layout || extent.width < 32u || extent.height < 32u) return {};
		std::vector<std::uint32_t> result(layout->maskWordCount);
		for (std::uint32_t y = 8u; y < 24u; ++y) for (std::uint32_t x = 8u; x < 24u; ++x)
		{
			const auto bit = std::uint64_t(y) * extent.width + x;
			result[bit / 32u] |= 1u << (bit % 32u);
		}
		return result;
	}
}
