// Pure Testing mask construction from copied native raster/geometry facts.
#pragma once
#include "Water/WaterBoundary.h"
#include <glm/vec3.hpp>
#include <nlohmann/json_fwd.hpp>
#include <array>
#include <span>
#include <string>
#include <vector>

namespace TerraEngine::TestSupport::WaterFineRate
{
	struct MaskOccluder
	{
		UUID objectId{}, meshId{};
		std::uint64_t meshGeneration = 0;
		// Exact bounds used by the recorder in its raster reference, including
		// its existing 1e-4 expansion. The builder must not pad them a second time.
		glm::dvec3 minimum{}, maximum{};
	};
	struct MaskInput
	{
		glm::uvec2 rasterExtent{};
		std::array<float, 16> inverseRasterFloat32{}, rasterFloat32{};
		glm::dvec3 waterlineOriginLocal{};
		std::shared_ptr<const Water::WaterPreparedBoundary> boundary;
		std::span<const MaskOccluder> occluders;
	};
	struct MaskDiagnostics
	{
		std::uint64_t totalPixels = 0, invalidHomogeneous = 0, nonfiniteRay = 0, parallelRay = 0;
		std::uint64_t outsideClipSegment = 0, outsideWetTriangles = 0, blockedByOpaque = 0;
		std::uint64_t rawWetPixels = 0, erodedEligiblePixels = 0;
		std::vector<std::uint64_t> blockedByObject; // Same order as the copied occluders.
	};
	struct MaskSource
	{
		glm::uvec2 rasterExtent{};
		std::array<float, 16> inverseRasterFloat32{}, rasterFloat32{};
		glm::dvec3 waterlineOriginLocal{};
		std::shared_ptr<const Water::WaterPreparedBoundary> boundary;
		std::vector<MaskOccluder> occluders;
	};
	struct MaskResult
	{
		bool inputValid = false;
		std::string reason;
		MaskSource source; // Owns every input needed to replay an empty result later.
		MaskDiagnostics diagnostics;
		std::vector<std::uint32_t> rawMaskWords, maskWords;
	};
	// No image sampling, Vulkan calls, submission claims or scene mutation. The
	// original clipped-ray, closed wet-triangle and conservative AABB rules remain.
	[[nodiscard]] TERRAENGINE_API MaskResult BuildWaterFineRateMask(const MaskInput&) noexcept;
	// Parent appends its exact native frame/request/fence identity to this bounded
	// replay description. This function itself never claims GPU execution.
	[[nodiscard]] TERRAENGINE_API nlohmann::json DescribeWaterFineRateMask(const MaskResult&);
}
