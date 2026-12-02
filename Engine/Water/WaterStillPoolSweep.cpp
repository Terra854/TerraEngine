#include "WaterStillPoolSweep.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	WaterPoolSweepResult SweepWaterStillPoolLinearPath(const WaterPreparedBoundary& boundary,const WaterPoolLinearPath& input)
	{
		WaterPoolSweepResult result;
		if(!std::isfinite(input.halfThicknessMetres)||input.halfThicknessMetres<=0||!input.maximumIntervals||input.maximumIntervals>8192
			||!std::isfinite(boundary.bottomDepthMetres)||boundary.bottomDepthMetres<=0||boundary.outer.vertices.size()<3||boundary.cutouts.size()>64)return result;
		const auto from=Scene::LocalizeWorldPosition(input.from,boundary.waterlineOrigin,1e6),to=Scene::LocalizeWorldPosition(input.to,boundary.waterlineOrigin,1e6);
		if(!from.Succeeded()||!to.Succeeded()){result.reason=WaterPoolSweepReason::CoordinateFailure;return result;}
		const auto origin=from.offsetMetres,delta=to.offsetMetres-origin;
		const glm::dvec2 p{origin.x,origin.z},direction{delta.x,delta.z};
		const auto cross=[](glm::dvec2 a,glm::dvec2 b){return a.x*b.y-a.y*b.x;};
		std::vector<double> cuts{0,1};
		WaterPoolSweepReason failure=WaterPoolSweepReason::Complete;
		std::size_t vertices=0;
		const auto add=[&](double fraction) {
			if(std::isfinite(fraction)&&fraction>=0&&fraction<=1)cuts.push_back(fraction);
		};
		const auto ring=[&](const WaterRing& ring) {
			vertices+=ring.vertices.size();
			if(vertices>kMaximumWaterBoundaryVertices||ring.vertices.size()<3){failure=WaterPoolSweepReason::Invalid;return;}
			for(std::size_t i=0;i<ring.vertices.size();++i) {
				const auto a=ring.vertices[i],b=ring.vertices[(i+1)%ring.vertices.size()],edge=b-a,relative=a-p;
				if(!std::isfinite(a.x)||!std::isfinite(a.y)||!std::isfinite(b.x)||!std::isfinite(b.y)) {failure=WaterPoolSweepReason::Invalid;return;}
				const double denominator=cross(direction,edge);
				const double tolerance=64*std::numeric_limits<double>::epsilon()*(std::abs(direction.x*edge.y)+std::abs(direction.y*edge.x)+1);
				if(std::abs(denominator)<=tolerance) {
					const double side=cross(p-a,edge);
					const double sideTolerance=64*std::numeric_limits<double>::epsilon()*(std::abs((p.x-a.x)*edge.y)+std::abs((p.y-a.y)*edge.x)+1);
					if(std::abs(side)<=sideTolerance) {
						// Any overlapping collinear extent is a boundary-skimming path,
						// not authority to guess which floating-point side is wet.
						const auto end=p+direction;
						if(std::max(std::min(p.x,end.x),std::min(a.x,b.x))<=std::min(std::max(p.x,end.x),std::max(a.x,b.x))
							&&std::max(std::min(p.y,end.y),std::min(a.y,b.y))<=std::min(std::max(p.y,end.y),std::max(a.y,b.y)))
						{failure=WaterPoolSweepReason::UnsupportedSkimming;return;}
					}
					if(denominator!=0){failure=WaterPoolSweepReason::NumericallyAmbiguous;return;}
					continue;
				}
				const double t=cross(relative,edge)/denominator,u=cross(relative,direction)/denominator;
				if(t>=0&&t<=1&&u>=0&&u<=1)add(t);
			}
		};
		ring(boundary.outer);
		for(const auto& cutout:boundary.cutouts)if(failure==WaterPoolSweepReason::Complete)ring(cutout);
		if(failure!=WaterPoolSweepReason::Complete){result.reason=failure;return result;}
		if(delta.y!=0)for(const double plane:{-boundary.bottomDepthMetres-input.halfThicknessMetres,
			-boundary.bottomDepthMetres+input.halfThicknessMetres,-input.halfThicknessMetres,input.halfThicknessMetres})add((plane-origin.y)/delta.y);
		std::sort(cuts.begin(),cuts.end());
		cuts.erase(std::unique(cuts.begin(),cuts.end()),cuts.end());
		if(cuts.size()-1>input.maximumIntervals){result.reason=WaterPoolSweepReason::Capacity;return result;}
		std::vector<WaterPoolSweepInterval> intervals;
		std::vector<WaterPoolSweepCrossing> crossings;
		const auto classify=[&](double fraction,bool& wet,double& submerged) {
			const auto point=origin+delta*fraction;
			const auto canonical=Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},point});
			if(!canonical.Succeeded())return false;
			const auto footprint=ClassifyWaterFootprint(boundary,canonical.position);
			if(!footprint.Succeeded())return false;
			const double top=std::min(point.y+input.halfThicknessMetres,0.0),bottom=std::max(point.y-input.halfThicknessMetres,-boundary.bottomDepthMetres);
			submerged=std::clamp((top-bottom)/(2*input.halfThicknessMetres),0.0,1.0);
			wet=footprint.wet&&submerged>0;
			if(!wet)submerged=0;
			return true;
		};
		double fraction=0;
		if(!classify(0,result.startsWet,fraction)||!classify(1,result.endsWet,fraction)){result.reason=WaterPoolSweepReason::CoordinateFailure;return result;}
		for(std::size_t i=0;i+1<cuts.size();++i) {
			const double begin=cuts[i],end=cuts[i+1],mid=begin+(end-begin)*.5;
			if(mid==begin||mid==end){result.reason=WaterPoolSweepReason::NumericallyAmbiguous;return result;}
			bool wet=false;double submerged=0;
			if(!classify(mid,wet,submerged)){result.reason=WaterPoolSweepReason::CoordinateFailure;return result;}
			if(wet) {
				// The real finite-pool conservative segment kernel cross-checks
				// each partition interior. Endpoints are intentionally inside it.
				const auto a=origin+delta*(begin+(end-begin)*.25),b=origin+delta*(begin+(end-begin)*.75);
				if(!WaterPoolSegmentStaysWet(boundary,{a.x,a.z},{b.x,b.z})) {result.reason=WaterPoolSweepReason::NumericallyAmbiguous;return result;}
			}
			if(!intervals.empty()&&intervals.back().wet!=wet) {
				const auto point=Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},origin+delta*begin});
				if(!point.Succeeded()){result.reason=WaterPoolSweepReason::CoordinateFailure;return result;}
				crossings.push_back({begin,wet,point.position});
			}
			intervals.push_back({begin,end,wet,submerged});
		}
		for(std::size_t i=1;i+1<cuts.size();++i) {
			bool atCut=false;double submerged=0;
			if(!classify(cuts[i],atCut,submerged)){result.reason=WaterPoolSweepReason::CoordinateFailure;return result;}
			// A vertex tangent can have a different exact edge ownership for
			// one instant while both open intervals agree. Reject it explicitly;
			// interval sampling must not erase an outer-edge wet or cutout dry touch.
			if(intervals[i-1].wet==intervals[i].wet&&atCut!=intervals[i].wet)
			{result.reason=WaterPoolSweepReason::UnsupportedSkimming;return result;}
		}
		result.intervals=std::move(intervals);result.crossings=std::move(crossings);result.reason=WaterPoolSweepReason::Complete;
		return result;
	}
}
