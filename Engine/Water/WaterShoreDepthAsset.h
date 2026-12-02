// Decode bounded, versioned shoreline depths before a worker prepares a Water body.
#pragma once

#include "Water/WaterShoreDepth.h"
#include "Water/WaterShoreDepthRequest.h"
#include <cstddef>
#include <string_view>

namespace TerraEngine::Water
{
	inline constexpr std::string_view kWaterShoreDepthAssetExtension = ".tewaterdepth";
	inline constexpr std::size_t kMaximumWaterShoreDepthAssetBytes = 16u * 1024u * 1024u;

	enum class WaterShoreDepthAssetStatus : std::uint8_t
	{
		Decoded, ByteLimit, InvalidOwner, InvalidDocument, InvalidDepthField, Unavailable, Stale
	};
	struct WaterShoreDepthAssetResult
	{
		WaterShoreDepthAssetStatus status = WaterShoreDepthAssetStatus::InvalidDocument;
		WaterDepthReason depthReason = WaterDepthReason::None;
		std::shared_ptr<const WaterShoreDepthInput> input;
	};
	// The caller supplies the real registered UUID and content generation. The
	// payload must name that same UUID. Decoding never admits a resource on its own.
	[[nodiscard]] TERRAENGINE_API WaterShoreDepthAssetResult DecodeWaterShoreDepthAsset(
		std::string_view bytes, WaterResourceIdentity resource);

	// First-time editor imports can adopt the validated source UUID before
	// creating metadata. This path does not register a resource.
	[[nodiscard]] TERRAENGINE_API WaterShoreDepthAssetResult InspectWaterShoreDepthAssetSource(
		const std::filesystem::path& path);

	// Reads from the captured project source. An export never falls back to
	// a developer loose file after an archive request fails.
	[[nodiscard]] TERRAENGINE_API WaterShoreDepthAssetResult LoadWaterShoreDepthAsset(
		const WaterShoreDepthRequest& request);
}
