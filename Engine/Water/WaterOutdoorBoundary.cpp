// One immutable indexed strip is the river's height/normal/current authority.
// Authoring may pre-tessellate a smooth curve into this bounded polyline; this
// kernel never labels straight spans as an independently evaluated spline.
#include "Water/WaterOutdoorBoundary.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	namespace
	{
		using Point=glm::dvec2;
		bool Finite(Point p) noexcept { return std::isfinite(p.x)&&std::isfinite(p.y); }
		bool Finite(glm::dvec3 p) noexcept { return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z); }
		double Length(glm::dvec3 p) noexcept { return std::hypot(p.x,p.y,p.z); }
		double Cross(Point a,Point b) noexcept { return std::fma(a.x,b.y,-a.y*b.x); }
		Point XZ(glm::dvec3 p) noexcept { return {p.x,p.z}; }
		int CompareY(const Scene::WorldPosition& a,const Scene::WorldPosition& b) noexcept
		{ return a.cell.y<b.cell.y ? -1 : (a.cell.y>b.cell.y ? 1 : (a.offsetMetres.y<b.offsetMetres.y ? -1 : (a.offsetMetres.y>b.offsetMetres.y ? 1 : 0))); }
	}
	WaterRiverInput MakeDefaultWaterRiverInput()
	{
		WaterRiverInput input;
		input.knots={{{-5,0},0,2,.5,1.5},{{5,0},0,2,.5,1.5}};
		return input;
	}
	WaterRiverPreparationResult PrepareWaterRiver(const WaterRiverInput& input,const Scene::WorldPosition& anchor)
	{
		WaterRiverPreparationResult result;
		if(input.knots.size()<2||input.knots.size()>kMaximumWaterRiverKnots) { result.reason=WaterRiverReason::InputLimit;return result; }
		if(!std::isfinite(input.maximumMiterRatio)||input.maximumMiterRatio<1||input.maximumMiterRatio>16) { result.reason=WaterRiverReason::InvalidValue;return result; }
		const auto normalized=Scene::NormalizeWorldPosition(anchor);
		if(!normalized.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=normalized.error;return result; }
		auto river=std::make_shared<WaterPreparedRiver>();river->anchor=normalized.position;
		std::vector<glm::dvec3> centers,tangents;
		for(std::size_t i=0;i<input.knots.size();++i)
		{
			result.offendingKnot=i;const auto& knot=input.knots[i];
			if(!Finite(knot.positionMetres)||!std::isfinite(knot.elevationMetres)||!std::isfinite(knot.widthMetres)||!std::isfinite(knot.downstreamSpeedMetresPerSecond)||!std::isfinite(knot.bottomDepthMetres)
				||knot.widthMetres<kMinimumWaterBoundaryEdgeMetres||knot.downstreamSpeedMetresPerSecond<0||knot.bottomDepthMetres<=0
				||std::max({std::abs(knot.positionMetres.x),std::abs(knot.positionMetres.y),std::abs(knot.elevationMetres),knot.widthMetres})>kMaximumWaterBoundaryCoordinateMetres) { result.reason=WaterRiverReason::InvalidValue;return result; }
			const auto world=Scene::ApplyWorldDelta(river->anchor,{{},{knot.positionMetres.x,knot.elevationMetres,knot.positionMetres.y}});
			if(!world.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=world.error;return result; }
			const auto local=Scene::LocalizeWorldPosition(world.position,river->anchor,2*kMaximumWaterBoundaryCoordinateMetres);
			if(!local.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=local.error;return result; }
			centers.push_back(local.offsetMetres);
			const auto bottom=Scene::ApplyWorldDelta(world.position,{{},{0,-knot.bottomDepthMetres,0}});
			if(!bottom.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=bottom.error;return result; }
			if(i)
			{
				const auto delta=centers[i]-centers[i-1];
				if(glm::length(XZ(delta))<kMinimumWaterBoundaryEdgeMetres) { result.reason=WaterRiverReason::DegenerateSegment;return result; }
				tangents.push_back(delta/Length(delta));
			}
		}
		WaterBoundaryInput footprint;footprint.outer.vertices.resize(2*centers.size());
		// The footprint is horizontal and shares the strip's canonical origin.
		// Each bank vertex already stores its elevation relative to that origin.
		footprint.waterlineMetres = 0.0;
		footprint.bottomDepthMetres = input.knots.front().bottomDepthMetres;
		for(std::size_t i=0;i<centers.size();++i)
		{
			result.offendingKnot=i;
			const auto before=glm::normalize(XZ(tangents[i ? i-1 : 0])),after=glm::normalize(XZ(tangents[i+1<centers.size() ? i : tangents.size()-1]));
			const Point n0{-before.y,before.x},n1{-after.y,after.x};const double length=glm::length(n0+n1);
			if(!std::isfinite(length)||length==0) { result.reason=WaterRiverReason::MiterLimit;return result; }
			const auto normal=(n0+n1)/length;const double denominator=glm::dot(normal,n0);
			if(denominator<=0||1/denominator>input.maximumMiterRatio) { result.reason=WaterRiverReason::MiterLimit;return result; }
			const auto offset=normal*(input.knots[i].widthMetres*.5/denominator);
			footprint.outer.vertices[i]=XZ(centers[i])+offset;
			footprint.outer.vertices[2*centers.size()-1-i]=XZ(centers[i])-offset;
		}
		const auto boundary=PrepareWaterBoundary(footprint,river->anchor);
		if(!boundary.Succeeded()) { result.reason=WaterRiverReason::GeometryRejected;result.geometryReason=boundary.reason;result.worldError=boundary.worldError;return result; }
		river->footprint=boundary.boundary;
		for(std::size_t i=0;i<centers.size();++i)
		{
			glm::dvec3 tangent=tangents[i ? i-1 : 0];
			if(i&&i+1<centers.size()) { tangent+=tangents[i];const double length=Length(tangent);if(length==0) { result.reason=WaterRiverReason::MiterLimit;return result; }tangent/=length; }
			for(const auto point : {boundary.boundary->outer.vertices[i],boundary.boundary->outer.vertices[2*centers.size()-1-i]})
			{
				const auto world=Scene::ApplyWorldDelta(river->anchor,{{},{point.x,centers[i].y,point.y}});
				if(!world.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=world.error;return result; }
				const auto local=Scene::LocalizeWorldPosition(world.position,river->anchor,2*kMaximumWaterBoundaryCoordinateMetres);
				if(!local.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=local.error;return result; }
				river->vertices.push_back({{point.x,local.offsetMetres.y,point.y},tangent,input.knots[i].downstreamSpeedMetresPerSecond,input.knots[i].bottomDepthMetres});
			}
		}
		double stripArea=0,footprintArea=0;
		for(const auto& triangle:boundary.boundary->triangles) footprintArea+=std::abs(Cross(triangle[1]-triangle[0],triangle[2]-triangle[0]))*.5;
		for(std::size_t i=0;i+1<centers.size();++i)
		{
			const auto left=static_cast<std::uint32_t>(2*i),right=left+1,nextLeft=left+2,nextRight=left+3;
			for(const auto indices : {std::array{left,nextLeft,right},std::array{right,nextLeft,nextRight}})
			{
				WaterRiverTriangle triangle;triangle.vertices=indices;triangle.segmentIndex=static_cast<std::uint32_t>(i);
				const auto a=river->vertices[indices[0]].positionMetres,b=river->vertices[indices[1]].positionMetres,c=river->vertices[indices[2]].positionMetres;
				const double signedArea=Cross(XZ(b-a),XZ(c-a));
				if(!std::isfinite(signedArea)||signedArea>=0) { result.reason=WaterRiverReason::FoldedStrip;return result; }
				triangle.normal=glm::cross(b-a,c-a);const double normalLength=Length(triangle.normal);
				if(!Finite(triangle.normal)||normalLength==0) { result.reason=WaterRiverReason::NumericallyAmbiguous;return result; }triangle.normal/=normalLength;
				auto& projection=triangle.projectedFootprint;projection.waterlineOrigin=river->anchor;
				projection.outer.vertices={XZ(a),XZ(b),XZ(c)};
				projection.minimumMetres=glm::min(XZ(a),glm::min(XZ(b),XZ(c)));projection.maximumMetres=glm::max(XZ(a),glm::max(XZ(b),XZ(c)));
				stripArea+=-signedArea*.5;river->triangles.push_back(std::move(triangle));
			}
		}
		if(!std::isfinite(stripArea)||std::abs(stripArea-footprintArea)>footprintArea*1e-10) { result.reason=WaterRiverReason::FoldedStrip;return result; }
		result.offendingKnot=0;result.river=std::move(river);return result;
	}
	WaterRiverPreparationResult PrepareAuthoredWaterRiver(const WaterRiverInput& input,const WaterBoundaryInput& pose,const Scene::WorldPosition& owner)
	{
		WaterRiverPreparationResult failure;
		if(!std::isfinite(pose.yawRadians)||!std::isfinite(pose.waterlineMetres)) { failure.reason=WaterRiverReason::InvalidValue;return failure; }
		// Bound the copy before rotating. The real strip kernel remains the sole
		// topology/width/depth validator and canonical round-trip authority.
		if(input.knots.size()<2||input.knots.size()>kMaximumWaterRiverKnots) { failure.reason=WaterRiverReason::InputLimit;return failure; }
		const auto anchor=Scene::ApplyWorldDelta(owner,{{},{0,pose.waterlineMetres,0}});
		if(!anchor.Succeeded()) { failure.reason=WaterRiverReason::WorldCoordinateFailure;failure.worldError=anchor.error;return failure; }
		auto rotated=input;const double c=std::cos(pose.yawRadians),s=std::sin(pose.yawRadians);
		for(auto& knot:rotated.knots) { const auto p=knot.positionMetres;knot.positionMetres={c*p.x+s*p.y,-s*p.x+c*p.y}; }
		return PrepareWaterRiver(rotated,anchor.position);
	}
	WaterRiverSampleResult SampleWaterRiver(const WaterPreparedRiver& river,const Scene::WorldPosition& position,WaterSampleDomain domain) noexcept
	{
		WaterRiverSampleResult result;
		if(!river.footprint||river.vertices.size()<4||river.triangles.empty()||river.triangles.size()>2*(kMaximumWaterRiverKnots-1)||(domain!=WaterSampleDomain::Surface&&domain!=WaterSampleDomain::Volume)) { result.reason=WaterRiverReason::InvalidPreparedState;return result; }
		const auto normalized=Scene::NormalizeWorldPosition(position);
		if(!normalized.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=normalized.error;return result; }
		const auto wet=ClassifyWaterFootprint(*river.footprint,position);
		if(!wet.Succeeded()) { result.reason=wet.reason==WaterGeometryReason::WorldCoordinateFailure ? WaterRiverReason::WorldCoordinateFailure : WaterRiverReason::GeometryRejected;result.geometryReason=wet.reason;result.worldError=wet.worldError;return result; }if(!wet.wet) return result;
		auto horizontal=normalized.position;horizontal.cell.y=river.anchor.cell.y;horizontal.offsetMetres.y=river.anchor.offsetMetres.y;
		const auto local=Scene::LocalizeWorldPosition(horizontal,river.anchor,2*kMaximumWaterBoundaryCoordinateMetres);
		if(!local.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=local.error;return result; }
		const Point p{local.offsetMetres.x,local.offsetMetres.z};
		for(std::size_t index=0;index<river.triangles.size();++index)
		{
			const auto& triangle=river.triangles[index];
			const auto& bounds=triangle.projectedFootprint;
			// Local bounds cheaply reject unrelated segments before canonical tests.
			if(p.x<bounds.minimumMetres.x||p.x>bounds.maximumMetres.x||p.y<bounds.minimumMetres.y||p.y>bounds.maximumMetres.y) continue;
			const auto membership=ClassifyWaterFootprint(triangle.projectedFootprint,position);
			if(!membership.Succeeded()) { result.reason=WaterRiverReason::NumericallyAmbiguous;result.worldError=membership.worldError;return result; }if(!membership.wet) continue;
			for(auto vertex:triangle.vertices) if(vertex>=river.vertices.size()) { result.reason=WaterRiverReason::InvalidPreparedState;return result; }
			const auto& a=river.vertices[triangle.vertices[0]];const auto& b=river.vertices[triangle.vertices[1]];const auto& c=river.vertices[triangle.vertices[2]];
			const auto u=XZ(b.positionMetres-a.positionMetres),v=XZ(c.positionMetres-a.positionMetres),q=p-XZ(a.positionMetres);const double denominator=Cross(u,v);
			if(!std::isfinite(denominator)||denominator==0) { result.reason=WaterRiverReason::NumericallyAmbiguous;return result; }
			std::array<double,3> w{0,Cross(q,v)/denominator,Cross(u,q)/denominator};w[0]=1-w[1]-w[2];
			// Membership already used exact prepared predicates. Clamp only a
			// bounded arithmetic roundoff in the subsequent interpolation weights.
			const double error=128*std::numeric_limits<double>::epsilon()*(1+(std::abs(u.x*v.y)+std::abs(u.y*v.x))/std::abs(denominator));
			if(!std::isfinite(error)||error>1e-6) { result.reason=WaterRiverReason::NumericallyAmbiguous;return result; }
			double total=0;for(auto& weight:w) { if(!std::isfinite(weight)||weight < -error||weight>1+error) { result.reason=WaterRiverReason::NumericallyAmbiguous;return result; }weight=std::clamp(weight,0.0,1.0);total+=weight; }for(auto& weight:w) weight/=total;
			const double elevation=w[0]*a.positionMetres.y+w[1]*b.positionMetres.y+w[2]*c.positionMetres.y;
			auto surface=normalized.position;const auto y=Scene::ApplyWorldDelta(river.anchor,{{},{0,elevation,0}});
			if(!y.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=y.error;return result; }surface.cell.y=y.position.cell.y;surface.offsetMetres.y=y.position.offsetMetres.y;
			const double depth=w[0]*a.bottomDepthMetres+w[1]*b.bottomDepthMetres+w[2]*c.bottomDepthMetres;
			if(!std::isfinite(depth)||depth<=0||!std::isfinite(elevation)) { result.reason=WaterRiverReason::InvalidPreparedState;return result; }
			const auto bottom=Scene::ApplyWorldDelta(surface,{{},{0,-depth,0}});
			if(!bottom.Succeeded()) { result.reason=WaterRiverReason::WorldCoordinateFailure;result.worldError=bottom.error;return result; }
			if(CompareY(normalized.position,bottom.position)<0||(domain==WaterSampleDomain::Volume&&CompareY(normalized.position,surface)>0)) return result;
			auto tangent=w[0]*a.downstreamTangent+w[1]*b.downstreamTangent+w[2]*c.downstreamTangent;tangent-=triangle.normal*glm::dot(tangent,triangle.normal);const double length=Length(tangent);
			if(!Finite(tangent)||length==0) { result.reason=WaterRiverReason::NumericallyAmbiguous;return result; }tangent/=length;
			result.sample.wet=true;result.sample.triangleIndex=static_cast<std::uint32_t>(index);result.sample.surfacePosition=surface;result.sample.normal=triangle.normal;
			result.sample.downstreamTangent=tangent;result.sample.speedMetresPerSecond=w[0]*a.speedMetresPerSecond+w[1]*b.speedMetresPerSecond+w[2]*c.speedMetresPerSecond;
			result.sample.meanCurrentMetresPerSecond=tangent*result.sample.speedMetresPerSecond;result.sample.bottomDepthMetres=depth;return result;
		}
		result.reason=WaterRiverReason::NumericallyAmbiguous;return result;
	}
}
