#include "VulkanContextImpl.h"
#include "VulkanPostProcessMsaa.h"
#include "VulkanPostProcessPasses.h"

#include <cstring>

namespace
{
	using namespace TerraEngine::Renderer::Vulkan;

	std::vector<std::uint32_t> ReadCoverageShader(const char* name)
	{
		auto& resources = ResourceManager::Instance();
		const auto bytes = resources.ReadFileBytes(resources.ResolveEngineAssetPath(name));
		if(bytes.size() < sizeof(std::uint32_t) || bytes.size() % sizeof(std::uint32_t) != 0u)
			return {};
		// Package reads can return byte alignment. Hand Vulkan an aligned word
		// span and check the SPIR-V signature before pipeline preparation.
		std::vector<std::uint32_t> words(bytes.size() / sizeof(std::uint32_t));
		std::memcpy(words.data(), bytes.data(), bytes.size());
		if(words.front() != 0x07230203u) return {};
		return words;
	}
}

bool VulkanContext::Impl::SupportsIndexedMsaa4(VkFormat colorFormat)
{
	using namespace TerraEngine::Renderer::Vulkan;
	if(deviceLost) return false;
	if(indexedMsaaShaderGeneration != backendResourceGeneration)
	{
		indexedMsaaShaderReady = false;
		try
		{
			indexedMsaaShaderReady = !ReadCoverageShader("Shaders/PostProcess/MsaaIdentityResolve.comp.spv").empty()
				&& !ReadCoverageShader("Shaders/PostProcess/HiZMsaa4Seed.comp.spv").empty();
		}
		catch(const std::exception&) {}
		indexedMsaaShaderGeneration = backendResourceGeneration;
	}
	if(!indexedMsaaShaderReady) return false;
	const auto shape = DescribeIndexedMsaa4Attachments(colorFormat, FindDepthFormat());
	VkImageFormatProperties destination{};
	constexpr auto identityUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	return SupportsIndexedMsaa4Attachments(physicalDevice, {1u, 1u}, shape)
		&& vkGetPhysicalDeviceImageFormatProperties(physicalDevice, VK_FORMAT_R32G32B32A32_UINT, VK_IMAGE_TYPE_2D,
			VK_IMAGE_TILING_OPTIMAL, identityUsage, 0, &destination) == VK_SUCCESS
		&& (destination.sampleCounts & VK_SAMPLE_COUNT_1_BIT) != 0u;
}

VkRenderPass VulkanContext::Impl::EnsureIndexedMsaaRenderPass(std::string& reason)
{
	using namespace TerraEngine::Renderer::Vulkan;
	if(indexedMsaaRenderPass) return indexedMsaaRenderPass;
	const auto nativeDepthFormat = FindDepthFormat();
	const auto shape = DescribeIndexedMsaa4Attachments(offscreenColorFormat, nativeDepthFormat);
	if(!SupportsIndexedMsaa4Attachments(physicalDevice, {1u, 1u}, shape))
	{
		reason = "The active Vulkan device does not qualify indexed coverage attachments.";
		return VK_NULL_HANDLE;
	}
	VkRenderPass pass = VK_NULL_HANDLE;
	if(CreateIndexedMsaa4RenderPass(device, shape, pass) != VK_SUCCESS)
	{
		reason = "Could not prepare the native four-sample render pass.";
		return VK_NULL_HANDLE;
	}
	try
	{
		indexedRasterPasses.emplace(pass, IndexedRasterPassCompatibility{
			VK_SAMPLE_COUNT_4_BIT, offscreenColorFormat, VK_FORMAT_R32G32B32A32_UINT, nativeDepthFormat, false});
	}
	catch(const std::bad_alloc&)
	{
		vkDestroyRenderPass(device, pass, nullptr);
		reason = "Could not retain the native four-sample pass compatibility.";
		return VK_NULL_HANDLE;
	}
	indexedMsaaRenderPass = pass;
	return pass;
}

bool VulkanContext::Impl::PrepareIndexedMsaaTargets(const OffscreenResources& source,
	TerraEngine::Renderer::Vulkan::PostProcessPassResources& passes, std::string& reason)
{
	using namespace TerraEngine::Renderer::Vulkan;
	try
	{
		const auto nativeDepthFormat = FindDepthFormat();
		const auto pass = EnsureIndexedMsaaRenderPass(reason);
		if(!pass) return false;
		const auto identityShader = ReadCoverageShader("Shaders/PostProcess/MsaaIdentityResolve.comp.spv");
		const auto seedShader = ReadCoverageShader("Shaders/PostProcess/HiZMsaa4Seed.comp.spv");
		IndexedMsaa4CreateInfo request;
		request.physicalDevice = physicalDevice;
		request.device = device;
		request.allocator = allocator;
		request.extent = source.extent;
		request.resolvedColor = {source.image, source.view, offscreenColorFormat,
			VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			VK_SAMPLE_COUNT_1_BIT, source.extent};
		request.resolvedDepth = {source.depthImage, source.depthView, nativeDepthFormat,
			VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			VK_SAMPLE_COUNT_1_BIT, source.extent};
		request.destinationIdentity = {source.visibilityIdentity.image, source.visibilityIdentity.view,
			VK_FORMAT_R32G32B32A32_UINT, source.visibilityIdentity.usage, VK_SAMPLE_COUNT_1_BIT, source.extent};
		request.identityFinalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		request.compatibleRenderPass = pass;
		request.identityShader = identityShader;
		request.hiZSeedShader = seedShader;
		auto prepared = CreateIndexedMsaa4Resources(request, reason);
		if(!prepared) return false;
		passes.coverage = std::move(prepared);
		return true;
	}
	catch(const std::exception&)
	{
		reason = "Failed to prepare the installed native coverage resolve shaders or target owners.";
		return false;
	}
}

bool VulkanContext::Impl::PrepareIndexedMsaaTargets(const IndexedMsaa4CreateInfo& options,
	TerraEngine::Renderer::Vulkan::PostProcessPassResources& passes, std::string& reason)
{
	using namespace TerraEngine::Renderer::Vulkan;
	try
	{
		// The backend retains this compatible pass until device teardown. Register
		// only its exact immutable profile; an owned temporary pass must not leave
		// cache entries behind after Vulkan recycles its numeric handle.
		if(options.device != device || options.physicalDevice != physicalDevice || options.allocator != allocator
			|| !options.compatibleRenderPass || options.takeRenderPassOwnership || !options.physicalPassGeneration)
		{ reason = "Exact coverage preparation requires a stable backend-owned pass and physical generation."; return false; }
		// Scaled destinations retain a shared image owner. Native OffscreenResources
		// are value-owned and instead remain pinned by borrowedOffscreenImage and
		// the existing target retirement ledger; never manufacture a dummy owner.
		if(options.shadingRate && (!vrsFeatures.attachmentFragmentShadingRate || !vrsFeatures.pipelineFragmentShadingRate
			|| !QualifiesCameraRasterRateAttachment(*options.shadingRate, device, options.extent, VK_SAMPLE_COUNT_4_BIT)))
		{ reason = "The exact coverage shading-rate profile is unavailable on this device."; return false; }
		IndexedRasterPassCompatibility shape;
		shape.samples = VK_SAMPLE_COUNT_4_BIT; shape.colorFormat = options.resolvedColor.format;
		shape.identityFormat = options.destinationIdentity.format; shape.depthFormat = options.resolvedDepth.format;
		shape.physicalPassGeneration = options.physicalPassGeneration;
		shape.usesVrsAttachment = options.shadingRate.has_value();
		if(options.shadingRate)
		{
			shape.shadingRateTexelSize = options.shadingRate->texelSize;
			shape.shadingRateProfileGeneration = options.shadingRate->profileGeneration;
		}
		if(const auto registered = indexedRasterPasses.find(options.compatibleRenderPass); registered != indexedRasterPasses.end())
		{
			const auto& prior = registered->second;
			if(prior.samples != shape.samples || prior.colorFormat != shape.colorFormat || prior.depthFormat != shape.depthFormat
				|| prior.identityFormat != shape.identityFormat || prior.usesVrsAttachment != shape.usesVrsAttachment
				|| prior.shadingRateTexelSize.width != shape.shadingRateTexelSize.width
				|| prior.shadingRateTexelSize.height != shape.shadingRateTexelSize.height
				|| prior.shadingRateProfileGeneration != shape.shadingRateProfileGeneration
				|| (prior.physicalPassGeneration && prior.physicalPassGeneration != shape.physicalPassGeneration) || prior.screenSpaceMask)
			{ reason = "The coverage pass is already registered with another physical profile."; return false; }
		}
		const auto identity = ReadCoverageShader("Shaders/PostProcess/MsaaIdentityResolve.comp.spv");
		const auto seed = ReadCoverageShader("Shaders/PostProcess/HiZMsaa4Seed.comp.spv");
		auto request = options;
		request.identityShader = identity; request.hiZSeedShader = seed;
		auto candidate = CreateIndexedMsaa4Resources(request, reason);
		if(!candidate) return false;
		// Allocation and descriptor failure above leaves the previous view owner
		// untouched. Registration precedes publication of this complete owner.
		const auto registration = indexedRasterPasses.try_emplace(options.compatibleRenderPass, std::move(shape));
		// The pre-existing stable non-VRS pass may predate explicit epochs. Bind its
		// first epoch only after successful preparation; its physical shape agrees.
		if(!registration.first->second.physicalPassGeneration)
			registration.first->second.physicalPassGeneration = options.physicalPassGeneration;
		passes.coverage = std::move(candidate);
		return true;
	}
	catch(const std::exception&)
	{ reason = "Could not prepare exact coverage shaders, attachments or pass registration."; return false; }
}
