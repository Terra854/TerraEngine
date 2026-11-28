// Copied attachment facts shared by camera raster and per-view rate owners.
#pragma once
#include <volk.h>
#include <cstdint>
#include <memory>

namespace TerraEngine::Renderer::Vulkan
{
	// Rate eligibility is a draw property, independent of the physical pass.
	// Unknown/custom or coverage-sensitive surfaces retain fine shading while
	// sharing the same attachments and the same ordinary rendering route.
	enum class CameraRasterShadingPolicy : std::uint8_t
	{
		Fine,
		QualifiedOpaqueAttachment
	};

	constexpr CameraRasterShadingPolicy SelectCameraRasterShadingPolicy(
		bool hasRateAttachment, bool isOpaqueMaterial, bool usesBuiltinSurface,
		bool terrainLayerBlend) noexcept
	{
		return hasRateAttachment && isOpaqueMaterial && usesBuiltinSurface && !terrainLayerBlend
			? CameraRasterShadingPolicy::QualifiedOpaqueAttachment : CameraRasterShadingPolicy::Fine;
	}

	// The rate factory supplies a real retained image owner. This is a borrow,
	// never permission to destroy the image or to infer enabled device features.
	struct CameraRasterRateAttachment
	{
		VkDevice device = VK_NULL_HANDLE;
		VkImage image = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkExtent2D rasterExtent{}, imageExtent{}, texelSize{};
		VkSampleCountFlagBits rasterSamples = VK_SAMPLE_COUNT_1_BIT;
		std::uint64_t profileGeneration = 0;
		std::uint32_t allowedRateMask = 0;
		std::shared_ptr<const void> owner;
	};

	// Ceiling division avoids overflow at the largest legal image dimension.
	inline bool QualifiesCameraRasterRateAttachment(const CameraRasterRateAttachment& rate,
		VkDevice device, VkExtent2D extent, VkSampleCountFlagBits samples) noexcept
	{
		return device && rate.device == device && rate.image && rate.view && rate.owner
			&& extent.width && extent.height && rate.rasterExtent.width == extent.width
			&& rate.rasterExtent.height == extent.height && rate.rasterSamples == samples
			&& rate.texelSize.width && rate.texelSize.height && rate.profileGeneration
			&& (rate.allowedRateMask & 1u) != 0u
			&& rate.imageExtent.width == extent.width / rate.texelSize.width + (extent.width % rate.texelSize.width != 0u)
			&& rate.imageExtent.height == extent.height / rate.texelSize.height + (extent.height % rate.texelSize.height != 0u);
	}
}
