// Testing only. This module observes real resources; it never renders
// a replacement fixture or certifies a sample-zero result without a real fence.
#pragma once
#include "Renderer/RHI/Vulkan/VulkanPostProcessMsaa.h"
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace TerraEngine::TestSupport::WaterEdge
{
	using Token = Renderer::Vulkan::WaterFrameToken;
	inline constexpr std::uint32_t kMagic = 0x57415334u;
	inline constexpr std::size_t kMaximumPixels = 8;
	struct Pixel { std::uint32_t x=0,y=0; bool operator==(const Pixel&) const = default; };
	struct Push { std::array<std::uint32_t,2> pixel{};std::uint32_t firstRow=0,rowCapacity=0; };
	static_assert(sizeof(Push)==16 && offsetof(Push,firstRow)==8 && offsetof(Push,rowCapacity)==12);
	struct Request
	{
		VkPhysicalDevice physical=VK_NULL_HANDLE;
		VkDevice device=VK_NULL_HANDLE;
		VmaAllocator allocator=VK_NULL_HANDLE;
		std::shared_ptr<const Renderer::Vulkan::IndexedMsaa4Resources> coverage;
		Token token;
		std::uint64_t coverageGeneration=0;
		std::span<const std::uint32_t> shaderWords;
		std::span<const Pixel> pixels;
	};
	// Supplied only by the actual successful queue owner. A covering frame fence
	// is permitted when source commands were accepted unfenced on that same queue.
	struct Submission
	{
		VkCommandBuffer command=VK_NULL_HANDLE;
		Token token;
		VkFence fence=VK_NULL_HANDLE;
		std::uint64_t submissionSerial=0;
	};
	using Completion = Submission;
	// This checks correlation only; Read additionally queries the real Vulkan fence.
	bool MatchesCompletion(const Submission&,const Completion&) noexcept;
	struct PixelSamples
	{
		Pixel pixel;
		std::array<std::uint32_t,4> header{};
		std::array<std::array<std::uint32_t,4>,4> physicalSamples{};
		// Keep the actual shader load values for an independent resolve comparison.
		std::array<std::array<float,4>,4> physicalColor{};
		std::array<float,4> physicalDepth{};
		std::array<float,4> resolvedColor{};
		float resolvedDepth = 0.0f;
		std::array<std::uint32_t,4> resolved{};
	};
	struct Observation
	{
		Submission submission;
		std::uint64_t coverageGeneration=0;
		VkExtent2D extent{};
		VkFormat colorFormat = VK_FORMAT_UNDEFINED;
		VkFormat depthFormat = VK_FORMAT_UNDEFINED;
		VkBool32 standardSampleLocations=VK_FALSE;
		std::uint32_t subPixelPrecisionBits=0;
		std::vector<PixelSamples> pixels;
		// No pass flag: caller independently verifies mixed owners and bit equality.
	};
	struct Owner;
	std::shared_ptr<Owner> Prepare(const Request&,std::string& reason);
	bool Record(VkCommandBuffer,const std::shared_ptr<Owner>&,const Token&,std::string& reason);
	bool MarkSubmitted(const std::shared_ptr<Owner>&,const Submission&,std::string& reason);
	bool Discard(const std::shared_ptr<Owner>&,VkCommandBuffer) noexcept;
	std::shared_ptr<const Observation> Read(const std::shared_ptr<Owner>&,const Completion&,std::string& reason);
}
