// Detached contour validation and triangulation. No scene or renderer storage
// is read or written; independent bodies may be prepared on separate workers.
#include "Water/WaterBoundary.h"
#include "External/assimp/contrib/earcut-hpp/earcut.hpp"
#include <glm/geometric.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace TerraEngine::Water
{
	namespace
	{
		using Point = glm::dvec2;
		struct PredicateAmbiguity {};
		enum class Location { Outside, Inside, Edge };
		bool Finite(Point p) noexcept { return std::isfinite(p.x) && std::isfinite(p.y); }
		bool SupportedCoordinate(double x) noexcept
		{
			return std::isfinite(x) && std::abs(x) <= kMaximumWaterBoundaryCoordinateMetres;
		}
		// Error-free addition retains roundoff as a separate expansion term.
		// The bounded domain prevents overflow. A genuinely underflow-ambiguous
		// exact fallback rejects the candidate instead of inventing an edge sign.
		std::array<double, 2> Sum(double a, double b) noexcept
		{
			const double head = a + b, tail = head - a;
			return {head, (a - (head - tail)) + (b - tail)};
		}
		struct Expansion
		{
			std::array<double, 64> terms{};
			std::size_t count = 0;
			void Add(double value) noexcept
			{
				std::array<double, 64> next{};
				std::size_t size = 0;
				for(std::size_t i = 0; i < count; ++i)
				{
					const auto sum = Sum(value, terms[i]);
					if(sum[1] != 0.0) next[size++] = sum[1];
					value = sum[0];
				}
				if(value != 0.0 || size == 0) next[size++] = value;
				terms = next; count = size;
			}
			void Product(double a, double b, double sign)
			{
				const double product = a * b;
				if(a != 0.0 && b != 0.0 && !std::isnormal(product)) throw PredicateAmbiguity{};
				Add(sign * std::fma(a, b, -product)); Add(sign * product);
			}
		};
		int Orient(Point a, Point b, Point c)
		{
			const auto x = Sum(a.x, -c.x), y = Sum(a.y, -c.y);
			const auto u = Sum(b.x, -c.x), v = Sum(b.y, -c.y);
			const double left = x[0] * v[0], right = y[0] * u[0], det = left - right;
			const double error = 16.0 * std::numeric_limits<double>::epsilon() * (std::abs(left) + std::abs(right));
			if(std::abs(det) > error && (std::isnormal(left) || x[0] == 0.0 || v[0] == 0.0)
				&& (std::isnormal(right) || y[0] == 0.0 || u[0] == 0.0)) return det > 0.0 ? 1 : -1;
			Expansion exact;
			for(double xx : x) for(double vv : v) exact.Product(xx, vv, 1.0);
			for(double yy : y) for(double uu : u) exact.Product(yy, uu, -1.0);
			const double sign = exact.terms[exact.count - 1];
			return sign > 0.0 ? 1 : (sign < 0.0 ? -1 : 0);
		}
		bool OnSegment(Point a, Point b, Point p)
		{
			return Orient(a, b, p) == 0 && p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x)
				&& p.y >= std::min(a.y, b.y) && p.y <= std::max(a.y, b.y);
		}
		bool Intersects(Point a, Point b, Point c, Point d)
		{
			const int p = Orient(a, b, c), q = Orient(a, b, d), r = Orient(c, d, a), s = Orient(c, d, b);
			return (p * q < 0 && r * s < 0) || (p == 0 && OnSegment(a, b, c))
				|| (q == 0 && OnSegment(a, b, d)) || (r == 0 && OnSegment(c, d, a)) || (s == 0 && OnSegment(c, d, b));
		}
		Location Locate(const WaterRing& ring, Point p)
		{
			int winding = 0;
			for(std::size_t i = 0; i < ring.vertices.size(); ++i)
			{
				const auto a = ring.vertices[i], b = ring.vertices[(i + 1) % ring.vertices.size()];
				if(OnSegment(a, b, p)) return Location::Edge;
				if(a.y <= p.y && b.y > p.y && Orient(a, b, p) > 0) ++winding;
				if(a.y > p.y && b.y <= p.y && Orient(a, b, p) < 0) --winding;
			}
			return winding ? Location::Inside : Location::Outside;
		}
		double Area(const WaterRing& ring) noexcept
		{
			// Translating to the first vertex avoids subtracting large world-like
			// products for a small pool situated far from its owner origin.
			const auto origin = ring.vertices.front(); double sum = 0.0, correction = 0.0;
			for(std::size_t i = 1; i + 1 < ring.vertices.size(); ++i)
			{
				const auto a = ring.vertices[i] - origin, b = ring.vertices[i + 1] - origin;
				const double term = std::fma(a.x, b.y, -a.y * b.x) - correction;
				const double next = sum + term; correction = (next - sum) - term; sum = next;
			}
			return sum * 0.5;
		}
		bool RingsIntersect(const WaterRing& a, const WaterRing& b)
		{
			for(std::size_t i = 0; i < a.vertices.size(); ++i)
				for(std::size_t j = 0; j < b.vertices.size(); ++j)
					if(Intersects(a.vertices[i], a.vertices[(i + 1) % a.vertices.size()], b.vertices[j], b.vertices[(j + 1) % b.vertices.size()])) return true;
			return false;
		}
		WaterGeometryReason ValidateRing(const WaterRing& ring, std::size_t& edge)
		{
			const auto n = ring.vertices.size();
			if(n < 3) return WaterGeometryReason::InvalidRing;
			for(std::size_t i = 0; i < n; ++i)
			{
				edge = i; const auto p = ring.vertices[i];
				if(!Finite(p)) return WaterGeometryReason::NonFiniteValue;
				if(!SupportedCoordinate(p.x) || !SupportedCoordinate(p.y)) return WaterGeometryReason::CoordinateRange;
			}
			for(std::size_t i = 0; i < n; ++i)
			{
				edge = i; const auto a = ring.vertices[i], b = ring.vertices[(i + 1) % n], c = ring.vertices[(i + 2) % n];
				if(!Finite(a)) return WaterGeometryReason::NonFiniteValue;
				if(!SupportedCoordinate(a.x) || !SupportedCoordinate(a.y)) return WaterGeometryReason::CoordinateRange;
				if(std::hypot(b.x - a.x, b.y - a.y) < kMinimumWaterBoundaryEdgeMetres) return WaterGeometryReason::DegenerateEdge;
				// Consecutive collinear forward vertices are valid. A reversal
				// overlaps adjacent edges and must not survive the adjacency skip.
				if(Orient(a, b, c) == 0 && glm::dot(b - a, c - b) < 0.0) return WaterGeometryReason::SelfIntersection;
				for(std::size_t j = i + 1; j < n; ++j)
				{
					if(j == i + 1 || (i == 0 && j == n - 1)) continue;
					if(Intersects(a, b, ring.vertices[j], ring.vertices[(j + 1) % n])) return WaterGeometryReason::SelfIntersection;
				}
			}
			return std::abs(Area(ring)) > 0.0 ? WaterGeometryReason::None : WaterGeometryReason::DegenerateArea;
		}
		bool WetLocal(const WaterPreparedBoundary& boundary, Point p)
		{
			if(Locate(boundary.outer, p) == Location::Outside) return false;
			for(const auto& hole : boundary.cutouts) if(Locate(hole, p) != Location::Outside) return false;
			return true;
		}
		int CompareAxis(std::int64_t ac, double ao, std::int64_t bc, double bo) noexcept
		{
			return ac < bc ? -1 : (ac > bc ? 1 : (ao < bo ? -1 : (ao > bo ? 1 : 0)));
		}
	}

	WaterBoundaryPreparationResult PrepareWaterBoundary(const WaterBoundaryInput& input, const Scene::WorldPosition& anchor)
	{
		WaterBoundaryPreparationResult result;
		try
		{
			auto fail = [&](WaterGeometryReason reason) { result.reason = reason; result.boundary.reset(); return result; };
			if(!Finite(input.poolSizeMetres) || !std::isfinite(input.yawRadians) || !std::isfinite(input.waterlineMetres) || !std::isfinite(input.bottomDepthMetres)) return fail(WaterGeometryReason::NonFiniteValue);
			if(input.poolSizeMetres.x <= 0 || input.poolSizeMetres.y <= 0 || input.bottomDepthMetres <= 0) return fail(WaterGeometryReason::InvalidDimensions);
			if(input.cutouts.size() > kMaximumWaterBoundaryCutouts) return fail(WaterGeometryReason::InputLimit);
			std::size_t count = input.outer.vertices.empty() ? 4 : input.outer.vertices.size();
			if(count > kMaximumWaterBoundaryVertices) return fail(WaterGeometryReason::InputLimit);
			for(const auto& hole : input.cutouts) { if(hole.vertices.size() > kMaximumWaterBoundaryVertices - count) return fail(WaterGeometryReason::InputLimit); count += hole.vertices.size(); }
			const auto waterline = Scene::ApplyWorldDelta(anchor, {{}, {0.0, input.waterlineMetres, 0.0}});
			if(!waterline.Succeeded()) { result.worldError = waterline.error; return fail(WaterGeometryReason::WorldCoordinateFailure); }
			auto prepared = std::make_shared<WaterPreparedBoundary>();
			prepared->waterlineOrigin = waterline.position; prepared->bottomDepthMetres = input.bottomDepthMetres;
			prepared->outer = input.outer; prepared->cutouts = input.cutouts;
			if(prepared->outer.vertices.empty())
			{
				const auto half = input.poolSizeMetres * 0.5;
				prepared->outer.vertices = {{-half.x,-half.y},{half.x,-half.y},{half.x,half.y},{-half.x,half.y}};
			}
			const double cosine = std::cos(input.yawRadians), sine = std::sin(input.yawRadians);
			auto rotate = [&](WaterRing& ring) { for(auto& p : ring.vertices) p = {cosine * p.x + sine * p.y, -sine * p.x + cosine * p.y}; };
			rotate(prepared->outer); for(auto& hole : prepared->cutouts) rotate(hole);
			// Gameplay addresses contain the rounded canonical offset, not the
			// original mathematical local sum. Round-trip every yawed vertex
			// through that same representation before validating any topology.
			// This aligns both shoreline and cutout lines without widening them.
			for(std::size_t ringIndex = 0; ringIndex <= prepared->cutouts.size(); ++ringIndex)
			{
				auto& ring = ringIndex == 0 ? prepared->outer : prepared->cutouts[ringIndex - 1];
				result.offendingRing = ringIndex;
				for(std::size_t pointIndex = 0; pointIndex < ring.vertices.size(); ++pointIndex)
				{
					result.offendingEdge = pointIndex;
					auto& p = ring.vertices[pointIndex];
					if(!Finite(p)) return fail(WaterGeometryReason::NonFiniteValue);
					if(!SupportedCoordinate(p.x) || !SupportedCoordinate(p.y)) return fail(WaterGeometryReason::CoordinateRange);
					const auto canonical = Scene::ApplyWorldDelta(waterline.position, {{}, {p.x, 0.0, p.y}});
					if(!canonical.Succeeded()) { result.worldError = canonical.error; return fail(WaterGeometryReason::WorldCoordinateFailure); }
					const auto local = Scene::LocalizeWorldPosition(canonical.position, waterline.position,
						2.0 * kMaximumWaterBoundaryCoordinateMetres);
					if(!local.Succeeded()) { result.worldError = local.error; return fail(WaterGeometryReason::WorldCoordinateFailure); }
					p = {local.offsetMetres.x, local.offsetMetres.z};
				}
			}
			std::vector<const WaterRing*> rings{&prepared->outer}; for(const auto& hole : prepared->cutouts) rings.push_back(&hole);
			for(std::size_t i = 0; i < rings.size(); ++i)
			{
				result.offendingRing = i;
				const auto reason = ValidateRing(*rings[i], result.offendingEdge); if(reason != WaterGeometryReason::None) return fail(reason);
				if(i && (RingsIntersect(prepared->outer, *rings[i]) || Locate(prepared->outer, rings[i]->vertices.front()) != Location::Inside)) return fail(WaterGeometryReason::CutoutOutside);
				for(std::size_t j = 1; j < i; ++j)
					if(RingsIntersect(*rings[i], *rings[j]) || Locate(*rings[i], rings[j]->vertices.front()) != Location::Outside || Locate(*rings[j], rings[i]->vertices.front()) != Location::Outside) return fail(WaterGeometryReason::CutoutIntersection);
			}
			prepared->minimumMetres = prepared->maximumMetres = prepared->outer.vertices.front();
			for(auto p : prepared->outer.vertices) { prepared->minimumMetres = glm::min(prepared->minimumMetres, p); prepared->maximumMetres = glm::max(prepared->maximumMetres, p); }
			// Check complete conservative canonical bounds before publishing. A body
			// crossing the integer cell limit is rejected rather than partially wet.
			for(auto p : {prepared->minimumMetres, prepared->maximumMetres})
			{
				const auto corner = Scene::ApplyWorldDelta(waterline.position, {{}, {p.x, 0.0, p.y}});
				if(!corner.Succeeded()) { result.worldError = corner.error; return fail(WaterGeometryReason::WorldCoordinateFailure); }
			}
			const auto bottom = Scene::ApplyWorldDelta(waterline.position, {{}, {0.0, -input.bottomDepthMetres, 0.0}});
			if(!bottom.Succeeded()) { result.worldError = bottom.error; return fail(WaterGeometryReason::WorldCoordinateFailure); }
			std::vector<std::vector<std::array<double, 2>>> polygon; std::vector<Point> flat;
			double expectedArea = 0.0;
			for(std::size_t i = 0; i < rings.size(); ++i)
			{
				polygon.emplace_back();
				for(auto p : rings[i]->vertices) { polygon.back().push_back({p.x,p.y}); flat.push_back(p); }
				expectedArea += (i ? -1.0 : 1.0) * std::abs(Area(*rings[i]));
			}
			const auto indices = mapbox::earcut<std::uint32_t>(polygon);
			if(indices.empty() || indices.size() % 3 != 0 || !std::isfinite(expectedArea) || expectedArea <= 0.0) return fail(WaterGeometryReason::TriangulationFailure);
			double actualArea = 0.0;
			for(std::size_t i = 0; i < indices.size(); i += 3)
			{
				if(indices[i] >= flat.size() || indices[i+1] >= flat.size() || indices[i+2] >= flat.size()) return fail(WaterGeometryReason::TriangulationFailure);
				std::array<Point,3> triangle{flat[indices[i]],flat[indices[i+1]],flat[indices[i+2]]};
				const int orientation = Orient(triangle[0],triangle[1],triangle[2]);
				if(orientation == 0 || !WetLocal(*prepared,(triangle[0]+triangle[1]+triangle[2])/3.0)) return fail(WaterGeometryReason::TriangulationFailure);
				// In the XZ plane, negative signed winding has a +Y cross-product.
				if(orientation > 0) std::swap(triangle[1],triangle[2]);
				const auto a = triangle[1]-triangle[0], b = triangle[2]-triangle[0];
				const double area = std::abs(std::fma(a.x,b.y,-a.y*b.x)) * 0.5;
				if(!std::isfinite(area) || area <= 0.0) return fail(WaterGeometryReason::TriangulationFailure);
				actualArea += area; prepared->triangles.push_back(triangle);
			}
			const double tolerance = expectedArea * (1e-10 + static_cast<double>(count) * 64.0 * std::numeric_limits<double>::epsilon());
			if(!std::isfinite(actualArea) || std::abs(actualArea-expectedArea) > tolerance) return fail(WaterGeometryReason::TriangulationFailure);
			result.offendingRing = result.offendingEdge = 0; result.boundary = std::move(prepared); return result;
		}
		catch(const PredicateAmbiguity&) { result.reason = WaterGeometryReason::NumericallyAmbiguous; return result; }
	}

	WaterFootprintResult ClassifyWaterFootprint(const WaterPreparedBoundary& boundary, const Scene::WorldPosition& position) noexcept
	{
		WaterFootprintResult result;
		try
		{
			const auto point = Scene::NormalizeWorldPosition(position), origin = Scene::NormalizeWorldPosition(boundary.waterlineOrigin);
			if(!point.Succeeded() || !origin.Succeeded()) { result.reason = WaterGeometryReason::WorldCoordinateFailure; result.worldError = !point.Succeeded() ? point.error : origin.error; return result; }
			if(boundary.outer.vertices.size() < 3 || !Finite(boundary.minimumMetres) || !Finite(boundary.maximumMetres) || boundary.minimumMetres.x > boundary.maximumMetres.x || boundary.minimumMetres.y > boundary.maximumMetres.y) { result.reason = WaterGeometryReason::InvalidPreparedState; return result; }
			const auto low = Scene::ApplyWorldDelta(origin.position, {{}, {boundary.minimumMetres.x,0.0,boundary.minimumMetres.y}});
			const auto high = Scene::ApplyWorldDelta(origin.position, {{}, {boundary.maximumMetres.x,0.0,boundary.maximumMetres.y}});
			if(!low.Succeeded() || !high.Succeeded()) { result.reason = WaterGeometryReason::WorldCoordinateFailure; result.worldError = !low.Succeeded() ? low.error : high.error; return result; }
			const auto& p = point.position;
			// Compare exact cells before localization: distant valid positions can
			// be proved dry without overflowing a signed cell subtraction.
			if(CompareAxis(p.cell.x,p.offsetMetres.x,low.position.cell.x,low.position.offsetMetres.x)<0 || CompareAxis(p.cell.x,p.offsetMetres.x,high.position.cell.x,high.position.offsetMetres.x)>0
				|| CompareAxis(p.cell.z,p.offsetMetres.z,low.position.cell.z,low.position.offsetMetres.z)<0 || CompareAxis(p.cell.z,p.offsetMetres.z,high.position.cell.z,high.position.offsetMetres.z)>0) return result;
			auto horizontal = p; horizontal.cell.y = origin.position.cell.y; horizontal.offsetMetres.y = origin.position.offsetMetres.y;
			const double limit = std::max({std::abs(boundary.minimumMetres.x),std::abs(boundary.minimumMetres.y),std::abs(boundary.maximumMetres.x),std::abs(boundary.maximumMetres.y),1.0});
			const auto local = Scene::LocalizeWorldPosition(horizontal,origin.position,limit);
			if(!local.Succeeded()) { result.reason = WaterGeometryReason::WorldCoordinateFailure; result.worldError = local.error; return result; }
			result.wet = WetLocal(boundary,{local.offsetMetres.x,local.offsetMetres.z}); return result;
		}
		catch(const PredicateAmbiguity&) { result.reason = WaterGeometryReason::NumericallyAmbiguous; return result; }
	}

	bool ContainsWaterFootprintDisk(const WaterPreparedBoundary& boundary,const Scene::WorldPosition& center,double radius) noexcept
	{
		const auto wet=ClassifyWaterFootprint(boundary,center);
		const auto local=Scene::LocalizeWorldPosition(center,boundary.waterlineOrigin,kMaximumWaterBoundaryCoordinateMetres);
		if(!wet.Succeeded()||!wet.wet||!local.Succeeded()||!std::isfinite(radius)||radius<0)return false;
		const glm::dvec2 point{local.offsetMetres.x,local.offsetMetres.z};
		const double expanded=radius+128*std::numeric_limits<double>::epsilon()*std::max({1.0,std::abs(point.x),std::abs(point.y),radius});
		const auto clearOfRing=[&](const WaterRing& ring){
			if(ring.vertices.size()<3||ring.vertices.size()>kMaximumWaterBoundaryVertices)return false;
			for(std::size_t i=0;i<ring.vertices.size();++i){
				const auto start=ring.vertices[i],edge=ring.vertices[(i+1)%ring.vertices.size()]-start;
				const double lengthSquared=glm::dot(edge,edge);
				if(!std::isfinite(lengthSquared)||lengthSquared<=0)return false;
				// The closest point on each finite edge must lie beyond the disk.
				const double along=std::clamp(glm::dot(point-start,edge)/lengthSquared,0.0,1.0);
				const auto delta=point-(start+edge*along);
				const double distanceSquared=glm::dot(delta,delta);
				if(!std::isfinite(distanceSquared)||distanceSquared<=expanded*expanded)return false;
			}
			return true;
		};
		return clearOfRing(boundary.outer)&&boundary.cutouts.size()<=kMaximumWaterBoundaryCutouts
			&&std::all_of(boundary.cutouts.begin(),boundary.cutouts.end(),clearOfRing);
	}
}
