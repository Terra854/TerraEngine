// Private, call-local spill validation. Each raster preparation stage owns
// its own quantized vertices/origin; facts never cross frames or shader bases.
#pragma once
#include "Water/WaterOutdoorPreparation.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <array>
#include <vector>
namespace TerraEngine::Renderer::Vulkan::SpillValidation
{
	using Point = glm::dvec2;
	struct Vertex
	{
		Point point{};
		bool wet = false;
	};
	class TriangleGate
	{
	public:
		TriangleGate(const Water::WaterPreparedBody& body,const Water::WaterTime& time,const Scene::WorldPosition& origin)
			: body(body),time(time),origin(origin)
		{
			if (!body.outdoor)
			{
				valid = false;
				return;
			}
			if (body.outdoor->boundary)
				Inspect(*body.outdoor->boundary);
			if (body.outdoor->ocean)
			for (const auto& exclusion : body.outdoor->ocean->exclusions)
			{
				if (!exclusion)
				{
					valid = false;
					break;
				}
				Inspect(*exclusion);
			}
		}
		// Call once for each real quantized vertex in this stage. The second
		// upload stage deliberately rechecks its different shader-float result.
		[[nodiscard]] Vertex Qualify(const Scene::WorldPosition& actual) const
		{
			if (!valid)
				return {};
			const auto local = Scene::LocalizeWorldPosition(actual, origin, 8192);
			if (!local.Succeeded())
				return {};
			const auto sample = Water::SampleWaterOutdoorBody(body, time, actual, Water::WaterSampleDomain::Surface);
			return {{local.offsetMetres.x, local.offsetMetres.z}, sample.Succeeded() && bool(sample.sample)};
		}
		[[nodiscard]] bool Accept(const std::array<Vertex,3>& vertices) const
		{
			if (!valid || !vertices[0].wet || !vertices[1].wet || !vertices[2].wet)
				return false;
			const std::array<Point, 3> triangle{vertices[0].point, vertices[1].point, vertices[2].point};
			for (const auto& edge : edges)
				if (Touches(triangle, edge[0], edge[1]))
					return false;
			return true;
		}
	private:
		const Water::WaterPreparedBody& body;
		Water::WaterTime time;
		Scene::WorldPosition origin;
		std::vector<std::array<Point,2>> edges;
		bool valid = true;
		static std::uint64_t Distance(std::int64_t a, std::int64_t b)
		{
			return a >= b ? std::uint64_t(a) - std::uint64_t(b) : std::uint64_t(b) - std::uint64_t(a);
		}
		void Inspect(const Water::WaterPreparedBoundary& boundary)
		{
			if (!valid || Distance(boundary.waterlineOrigin.cell.x, origin.cell.x) > 128
				|| Distance(boundary.waterlineOrigin.cell.z, origin.cell.z) > 128)
				return;
			const auto offset = Scene::LocalizeWorldPosition(boundary.waterlineOrigin, origin, 10000000);
			if (!offset.Succeeded())
			{
				valid = false;
				return;
			}
			const Point base{offset.offsetMetres.x, offset.offsetMetres.z};
			const auto ring = [&](const Water::WaterRing& ring) {
				for (std::size_t i = 0; i < ring.vertices.size(); ++i)
					edges.push_back({base + ring.vertices[i], base + ring.vertices[(i + 1) % ring.vertices.size()]});
			};
			ring(boundary.outer);
			for (const auto& hole : boundary.cutouts)
				ring(hole);
		}
		// Preserve the original closed SAT, normalized-axis order and 0.1 mm
		// guard exactly. Only input localization/wet queries are reused.
		static bool Touches(const std::array<Point, 3>& triangle, Point a, Point b)
		{
			constexpr double guard = .0001;
			std::array<Point, 6> axes{{{1,0}, {0,1}, {0,0}, {0,0}, {0,0}, {-(b-a).y,(b-a).x}}};
			for (unsigned i = 0; i < 3; ++i)
			{
				const auto e = triangle[(i + 1) % 3] - triangle[i];
				axes[2 + i] = {-e.y, e.x};
			}
			for (auto axis : axes)
			{
				const double length = glm::length(axis);
				if (length < 1e-15)
					continue;
				axis /= length;
				double low = glm::dot(triangle[0], axis), high = low;
				for (auto p : triangle)
				{
					low = std::min(low, glm::dot(p, axis));
					high = std::max(high, glm::dot(p, axis));
				}
				const double x = glm::dot(a, axis), y = glm::dot(b, axis);
				if (std::max(x, y) < low - guard || std::min(x, y) > high + guard)
					return false;
			}
			return true;
		}
	};
}
