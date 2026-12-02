#include "Renderer/RHI/Vulkan/VulkanWaterOceanShape.h"
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Renderer::Vulkan
{
	static OceanNativeShapeResult PrepareOceanShape(std::shared_ptr<const Water::WaterSurfaceState> state,std::shared_ptr<const Water::WaterPreparedBody> body,const Scene::WorldPosition& reference,bool surfaceOnly,double maximumSegment,double coordinateBound)
	{
		OceanNativeShapeResult result;
		if(!state||!body||!body->enabled||!Water::MatchesWaterOutdoorBody(*body)||body->outdoor->preset!=Water::WaterPreset::Ocean
			||!state->publicationRevision||!state->time.epoch||!std::isfinite(state->time.seconds)||state->time.seconds<0||body->identity.sceneGeneration!=state->sceneGeneration
			||std::find(state->bodies.begin(),state->bodies.end(),body)==state->bodies.end()) {result.reason=OceanShapeReason::StaleOwner;return result;}
		if(surfaceOnly&&body->outdoor->waveField){const auto& field=*body->outdoor->waveField;if(field.identity!=body->identity||field.componentGeneration!=body->componentGeneration||field.transformRevision!=body->transformRevision||!std::isfinite(field.maximumDisplacementMetres)||field.maximumDisplacementMetres<0){result.reason=OceanShapeReason::StaleOwner;return result;}}
		if(!surfaceOnly&&body->outdoor->shoreDepth) {result.reason=OceanShapeReason::UnsupportedSampledDepth;return result;}
		if(surfaceOnly&&(!std::isfinite(maximumSegment)||maximumSegment<=0||maximumSegment>200000||!std::isfinite(coordinateBound)||coordinateBound<=0||coordinateBound>200000)){result.reason=OceanShapeReason::UnsafeLocalRange;return result;}
		auto shape=std::make_shared<OceanNativeShape>();shape->surfaceOnly=surfaceOnly;shape->maximumSegmentMetres=maximumSegment;shape->maximumLocalCoordinateMetres=coordinateBound;shape->queryRadiusMetres=coordinateBound+(surfaceOnly?maximumSegment:0);shape->state=std::move(state);shape->body=std::move(body);shape->reference=reference;
		const auto normalized=Scene::NormalizeWorldPosition(reference);
		if(!normalized.Succeeded()||normalized.position!=reference) {result.reason=OceanShapeReason::WorldCoordinateFailure;result.worldError=normalized.error;return result;}
		shape->seaPosition=reference;const auto& sea=shape->body->outdoor->ocean->seaLevel;
		shape->seaPosition.cell.y=sea.cell.y;shape->seaPosition.offsetMetres.y=sea.offsetMetres.y;
		double depth=shape->body->outdoor->uniformBottomDepthMetres;
		if (surfaceOnly && shape->body->outdoor->shoreDepth)
		{
			// The prepared field records a conservative depth bound once at
			// cook time. Building view optics does not walk the entire grid.
			shape->approximationFlags |= 2u;
			depth = std::max(depth, shape->body->outdoor->shoreDepth->maximumCoveredDepthMetres);
		}
		if(surfaceOnly&&depth>2*Scene::kTransformSpaceMaximumRelativeRadiusMetres+maximumSegment){depth=2*Scene::kTransformSpaceMaximumRelativeRadiusMetres+maximumSegment;shape->approximationFlags|=4u;}
		if(!std::isfinite(depth)||depth<=0) {result.reason=OceanShapeReason::InvalidDepth;return result;}
		const auto bottom=Scene::ApplyWorldDelta(shape->seaPosition,{{},{0,-depth,0}});
		if(!bottom.Succeeded()) {result.reason=OceanShapeReason::WorldCoordinateFailure;result.worldError=bottom.error;return result;}
		shape->bottomPosition=bottom.position;
		const auto localSea=Scene::LocalizeWorldPosition(shape->seaPosition,reference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
		const auto localBottom=Scene::LocalizeWorldPosition(shape->bottomPosition,reference,surfaceOnly?std::nextafter(depth+Scene::kTransformSpaceMaximumRelativeRadiusMetres,std::numeric_limits<double>::infinity()):Scene::kTransformSpaceMaximumRelativeRadiusMetres);
		if(!localSea.Succeeded()||!localBottom.Succeeded()) {result.reason=OceanShapeReason::UnsafeLocalRange;result.worldError=!localSea.Succeeded()?localSea.error:localBottom.error;return result;}
		shape->seaLocalMetres=localSea.offsetMetres.y;shape->bottomLocalMetres=localBottom.offsetMetres.y;
		shape->seaLocalY=float(shape->seaLocalMetres);shape->bottomLocalY=float(shape->bottomLocalMetres);
		if(!(shape->bottomLocalY<shape->seaLocalY)) {result.reason=OceanShapeReason::InvalidDepth;return result;}
		const auto& exclusions=shape->body->outdoor->ocean->exclusions;
		if(exclusions.size()>8) {result.reason=OceanShapeReason::ExclusionBudget;return result;}
		for(const auto& region:exclusions)
		{
			if(!region||!region->cutouts.empty()||region->outer.vertices.size()!=4) {result.reason=OceanShapeReason::ExclusionShapeUnsupported;return result;}
			// This fast exact-coordinate lane is intentionally narrow. General
			// rotated/fractional canonical rings need the actual FP64 pipeline and
			// bound packet; a capability bool must never silently enable them.
			if(!surfaceOnly&&(reference.offsetMetres.x!=0||reference.offsetMetres.z!=0)) {result.reason=OceanShapeReason::RequiresQualifiedFp64Coverage;return result;}
			if(surfaceOnly){const auto lowWorld=Scene::ApplyWorldDelta(region->waterlineOrigin,{{},{region->minimumMetres.x,0,region->minimumMetres.y}}),highWorld=Scene::ApplyWorldDelta(region->waterlineOrigin,{{},{region->maximumMetres.x,0,region->maximumMetres.y}});
				const float queryScale=float(shape->queryRadiusMetres);const double queryGuard=16*(double(std::nextafter(queryScale,std::numeric_limits<float>::infinity()))-queryScale)+32*std::numeric_limits<double>::epsilon()*(4*Water::kMaximumWaterBoundaryCoordinateMetres+shape->queryRadiusMetres+2*Scene::kWorldCellEdgeMetres);
				const auto queryLow=Scene::ApplyWorldDelta(reference,{{},{-shape->queryRadiusMetres-queryGuard,0,-shape->queryRadiusMetres-queryGuard}}),queryHigh=Scene::ApplyWorldDelta(reference,{{},{shape->queryRadiusMetres+queryGuard,0,shape->queryRadiusMetres+queryGuard}});
				if(!lowWorld.Succeeded()||!highWorld.Succeeded()||!queryLow.Succeeded()||!queryHigh.Succeeded()){result.reason=OceanShapeReason::WorldCoordinateFailure;return result;}
				const auto less=[](std::int64_t a,double x,std::int64_t b,double y){return a<b||(a==b&&x<y);};
				if(less(highWorld.position.cell.x,highWorld.position.offsetMetres.x,queryLow.position.cell.x,queryLow.position.offsetMetres.x)||less(queryHigh.position.cell.x,queryHigh.position.offsetMetres.x,lowWorld.position.cell.x,lowWorld.position.offsetMetres.x)||less(highWorld.position.cell.z,highWorld.position.offsetMetres.z,queryLow.position.cell.z,queryLow.position.offsetMetres.z)||less(queryHigh.position.cell.z,queryHigh.position.offsetMetres.z,lowWorld.position.cell.z,lowWorld.position.offsetMetres.z)){shape->approximationFlags|=8u;continue;}}
			glm::dvec2 low=region->minimumMetres,high=region->maximumMetres;
			std::uint32_t mask=0;
			for(std::size_t i=0;i<4;++i)
			{
				const auto a=region->outer.vertices[i],b=region->outer.vertices[(i+1)%4];
				if((a.x!=b.x&&a.y!=b.y)||(a.x!=low.x&&a.x!=high.x)||(a.y!=low.y&&a.y!=high.y)) {result.reason=OceanShapeReason::ExclusionShapeUnsupported;return result;}
				mask|=1u<<((a.x==high.x?1u:0u)+(a.y==high.y?2u:0u));
			}
			if(mask!=15u) {result.reason=OceanShapeReason::ExclusionShapeUnsupported;return result;}
			WaterDraft::Float4 rectangle{};
			for(int corner=0;corner<2;++corner)
			{
				const auto p=corner?high:low;const auto world=Scene::ApplyWorldDelta(region->waterlineOrigin,{{},{p.x,0,p.y}});
				if(!world.Succeeded()) {result.reason=OceanShapeReason::WorldCoordinateFailure;result.worldError=world.error;return result;}
				auto horizontal=world.position;horizontal.cell.y=reference.cell.y;horizontal.offsetMetres.y=reference.offsetMetres.y;
				const auto local=Scene::LocalizeWorldPosition(horizontal,reference,surfaceOnly?4*Water::kMaximumWaterBoundaryCoordinateMetres+shape->queryRadiusMetres:Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				if(!local.Succeeded()) {result.reason=OceanShapeReason::UnsafeLocalRange;result.worldError=local.error;return result;}
				if(!surfaceOnly&&(double(float(local.offsetMetres.x))!=local.offsetMetres.x||double(float(local.offsetMetres.z))!=local.offsetMetres.z)) {result.reason=OceanShapeReason::RequiresQualifiedFp64Coverage;return result;}
				for(int axis=0;axis<2;++axis){const double exact=axis==0?local.offsetMetres.x:local.offsetMetres.z;float packed=float(exact);
					if(surfaceOnly){const float rayScale=float(shape->queryRadiusMetres);const double rayGuard=16.0*(double(std::nextafter(rayScale,std::numeric_limits<float>::infinity()))-rayScale);
						const double canonicalGuard=32*std::numeric_limits<double>::epsilon()*std::max({1.0,std::abs(reference.offsetMetres.x),std::abs(reference.offsetMetres.z),std::abs(region->waterlineOrigin.offsetMetres.x),std::abs(region->waterlineOrigin.offsetMetres.z),std::abs(region->minimumMetres.x),std::abs(region->minimumMetres.y),std::abs(region->maximumMetres.x),std::abs(region->maximumMetres.y)});
						const double guarded=exact+(corner?1.0:-1.0)*(rayGuard+canonicalGuard);packed=float(guarded);
						if((corner&&double(packed)<guarded)||(!corner&&double(packed)>guarded))packed=std::nextafter(packed,corner?std::numeric_limits<float>::infinity():-std::numeric_limits<float>::infinity());
						shape->approximationFlags|=1u;shape->maximumLateralExpansionMetres=std::max(shape->maximumLateralExpansionMetres,std::abs(double(packed)-exact));}
					rectangle[corner*2+axis]=packed;}

			}
			shape->rectangles.push_back(rectangle);
		}
		shape->mode=shape->rectangles.empty()?OceanShapeMode::Unbounded:OceanShapeMode::RectangleUnion;result.shape=std::move(shape);return result;
	}
	OceanNativeShapeResult PrepareOceanNativeShape(std::shared_ptr<const Water::WaterSurfaceState> state,std::shared_ptr<const Water::WaterPreparedBody> body,const Scene::WorldPosition& reference)
	{return PrepareOceanShape(std::move(state),std::move(body),reference,false,0,Scene::kTransformSpaceMaximumRelativeRadiusMetres);}
	OceanNativeShapeResult PrepareOceanSurfaceShape(std::shared_ptr<const Water::WaterSurfaceState> state,std::shared_ptr<const Water::WaterPreparedBody> body,const Scene::WorldPosition& reference,double maximumSegment,double coordinateBound)
	{return PrepareOceanShape(std::move(state),std::move(body),reference,true,maximumSegment,coordinateBound);}
	OceanShapeReason QualifyStillOceanVolume(const OceanNativeShape& shape,const OceanWaveProvenance* waves)
	{
		if(shape.surfaceOnly)return OceanShapeReason::ApproximateShapeVolumeUnsupported;
		if(!waves) return OceanShapeReason::WaveProvenanceMissing;
		const auto& expected=shape.body->outdoor->waveField;
		if(waves->state!=shape.state||waves->body!=shape.body||waves->time.epoch!=shape.state->time.epoch||waves->time.tick!=shape.state->time.tick||waves->time.seconds!=shape.state->time.seconds) return OceanShapeReason::WaveProvenanceStale;
		if(waves->owner!=expected) return OceanShapeReason::WaveProvenanceStale;
		if(expected){if(expected->identity!=shape.body->identity||expected->componentGeneration!=shape.body->componentGeneration||expected->transformRevision!=shape.body->transformRevision||!std::isfinite(expected->maximumDisplacementMetres)||expected->maximumDisplacementMetres<0)return OceanShapeReason::WaveProvenanceStale;
			if(expected->HasDisplacement())return OceanShapeReason::MovingTopVolumeUnsupported;}
		for(const auto& row:shape.state->disturbances) if(row.identity.objectId==shape.body->identity.objectId&&row.frame) return OceanShapeReason::MovingTopVolumeUnsupported;
		return OceanShapeReason::None;
	}
	bool QualifiesOceanShapeShader(std::span<const std::uint32_t> words,OceanShapeMode family) noexcept
	{
		if(words.size()<5||words[0]!=0x07230203u||std::uint32_t(family)>2)return false;
		std::uint32_t marker=0,markerCount=0;bool functionOpen=false,functionSeen=false;
		for(std::size_t i=5;i<words.size();){const auto n=words[i]>>16u,op=words[i]&65535u;if(!n||n>words.size()-i)return false;
			if(op==54u){if(functionOpen||n<5u)return false;functionOpen=true;functionSeen=true;}if(op==56u){if(!functionOpen||n!=1u)return false;functionOpen=false;}
			if(op==17u&&n==2u&&words[i+1]==10u)return false; // Float64 unsupported here.
			if(op==71u&&n==4u&&words[i+2]==1u&&words[i+3]==27041u){marker=words[i+1];++markerCount;}i+=n;}
		if(functionOpen||!functionSeen)return false;
		if(family==OceanShapeMode::LegacyFinite)return markerCount==0;
		if(markerCount!=1)return false;
		std::uint32_t type=0,value=0,constants=0;
		for(std::size_t i=5;i<words.size();){const auto n=words[i]>>16u,op=words[i]&65535u;if(op==50u&&n==4u&&words[i+2]==marker){type=words[i+1];value=words[i+3];++constants;}i+=n;}
		if(constants!=1||value!=(family==OceanShapeMode::Unbounded?0x4f434e31u:0x4f434e32u))return false;
		for(std::size_t i=5;i<words.size();){const auto n=words[i]>>16u,op=words[i]&65535u;if(op==21u&&n==4u&&words[i+1]==type)return words[i+2]==32u&&words[i+3]==0;i+=n;}return false;
	}
	bool OceanRectangleWet(const OceanNativeShape& shape,glm::dvec2 point) noexcept
	{
		for(const auto& r:shape.rectangles) if(point.x>=r[0]&&point.x<=r[2]&&point.y>=r[1]&&point.y<=r[3]) return false;return true;
	}
	double OceanRectangleWetLength(const OceanNativeShape& shape,glm::dvec2 origin,glm::dvec2 direction,double begin,double end)
	{
		if(!std::isfinite(begin)||!std::isfinite(end)||end<=begin) return 0;
		std::vector<std::pair<double,double>> intervals;intervals.reserve(shape.rectangles.size());
		for(const auto& r:shape.rectangles)
		{
			double low=begin,high=end;bool intersects=true;
			for(int axis=0;axis<2;++axis)
			{
				if(direction[axis]==0) {if(origin[axis]<r[axis]||origin[axis]>r[axis+2])intersects=false;continue;}
				const double a=(r[axis]-origin[axis])/direction[axis],b=(r[axis+2]-origin[axis])/direction[axis];low=std::max(low,std::min(a,b));high=std::min(high,std::max(a,b));
			}
			if(intersects&&high>low)intervals.emplace_back(low,high);
		}
		std::sort(intervals.begin(),intervals.end());double dry=0,low=0,high=0;bool have=false;
		for(const auto& interval:intervals) {if(!have){low=interval.first;high=interval.second;have=true;}else if(interval.first<=high)high=std::max(high,interval.second);else {dry+=high-low;low=interval.first;high=interval.second;}}
		if(have)dry+=high-low;return std::clamp(end-begin-dry,0.0,end-begin);
	}
}
