#include "WaterFineRateMask.h"
#include "Tests/Support/PostProcessing/GameViewRateWitnessProtocol.h"
#include <glm/mat4x4.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <bit>
#include <cmath>

namespace TerraEngine::TestSupport::WaterFineRate
{
	namespace
	{
		bool Finite(glm::dvec3 value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}
		bool BeforeWater(const MaskOccluder& box, glm::dvec3 near, glm::dvec3 direction, double water)
		{
			double enter = 0, exit = water - 1e-6;
			for (int axis = 0; axis < 3; ++axis)
			{
				if (std::abs(direction[axis]) < 1e-12)
				{
					if (near[axis] < box.minimum[axis] || near[axis] > box.maximum[axis]) return false;
				}
				else
				{
					auto a = (box.minimum[axis] - near[axis]) / direction[axis];
					auto z = (box.maximum[axis] - near[axis]) / direction[axis];
					if (a > z) std::swap(a, z);
					enter = std::max(enter, a);
					exit = std::min(exit, z);
					if (exit < enter) return false;
				}
			}
			return enter <= exit;
		}
		bool InWater(glm::dvec2 point, const Water::WaterPreparedBoundary& boundary)
		{
			for (const auto& triangle : boundary.triangles)
			{
				const auto cross = [](glm::dvec2 a, glm::dvec2 b) { return a.x * b.y - a.y * b.x; };
				const auto a = cross(triangle[1] - triangle[0], point - triangle[0]);
				const auto b = cross(triangle[2] - triangle[1], point - triangle[1]);
				const auto c = cross(triangle[0] - triangle[2], point - triangle[2]);
				if ((a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0)) return true;
			}
			return false;
		}
		std::uint64_t Count(std::span<const std::uint32_t> words)
		{
			std::uint64_t result = 0;
			for (auto word : words) result += std::popcount(word);
			return result;
		}
		bool ValidGeometry(const MaskInput& input)
		{
			if (!input.boundary || input.boundary->triangles.empty() || input.boundary->triangles.size() > 256
				|| input.occluders.size() > 16 || !Finite(input.waterlineOriginLocal)) return false;
			std::size_t ringVertices = input.boundary->outer.vertices.size();
			if (input.boundary->cutouts.size() > Water::kMaximumWaterBoundaryCutouts) return false;
			for (const auto& hole : input.boundary->cutouts)
			{
				if (hole.vertices.size() > Water::kMaximumWaterBoundaryVertices
					|| ringVertices > Water::kMaximumWaterBoundaryVertices - hole.vertices.size()) return false;
				ringVertices += hole.vertices.size();
			}
			if (ringVertices > Water::kMaximumWaterBoundaryVertices) return false;
			for (const auto& triangle : input.boundary->triangles)
				for (const auto& point : triangle)
					if (!std::isfinite(point.x) || !std::isfinite(point.y)) return false;
			for (const auto& box : input.occluders)
				if (!Finite(box.minimum) || !Finite(box.maximum)
					|| box.minimum.x > box.maximum.x || box.minimum.y > box.maximum.y || box.minimum.z > box.maximum.z) return false;
			return true;
		}
	}
	MaskResult BuildWaterFineRateMask(const MaskInput& input) noexcept
	{
		MaskResult output;
		try
		{
			const auto width = input.rasterExtent.x, height = input.rasterExtent.y;
			if (!width || !height || std::uint64_t(width) * height > 1024u * 1024u || !ValidGeometry(input))
			{
				output.reason = "Invalid or unsupported bounded Water mask inputs.";
				return output;
			}
			// Copy the same immutable inputs used by this calculation. The caller
			// can safely archive them after temporary input spans have gone away.
			output.source = {input.rasterExtent, input.inverseRasterFloat32, input.rasterFloat32,
				input.waterlineOriginLocal, input.boundary, {input.occluders.begin(), input.occluders.end()}};
			auto& counts = output.diagnostics;
			counts.totalPixels = std::uint64_t(width) * height;
			counts.blockedByObject.resize(input.occluders.size());
			const auto header = GameViewRateWitness::MakeLayout(width, height);
			output.rawMaskWords.resize(header->maskWordCount);
			glm::dmat4 inverse;
			for (int col = 0; col < 4; ++col)
				for (int row = 0; row < 4; ++row) inverse[col][row] = input.inverseRasterFloat32[col * 4 + row];
			for (std::uint32_t y = 0; y < height; ++y)
			for (std::uint32_t x = 0; x < width; ++x)
			{
				const double u = (double(x) + 0.5) / width * 2 - 1, v = (double(y) + 0.5) / height * 2 - 1;
				auto a = inverse * glm::dvec4(u, v, 0, 1), b = inverse * glm::dvec4(u, v, 1, 1);
				if (std::abs(a.w) < 1e-12 || std::abs(b.w) < 1e-12) { ++counts.invalidHomogeneous; continue; }
				const glm::dvec3 near = glm::dvec3(a) / a.w, direction = glm::dvec3(b) / b.w - near;
				if (!Finite(near) || !Finite(direction)) { ++counts.nonfiniteRay; continue; }
				if (std::abs(direction.y) < 1e-12) { ++counts.parallelRay; continue; }
				const auto distance = (input.waterlineOriginLocal.y - near.y) / direction.y;
				if (distance <= 0 || distance >= 1) { ++counts.outsideClipSegment; continue; }
				const auto hit = near + distance * direction;
				const glm::dvec2 local(hit.x - input.waterlineOriginLocal.x, hit.z - input.waterlineOriginLocal.z);
				if (!InWater(local, *input.boundary)) { ++counts.outsideWetTriangles; continue; }
				const auto blocked = std::find_if(input.occluders.begin(), input.occluders.end(),
					[&](const auto& box) { return BeforeWater(box, near, direction, distance); });
				if (blocked != input.occluders.end())
				{
					++counts.blockedByOpaque;
					++counts.blockedByObject[std::size_t(blocked - input.occluders.begin())];
					continue;
				}
				const auto bit = std::size_t(y) * width + x;
				output.rawMaskWords[bit / 32u] |= 1u << (bit % 32u);
			}
			output.maskWords = GameViewRateWitness::EligibleFragmentCenters(output.rawMaskWords, width, height);
			counts.rawWetPixels = Count(output.rawMaskWords);
			counts.erodedEligiblePixels = Count(output.maskWords);
			output.inputValid = true;
			if (!counts.erodedEligiblePixels) output.reason = "Independent conservative authored Water interior is empty.";
		}
		catch (...)
		{
			output.inputValid = false;
			output.rawMaskWords.clear();
			output.maskWords.clear();
			// Avoid allocating a diagnostic string while recovering allocation failure.
			output.reason.clear();
		}
		return output;
	}

	nlohmann::json DescribeWaterFineRateMask(const MaskResult& result)
	{
		using nlohmann::json;
		const auto& source = result.source;
		const auto& c = result.diagnostics;
		const auto vector = [](glm::dvec3 v) { return json::array({v.x, v.y, v.z}); };
		json boxes = json::array(), inverseBits = json::array(), rasterBits = json::array();
		for (float value : source.inverseRasterFloat32) inverseBits.push_back(std::bit_cast<std::uint32_t>(value));
		for (float value : source.rasterFloat32) rasterBits.push_back(std::bit_cast<std::uint32_t>(value));
		for (std::size_t i = 0; i < source.occluders.size(); ++i)
		{
			const auto& box = source.occluders[i];
			boxes.push_back({{"objectId", ToHexString(box.objectId)}, {"meshId", ToHexString(box.meshId)},
				{"meshGeneration", std::to_string(box.meshGeneration)}, {"minimum", vector(box.minimum)},
				{"maximum", vector(box.maximum)}, {"firstRejectedPixels", i < c.blockedByObject.size() ? c.blockedByObject[i] : 0}});
		}
		json boundary = nullptr;
		if (source.boundary)
		{
			const auto& b = *source.boundary;
			const auto ring = [](const Water::WaterRing& r) { json a = json::array(); for (auto v : r.vertices) a.push_back({v.x, v.y}); return a; };
			json triangles = json::array(), cutouts = json::array();
			for (const auto& triangle : b.triangles) triangles.push_back({{triangle[0].x, triangle[0].y}, {triangle[1].x, triangle[1].y}, {triangle[2].x, triangle[2].y}});
			for (const auto& hole : b.cutouts) cutouts.push_back(ring(hole));
			boundary = {{"waterlineOrigin", {{"cell", {{"x", std::to_string(b.waterlineOrigin.cell.x)}, {"y", std::to_string(b.waterlineOrigin.cell.y)}, {"z", std::to_string(b.waterlineOrigin.cell.z)}}},
				{"offsetMetres", vector(b.waterlineOrigin.offsetMetres)}}}, {"outer", ring(b.outer)}, {"cutouts", cutouts},
				{"triangles", triangles}, {"bottomDepthMetres", b.bottomDepthMetres}};
		}
		return {{"schemaVersion", 1}, {"fixtureId", "water-fine-rate-mask-input-v1"}, {"proofScope", "CopiedNativeInputsAndPureMaskOnly"},
			{"inputValid", result.inputValid}, {"reason", result.reason}, {"rasterExtent", {source.rasterExtent.x, source.rasterExtent.y}},
			{"inverseRasterFloat32Bits", inverseBits}, {"rasterFloat32Bits", rasterBits}, {"waterlineOriginLocal", vector(source.waterlineOriginLocal)},
			{"boundary", boundary}, {"occluders", boxes}, {"erosionRasterPixels", GameViewRateWitness::kMaximumFragmentRadius},
			{"diagnostics", {{"totalPixels", c.totalPixels}, {"invalidHomogeneous", c.invalidHomogeneous}, {"nonfiniteRay", c.nonfiniteRay},
				{"parallelRay", c.parallelRay}, {"outsideClipSegment", c.outsideClipSegment}, {"outsideWetTriangles", c.outsideWetTriangles},
				{"blockedByOpaque", c.blockedByOpaque}, {"rawWetPixels", c.rawWetPixels}, {"erodedEligiblePixels", c.erodedEligiblePixels}}}};
	}
}
