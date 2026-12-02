// Refine the actual footprint triangles once per authored change, off the render thread.
#include "Water/WaterWaveMesh.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <glm/geometric.hpp>

namespace TerraEngine::Water
{
	namespace
	{
		struct Triangle
		{
			std::array<glm::dvec3, 3> position{};
			std::array<double, 3> depth{};
			glm::dvec2 slope{}, depthGradient{};
		};

	}

	WaterWaveMeshResult PrepareWaterWaveMesh(const WaterPreparedBoundary& boundary, const WaterPreparedRiver* river,
		const WaterPreparedWaveField& field, std::size_t maximumTriangles)
	{
		if (!field.HasDisplacement())
			return {};
		const auto count = river ? river->triangles.size() : boundary.triangles.size();
		if (count == 0 || count > maximumTriangles || maximumTriangles > std::numeric_limits<std::uint32_t>::max() / 3u)
			return {WaterWaveMeshReason::BudgetExceeded};

		const auto waveNumber = field.maximumSpatialWaveNumber;
		if (!std::isfinite(waveNumber) || waveNumber <= 0)
			return {WaterWaveMeshReason::InvalidOwner};
		double maximumEdgeMetres = std::numbers::pi / (2.0 * waveNumber);
		if(field.maximumAttenuationEdgeMetres!=0)
		{
			if(!std::isfinite(field.maximumAttenuationEdgeMetres)||field.maximumAttenuationEdgeMetres<=0)
				return {WaterWaveMeshReason::InvalidOwner};
			// At least two edges per smallest authored mask cell prevent a
			// localized transition from disappearing between wave-only vertices.
			// The existing budget rejects, rather than silently coarsening it.
			maximumEdgeMetres=std::min(maximumEdgeMetres,field.maximumAttenuationEdgeMetres);
		}
		std::vector<Triangle> input;
		input.reserve(count);
		double longestEdge = 0.0;
		for (std::size_t index = 0; index < count; ++index)
		{
			Triangle triangle;
			if (river)
			{
				const auto& face = river->triangles[index];
				if (face.normal.y <= 0.0)
					return {WaterWaveMeshReason::InvalidOwner};
				for (std::size_t corner = 0; corner < 3; ++corner)
				{
					if (face.vertices[corner] >= river->vertices.size())
						return {WaterWaveMeshReason::InvalidOwner};
					const auto& vertex = river->vertices[face.vertices[corner]];
					triangle.position[corner] = vertex.positionMetres;
					triangle.depth[corner] = vertex.bottomDepthMetres;
				}
				triangle.slope = {-face.normal.x / face.normal.y, -face.normal.z / face.normal.y};
				const auto u = triangle.position[1] - triangle.position[0];
				const auto v = triangle.position[2] - triangle.position[0];
				const double determinant = u.x * v.z - u.z * v.x;
				if (determinant == 0.0 || !std::isfinite(determinant))
					return {WaterWaveMeshReason::Unrepresentable};
				const auto du = triangle.depth[1] - triangle.depth[0], dv = triangle.depth[2] - triangle.depth[0];
				triangle.depthGradient = {(du * v.z - dv * u.z) / determinant, (u.x * dv - v.x * du) / determinant};
			}
			else
			{
				for (std::size_t corner = 0; corner < 3; ++corner)
				{
					const auto point = boundary.triangles[index][corner];
					triangle.position[corner] = {point.x, 0.0, point.y};
					triangle.depth[corner] = boundary.bottomDepthMetres;
				}
			}
			for (std::size_t corner = 0; corner < 3; ++corner)
			{
				const auto delta = triangle.position[corner] - triangle.position[(corner + 1u) % 3u];
				longestEdge = std::max(longestEdge, std::hypot(delta.x, delta.z));
			}
			input.push_back(triangle);
		}

		std::size_t segments = 1u;
		auto refinedCount = count;
		while (longestEdge / double(segments) > maximumEdgeMetres)
		{
			if (refinedCount > maximumTriangles / 4u)
				return {WaterWaveMeshReason::BudgetExceeded};
			segments *= 2u;
			refinedCount *= 4u;
		}

		auto mesh = std::make_shared<WaterWaveMesh>();
		mesh->anchor = river ? river->anchor : boundary.waterlineOrigin;
		mesh->triangles.reserve(refinedCount);
		mesh->vertices.reserve(count * (segments + 1u) * (segments + 2u) / 2u);
		for (const auto& triangle : input)
		{
			const auto base = mesh->vertices.size();
			const auto address = [base, segments](std::size_t row, std::size_t column) {
				return static_cast<std::uint32_t>(base + row * (2u * segments + 3u - row) / 2u + column);
			};
			for (std::size_t row = 0; row <= segments; ++row)
				for (std::size_t column = 0; column <= segments - row; ++column)
				{
					const double u = double(row) / double(segments), v = double(column) / double(segments), w = 1.0 - u - v;
					mesh->vertices.push_back({
						w * triangle.position[0] + u * triangle.position[1] + v * triangle.position[2],
						triangle.slope, w * triangle.depth[0] + u * triangle.depth[1] + v * triangle.depth[2], triangle.depthGradient});
					if (row + column == segments)
						continue;
					mesh->triangles.push_back({address(row,column),address(row+1u,column),address(row,column+1u)});
					if (row + column + 1u < segments)
						mesh->triangles.push_back({address(row+1u,column),address(row+1u,column+1u),address(row,column+1u)});
				}
		}
		return {WaterWaveMeshReason::None, std::move(mesh)};
	}
}
