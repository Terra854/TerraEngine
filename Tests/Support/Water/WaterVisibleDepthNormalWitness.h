// Testing-only original-draw observer. No supplied expected surface values enter GPU output.
#pragma once
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include <array>
#include <bit>
#include <cmath>
#include <optional>
#include <vector>
namespace TerraEngine::TestSupport::WaterVisible
{
	using Token = Renderer::Vulkan::WaterFrameToken;
	using Image = Renderer::Vulkan::WaterBorrowedImage;
	using ImageState = Renderer::Vulkan::WaterImageState;
	inline constexpr std::uint32_t kMagic = 0x57444e31u, kValidFlags = 127u;
	inline constexpr std::uint64_t kMaximumBytes = 512ull * 1024 * 1024;
	inline constexpr std::size_t kMaximumPixels = 64;
	struct Pixel
	{
		std::uint32_t x = 0, y = 0;
		bool operator==(const Pixel &) const = default;
	};
	// Identical to the six 16-byte rows emitted by the compute collector.
	struct Record
	{
		std::array<std::uint32_t, 4> location{}, identity{};
		std::array<float, 4> positionNativeDepth{}, normalShaderDepth{};
		std::array<std::uint32_t, 4> rasterFrame{}, status{};
	};
	static_assert(sizeof(Record) == 96 && offsetof(Record, positionNativeDepth) == 32 &&
				  offsetof(Record, status) == 80);
	struct Controls
	{
		std::array<std::uint32_t, 2> extent{};
		std::uint32_t pixelCount = 0, samples = 0;
		std::array<std::uint32_t, 2> frame{};
		float depthTolerance = 0;
		std::uint32_t reserved = 0;
	};
	static_assert(sizeof(Controls) == 32 && offsetof(Controls, frame) == 16);
	struct Request
	{
		VkPhysicalDevice physical = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		// Must retain ordinary native images, not a staging/frame owner that retains this observer.
		Renderer::Vulkan::WaterRasterTarget target;
		std::shared_ptr<const Renderer::Vulkan::WaterSurfaceUpload> upload;
		std::span<const Pixel> pixels;
		std::span<const std::uint32_t> collectorWords;
		bool sampleRateShadingEnabled = false;
		std::uint64_t byteBudget = 256ull * 1024 * 1024;
	};
	struct Submission
	{
		VkCommandBuffer command = VK_NULL_HANDLE;
		Token token;
		VkFence fence = VK_NULL_HANDLE;
		std::uint64_t serial = 0;
	};
	// Correlation is pure metadata, not evidence of a queue submit or signaled fence.
	inline bool CompleteToken(const Token &t) noexcept
	{
		return t.frameId && t.rendererGeneration && t.backendGeneration && t.viewId && t.targetGeneration &&
			   t.publicationRevision && t.waterEpoch;
	}
	inline bool MatchesCompletion(const Submission &a, const Submission &b) noexcept
	{
		return a.command && a.fence && a.serial && CompleteToken(a.token) && a.command == b.command &&
			   a.fence == b.fence && a.serial == b.serial && a.token == b.token;
	}
	// Independently decode the raw GPU record; preserve rejected rows in the archive.
	inline bool Correlates(const Record &r, const Token &t, Pixel p, std::uint32_t sample,
						   std::uint32_t samples) noexcept
	{
		if (!CompleteToken(t) || (samples != 1 && samples != 4) || sample >= samples ||
			r.location != std::array<std::uint32_t, 4>{p.x, p.y, sample, kValidFlags} ||
			r.rasterFrame[2] != std::uint32_t(t.frameId) || r.rasterFrame[3] != std::uint32_t(t.frameId >> 32) ||
			r.status != std::array<std::uint32_t, 4>{std::bit_cast<std::uint32_t>(float(sample)), samples, kMagic, 0} ||
			(r.identity[1] & 0x80000000u) == 0 || (r.identity[1] & 0x7fffffffu) == 0 || r.identity[3] != 0x57415452u)
			return false;
		for (float f : r.positionNativeDepth)
			if (!std::isfinite(f))
				return false;
		for (float f : r.normalShaderDepth)
			if (!std::isfinite(f))
				return false;
		const float x = std::bit_cast<float>(r.rasterFrame[0]), y = std::bit_cast<float>(r.rasterFrame[1]);
		const float length = r.normalShaderDepth[0] * r.normalShaderDepth[0] +
							 r.normalShaderDepth[1] * r.normalShaderDepth[1] +
							 r.normalShaderDepth[2] * r.normalShaderDepth[2];
		return std::isfinite(x) && std::isfinite(y) && x >= p.x && x <= double(p.x) + 1 && y >= p.y &&
			   y <= double(p.y) + 1 && r.positionNativeDepth[3] >= 0 && r.positionNativeDepth[3] <= 1 &&
			   std::abs(r.positionNativeDepth[3] - r.normalShaderDepth[3]) <= 1e-6f && std::abs(length - 1) < .001f;
	}
	// Raw records deliberately include dry/foreground/mismatched samples. No passed field.
	struct Observation
	{
		Submission submission;
		VkExtent2D extent{};
		VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
		std::vector<Pixel> requestedPixels;
		std::vector<Record> records;
		bool identityCopied=false; // Exact GPU transfer from the original native identity, never synthesized.
		std::shared_ptr<const Renderer::Vulkan::WaterSurfaceUpload> upload;
	};
	struct Owner;
	std::shared_ptr<Owner> Prepare(const Request &, std::string &reason);
	// Add these exact attachments as original-pass color locations2,3,4; no replay draw.
	std::array<Image, 3> ReadAttachments(const Owner &) noexcept;
	// Outside render passes. Clear before the original Water LOAD pass; gather immediately after it.
	bool RecordBegin(VkCommandBuffer, const std::shared_ptr<Owner> &, const Token &, std::string &reason);
	bool RecordEnd(VkCommandBuffer, const std::shared_ptr<Owner> &, const Renderer::Vulkan::WaterRecordedUse &,
				   ImageState actualDepth, ImageState actualIdentity, std::string &reason);
	bool MarkSubmitted(const std::shared_ptr<Owner> &, const Submission &, std::string &reason);
	bool Discard(const std::shared_ptr<Owner> &, VkCommandBuffer) noexcept;
	std::shared_ptr<const Observation> Read(const std::shared_ptr<Owner> &, const Submission &, std::string &reason);
} // namespace TerraEngine::TestSupport::WaterVisible
