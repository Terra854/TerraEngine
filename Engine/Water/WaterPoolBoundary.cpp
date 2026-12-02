#include "Water/WaterPoolBoundary.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	WaterPoolBoundaryResult PreparePoolBoundary(const WaterBoundaryInput& input,const Scene::WorldPosition& anchor,
		std::shared_ptr<const WaterPoolFootprintOverride> footprint)
	{
		WaterPoolBoundaryResult result;
		if(footprint && (footprint->identity.assetId == EMPTY_UUID || !footprint->identity.generation || footprint->outer.vertices.empty()))
		{ result.geometry.reason=WaterGeometryReason::InvalidPreparedState; return result; }
		// Reject oversized copied packets before materializing an effective draft.
		const auto& outer=footprint ? footprint->outer : input.outer;
		const auto& cutouts=footprint ? footprint->cutouts : input.cutouts;
		std::size_t count=outer.vertices.empty() ? 4 : outer.vertices.size();
		if(count>kMaximumWaterBoundaryVertices||cutouts.size()>kMaximumWaterBoundaryCutouts)
		{ result.geometry.reason=WaterGeometryReason::InputLimit;return result; }
		for(const auto& hole:cutouts)
		{
			if(hole.vertices.size()>kMaximumWaterBoundaryVertices-count)
			{ result.geometry.reason=WaterGeometryReason::InputLimit;return result; }
			count+=hole.vertices.size();
		}
		auto effective=input;
		if(footprint) { effective.outer=footprint->outer;effective.cutouts=footprint->cutouts; }
		result.geometry=PrepareWaterBoundary(effective,anchor);
		if(result.geometry.Succeeded()) result.retainedFootprint=std::move(footprint);
		return result;
	}
	namespace
	{
		// This is a conservative discretization test, not a second wet predicate.
		// The authoritative endpoint mask/query always calls ClassifyWaterFootprint.
		int Side(glm::dvec2 a,glm::dvec2 b,glm::dvec2 p) noexcept
		{
			const auto u=b-a,v=p-a;
			const double left=u.x*v.y,right=u.y*v.x,det=left-right;
			const double bound=16.0*std::numeric_limits<double>::epsilon()*(std::abs(left)+std::abs(right));
			if(std::abs(det)<=bound) return 0; // Uncertain/collinear blocks a grid face.
			return det>0 ? 1 : -1;
		}
		bool Between(glm::dvec2 a,glm::dvec2 b,glm::dvec2 p) noexcept
		{ return p.x>=std::min(a.x,b.x)&&p.x<=std::max(a.x,b.x)&&p.y>=std::min(a.y,b.y)&&p.y<=std::max(a.y,b.y); }
		bool Hits(glm::dvec2 a,glm::dvec2 b,glm::dvec2 c,glm::dvec2 d) noexcept
		{
			if(std::max(a.x,b.x)<std::min(c.x,d.x)||std::max(c.x,d.x)<std::min(a.x,b.x)||std::max(a.y,b.y)<std::min(c.y,d.y)||std::max(c.y,d.y)<std::min(a.y,b.y)) return false;
			const int ac=Side(a,b,c),ad=Side(a,b,d),ca=Side(c,d,a),cb=Side(c,d,b);
			// A connection may start/end exactly at an outer wet edge. Interior
			// grazing and overlap remain blocked, even at a concave vertex.
			if(ca==0&&Between(c,d,a)&&cb!=0) return false;
			if(cb==0&&Between(c,d,b)&&ca!=0) return false;
			return ac*ad<=0&&ca*cb<=0;
		}
	}
	bool WaterPoolSegmentStaysWet(const WaterPreparedBoundary& boundary,glm::dvec2 a,glm::dvec2 b) noexcept
	{
		const auto ringHits=[&](const WaterRing& ring) {
			for(std::size_t i=0;i<ring.vertices.size();++i)
				if(Hits(a,b,ring.vertices[i],ring.vertices[(i+1)%ring.vertices.size()])) return true;
			return false;
		};
		if(ringHits(boundary.outer)) return false;
		for(const auto& hole:boundary.cutouts) if(ringHits(hole)) return false;
		return true;
	}
}
