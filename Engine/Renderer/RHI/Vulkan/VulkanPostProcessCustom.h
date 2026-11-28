// Dedicated one-color fullscreen passes with explicit, retained sampled inputs.
#pragma once
#include "Renderer/Graph/PostProcessCustomPass.h"
#include "VulkanPostProcessHistory.h"
#include <volk.h>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace TerraEngine::Renderer::Vulkan
{
	namespace Detail
	{
		// Shared bounded entry parser for the actual fragment and fullscreen
		// module. The resource-free path also requires exactly one entry point.
		inline bool ValidateCustomPostProcessEntry(std::span<const std::uint32_t> words,
			std::uint32_t model, std::string_view expected, bool resourceFree) noexcept
		{
			if(words.size() < 5 || words[0] != 0x07230203u) return false;
			bool found = false;
			for(std::size_t offset = 5; offset < words.size();)
			{
				const auto count = words[offset] >> 16u, opcode = words[offset] & 0xffffu;
				if(!count || count > words.size() - offset) return false;
				if(opcode == 15u) // OpEntryPoint
				{
					if(count < 4) return false;
					const auto* name = reinterpret_cast<const char*>(&words[offset + 3]);
					const auto* end = static_cast<const char*>(std::memchr(name, 0, (count - 3u) * sizeof(std::uint32_t)));
					if(!end) return false;
					const bool matches = words[offset + 1] == model && std::string_view(name, static_cast<std::size_t>(end - name)) == expected;
					if(resourceFree && !matches) return false;
					if(matches) { if(found) return false; found = true; }
				}
				// Binding/DescriptorSet decorations and PushConstant variables are
				// obligations absent from the bundled fullscreen stage's ABI.
				if(resourceFree && ((opcode == 71u && count >= 3 && (words[offset + 2] == 33u || words[offset + 2] == 34u))
					|| (opcode == 59u && count >= 4 && words[offset + 3] == 9u))) return false;
				offset += count;
			}
			return found;
		}
	}
	// MeshEXT is the execution model emitted by the bundled Vulkan fullscreen
	// shader. This CPU ABI check precedes native object creation; it does not
	// replace compiler SPIR-V validation or actual device feature qualification.
	[[nodiscard]] inline bool ValidateCustomFullscreenMeshModule(std::span<const std::uint32_t> words) noexcept
	{
		constexpr std::uint32_t meshExecutionModel = 5365u;
		return Detail::ValidateCustomPostProcessEntry(words, meshExecutionModel, "main", true);
	}
	enum class CustomPostProcessDepthEncoding : std::uint8_t { None,VulkanStandardZ };
	// Motion float4 = previousUV-currentUV, previous device depth, validity.
	enum class CustomPostProcessMotionEncoding : std::uint8_t { None,PreviousUvDeltaDepthValidity };
	struct CustomPostProcessImage
	{
		VkImage image=VK_NULL_HANDLE;
		VkImageView view=VK_NULL_HANDLE;
		VkFormat format=VK_FORMAT_UNDEFINED;
		VkImageUsageFlags usage=0;
		VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
		VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT;
		VkImageViewType viewType=VK_IMAGE_VIEW_TYPE_2D;
		VkExtent2D extent{};
		CustomPostProcessDepthEncoding depthEncoding=CustomPostProcessDepthEncoding::None;
		CustomPostProcessMotionEncoding motionEncoding=CustomPostProcessMotionEncoding::None;
		bool signedViewNormals=false,perceptualRoughness=false;
		PostProcessHistoryScope scope;
		// targetGeneration names the enclosing source-view lifetime, not an
		// independent auxiliary-image allocation counter. Assets use owner only.
		std::uint64_t frameId=0,targetGeneration=0;
		// Actual immutable image/asset allocation owner supplied by the protected
		// native caller. The adapter cannot reconstruct owner proof from handles.
		std::shared_ptr<const void> owner;
	};
	struct CustomPostProcessBinding
	{
		std::uint32_t binding=0;
		CustomPostProcessInputKind kind=CustomPostProcessInputKind::SourceColor;
		TerraEngine::UUID assetId=TerraEngine::EMPTY_UUID;
		CustomPostProcessImage image;
	};
	struct CustomPostProcessCreateInfo
	{
		VkPhysicalDevice physicalDevice=VK_NULL_HANDLE;
		VkDevice device=VK_NULL_HANDLE;
		std::shared_ptr<const PreparedPostProcessCustomPass> prepared;
		// Exact installed fullscreen MeshEXT SPIR-V, entry main. The legacy
		// field name remains compatible with the chain/view creation packets.
		std::span<const std::uint32_t> fullscreenVertex;
		CustomPostProcessStage stage=CustomPostProcessStage::HdrScene;
		CustomPostProcessDomain domain=CustomPostProcessDomain::LinearHdr;
		std::span<const CustomPostProcessBinding> bindings;
		CustomPostProcessImage output;
		// Explicit non-comparison sampler policy; unsupported filtering rejects.
		VkFilter samplingFilter=VK_FILTER_LINEAR;
	};
	struct CustomPostProcessPass;
	struct CustomPostProcessRecordedOutput
	{
		VkCommandBuffer command=VK_NULL_HANDLE;
		CustomPostProcessStage stage=CustomPostProcessStage::HdrScene;
		CustomPostProcessDomain domain=CustomPostProcessDomain::LinearHdr;
		CustomPostProcessImage image;
		std::uint64_t descriptorRevision=0,shaderPublicationGeneration=0;
	};
	// Pure CPU packing, independent of any descriptor/pipeline owner. Input must
	// contain exactly one value per schema name; failure preserves prior bytes.
	// Logical Boolean packing is not a claim of Vulkan shader ABI eligibility.
	[[nodiscard]] bool PackCustomPostProcessParameters(const PostProcessCustomPassDescriptor& schema,
		std::span<const CustomPostProcessParameterValue> values,std::vector<std::byte>& output,std::string& reason) noexcept;
	[[nodiscard]] std::shared_ptr<CustomPostProcessPass> PrepareCustomPostProcessPass(
		const CustomPostProcessCreateInfo& info,std::string& reason) noexcept;
	// Record only outside another render pass. Inputs must already have their
	// declared sampled layouts and visible writes; no missing input is replaced.
	// Push bytes are prepacked in worker-safe code against the exact schema.
	// The returned producer token is RECORDING proof only, never queue acceptance.
	// Retain pass, inputs and output until actual submitted GPU work completes.
	[[nodiscard]] std::optional<CustomPostProcessRecordedOutput> RecordCustomPostProcessPass(
		VkCommandBuffer command,const CustomPostProcessPass& pass,std::span<const std::byte> pushBytes) noexcept;
}
