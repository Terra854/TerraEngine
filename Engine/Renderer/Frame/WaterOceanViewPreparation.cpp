#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
namespace TerraEngine::Renderer
{
	// Only this translation unit can issue a reuse certificate. The address
	// prevents a caller-created mutable copy from borrowing another view's proof.
	struct OceanGeometryReuseKey
	{
		OceanViewRequest request;
		const OceanPreparedView* certifiedView=nullptr;
		std::shared_ptr<const std::vector<Vulkan::WaterDraft::WaterVertexGpu>> displacedWaveVertices;
	};
	bool CanReuseOceanGeometryReference(const RenderReferenceFrame& current,
		const RenderReferenceFrame& previous) noexcept
	{
		// Only the geometry may cross frames. Its caller rebinds the entire
		// current reference before any downstream publication can observe it.
		return current.IsValid()&&previous.IsValid()&&current.frameId>previous.frameId
			&&current.viewId==previous.viewId&&current.outputId==previous.outputId
			&&current.spatialGeneration==previous.spatialGeneration
			&&current.residencyGeneration==previous.residencyGeneration
			&&current.canonicalOrigin==previous.canonicalOrigin;
	}
	namespace
	{
		using Point=glm::dvec2;
		struct Failure { OceanViewReason reason;Scene::WorldCoordinateError world=Scene::WorldCoordinateError::None; };
		struct DryTriangle { std::array<Point,3> points;Point minimum,maximum; };
		struct Line { Point normal;double offset; };
		constexpr std::size_t kMaximumClipPolygonVertices=64,kMaximumClipPolygons=16384;
		double Cross(Point a,Point b) { return std::fma(a.x,b.y,-a.y*b.x); }
		bool Finite(Point p) { return std::isfinite(p.x)&&std::isfinite(p.y); }
		std::shared_ptr<const std::vector<Vulkan::WaterDraft::WaterVertexGpu>> PrepareDisplacedWaveVertices(
			const OceanPreparedView& view)
		{
			if (!view.waveBasis)
				return {};
			const auto factors = Water::PrepareWaterWaveTimeFactors(*view.waveBasis, view.state->time);
			if (!factors)
				return {};

			// Geometry already passed the canonical shoreline and raster checks.
			// Apply the same wave arithmetic as the upload path, then publish the
			// packed result only if every value still fits the native float ABI.
			auto vertices = std::make_shared<std::vector<Vulkan::WaterDraft::WaterVertexGpu>>(view.vertices);
			const auto finite = [](float value) { return std::isfinite(value); };
			for (std::size_t index = 0; index < vertices->size(); ++index)
			{
				auto& vertex = (*vertices)[index];
				ApplyOceanWaveSample(vertex, Water::ReadWaterWaveSpatialBasis(*view.waveBasis, *factors, index));
				if (!std::ranges::all_of(vertex.currentPosition, finite) || !std::ranges::all_of(vertex.previousPosition, finite)
					|| !std::ranges::all_of(vertex.currentSurface, finite))
					return {};
			}
			return vertices;
		}
		bool SameTopologySettings(const Water::WaterOceanTopologySettings& a,
			const Water::WaterOceanTopologySettings& b)
		{
			if(a.finestCellMetres!=b.finestCellMetres||a.rootCellsPerAxis!=b.rootCellsPerAxis
				||a.maximumLevels!=b.maximumLevels||a.refinementRadiusCells!=b.refinementRadiusCells
				||a.visibleRefinementFocus!=b.visibleRefinementFocus||a.visibleRefinementRadiusCells!=b.visibleRefinementRadiusCells
				||a.maximumPatches!=b.maximumPatches||a.maximumTriangles!=b.maximumTriangles||a.maximumDisplacementMetres!=b.maximumDisplacementMetres
				||a.visibleWaveError!=b.visibleWaveError
				||bool(a.waveAttenuationRegion)!=bool(b.waveAttenuationRegion))return false;
			return !a.waveAttenuationRegion||(a.waveAttenuationRegion->minimum==b.waveAttenuationRegion->minimum
				&&a.waveAttenuationRegion->maximum==b.waveAttenuationRegion->maximum);
		}
		bool CanReuseGeometry(const OceanViewRequest& input,const OceanPreparedView& prior)
		{
			if(!prior.geometryReuseKey||prior.geometryReuseKey->certifiedView!=&prior)return false;
			const auto& old=prior.geometryReuseKey->request;
			if(!input.state||!old.state||!prior.body||!input.reference.IsValid()
				||input.bodyIndex>=input.state->bodies.size()||input.state->bodies[input.bodyIndex]!=prior.body
				||!prior.body->enabled||!Water::MatchesWaterOutdoorBody(*prior.body)
				||prior.body->identity.sceneGeneration!=input.state->sceneGeneration
				||input.state->sceneGeneration!=old.state->sceneGeneration||input.state->time.epoch!=old.state->time.epoch
				||input.state->publicationRevision<old.state->publicationRevision||input.state->time.tick<old.state->time.tick
				||!std::isfinite(input.state->time.seconds)||input.state->time.seconds<old.state->time.seconds
				||!CanReuseOceanGeometryReference(input.reference,prior.reference)||input.camera!=old.camera
				||input.outputExtent!=old.outputExtent||input.requiredRadiusMetres!=old.requiredRadiusMetres
				||!SameTopologySettings(input.topology,old.topology)
				||input.sourceAxes.origin!=old.sourceAxes.origin||input.sourceAxes.axisU!=old.sourceAxes.axisU||input.sourceAxes.axisV!=old.sourceAxes.axisV
				||input.limits.maximumVertices!=old.limits.maximumVertices||input.limits.maximumTriangles!=old.limits.maximumTriangles
				||input.limits.maximumClipPairs!=old.limits.maximumClipPairs||input.limits.maximumVerificationPairs!=old.limits.maximumVerificationPairs
				||input.inlandDryRegions.size()!=old.inlandDryRegions.size())return false;
			for(std::size_t i=0;i<input.inlandDryRegions.size();++i)
			{
				const auto& a=input.inlandDryRegions[i];const auto& b=old.inlandDryRegions[i];
				if(a.sourceIdentity!=b.sourceIdentity||a.componentGeneration!=b.componentGeneration
					||a.transformRevision!=b.transformRevision||a.region!=b.region||!a.region)return false;
				// Membership is checked in the new state, not inferred from an old
				// retained dry region which may have retired since the prior frame.
				const auto found=std::find_if(input.state->bodies.begin(),input.state->bodies.end(),[&](const auto& body)
					{return body&&body->identity==a.sourceIdentity&&body->componentGeneration==a.componentGeneration
						&&body->transformRevision==a.transformRevision&&body->boundary==a.region;});
				if(found==input.state->bodies.end())return false;
			}
			return true;
		}
		double Ulp(double value)
		{
			const auto f=static_cast<float>(std::abs(value));return static_cast<double>(std::nextafter(f,std::numeric_limits<float>::infinity()))-f;
		}
		bool Less(Point a,Point b) { return a.x<b.x||(a.x==b.x&&a.y<b.y); }
		bool BoundsOverlap(Point a,Point b,Point c,Point d,double guard=0)
		{ return a.x<=d.x+guard&&b.x>=c.x-guard&&a.y<=d.y+guard&&b.y>=c.y-guard; }
		int AxisCompare(std::int64_t ac,double ao,std::int64_t bc,double bo)
		{return ac<bc?-1:(ac>bc?1:(ao<bo?-1:(ao>bo?1:0)));}
		std::int32_t CellDifference(std::int64_t a,std::int64_t b)
		{
			if((b>0&&a<std::numeric_limits<std::int64_t>::min()+b)||(b<0&&a>std::numeric_limits<std::int64_t>::max()+b)) throw Failure{OceanViewReason::WorldCoordinateFailure,Scene::WorldCoordinateError::UnsafeLocalRange};
			const auto delta=a-b;if(delta<std::numeric_limits<std::int32_t>::min()||delta>std::numeric_limits<std::int32_t>::max()) throw Failure{OceanViewReason::UnsafeLocalRange};return static_cast<std::int32_t>(delta);
		}
		void Compact(std::vector<Point>& polygon)
		{
			std::vector<Point> result;result.reserve(polygon.size());
			for(const auto p:polygon) if(result.empty()||p!=result.back()) result.push_back(p);
			if(result.size()>1&&result.front()==result.back()) result.pop_back();polygon=std::move(result);
		}
		std::vector<Point> Clip(const std::vector<Point>& source,Line line,bool inside)
		{
			std::vector<Point> output;if(source.empty()) return output;output.reserve(source.size()+1);
			const auto distance=[&](Point p){const double d=glm::dot(line.normal,p)-line.offset;return inside?d:-d;};
			for(std::size_t i=0;i<source.size();++i)
			{
				const auto a=source[i],b=source[(i+1)%source.size()];const double da=distance(a),db=distance(b);
				if(!std::isfinite(da)||!std::isfinite(db)) throw Failure{OceanViewReason::NumericallyAmbiguous};
				if(da>=0) output.push_back(a);
				if((da<0&&db>0)||(da>0&&db<0))
				{
					// Choose one arithmetic direction for shared edges, independent of
					// adjacent triangle winding. No arbitrary coordinate epsilon.
					const auto p=Less(a,b)?a:b,q=Less(a,b)?b:a;const double dp=distance(p),dq=distance(q),denominator=dp-dq;
					if(!std::isfinite(denominator)||denominator==0) throw Failure{OceanViewReason::NumericallyAmbiguous};
					const double t=dp/denominator;const auto point=p+(q-p)*t;
					if(!std::isfinite(t)||t<0||t>1||!Finite(point)) throw Failure{OceanViewReason::NumericallyAmbiguous};output.push_back(point);
				}
			}
			Compact(output);if(output.size()>kMaximumClipPolygonVertices) throw Failure{OceanViewReason::InputBudget};return output;
		}
		std::array<Line,3> Lines(const DryTriangle& triangle,double guard)
		{
			const double orientation=Cross(triangle.points[1]-triangle.points[0],triangle.points[2]-triangle.points[0]);
			if(!std::isfinite(orientation)||orientation==0) throw Failure{OceanViewReason::NumericallyAmbiguous};
			std::array<Line,3> result;
			for(std::size_t edge=0;edge<3;++edge)
			{
				const auto a=triangle.points[edge],d=triangle.points[(edge+1)%3]-a;const double length=std::hypot(d.x,d.y);
				if(!std::isfinite(length)||length==0) throw Failure{OceanViewReason::NumericallyAmbiguous};
				const Point normal=(orientation>0?1.0:-1.0)*Point{-d.y,d.x}/length;
				result[edge]={normal,glm::dot(normal,a)-guard};
			}
			if(guard>0) for(std::size_t edge=0;edge<3;++edge)
			{
				// Bound acute-corner offset miters. Otherwise a tiny quantization
				// guard could erase a large unrelated wet region on a thin ear.
				const double denominator=1+glm::dot(result[edge].normal,result[(edge+1)%3].normal);
				if(denominator<=0||std::sqrt(2/denominator)>16) throw Failure{OceanViewReason::UnsafeRasterCoverage};
			}
			return result;
		}
		// A strict separating axis is a conservative proof of no dry intersection.
		// The error bound makes uncertainty reject, rather than approve leakage.
		bool Separated(const std::array<Point,3>& a,const std::array<Point,3>& b)
		{
			for(const auto* shape:{&a,&b}) for(std::size_t edge=0;edge<3;++edge)
			{
				const auto d=(*shape)[(edge+1)%3]-(*shape)[edge];const double length=std::hypot(d.x,d.y);if(length==0) continue;
				const Point normal{-d.y/length,d.x/length};double amin=std::numeric_limits<double>::infinity(),amax=-amin,bmin=amin,bmax=-amin,magnitude=1;
				for(const auto p:a) { const double projection=glm::dot(normal,p);amin=std::min(amin,projection);amax=std::max(amax,projection);magnitude=std::max(magnitude,std::abs(normal.x*p.x)+std::abs(normal.y*p.y)); }
				for(const auto p:b) { const double projection=glm::dot(normal,p);bmin=std::min(bmin,projection);bmax=std::max(bmax,projection);magnitude=std::max(magnitude,std::abs(normal.x*p.x)+std::abs(normal.y*p.y)); }
				const double error=64*std::numeric_limits<double>::epsilon()*magnitude;
				if(amax<bmin-error||bmax<amin-error) return true;
			}
			return false;
		}
	}
	std::optional<Scene::WorldPosition> PrepareOceanVisibleRefinementFocus(
		const Water::WaterPreparedOceanBoundary& ocean,const RenderReferenceFrame& reference,const glm::mat4& viewProjection)
	{
		if(!reference.IsValid())return {};
		for(int c=0;c<4;++c)for(int r=0;r<4;++r)if(!std::isfinite(viewProjection[c][r]))return {};
		const glm::dmat4 matrix(viewProjection);const auto determinant=glm::determinant(matrix);
		if(!std::isfinite(determinant)||std::abs(determinant)<1e-18)return {};
		const auto inverse=glm::inverse(matrix);auto near=inverse*glm::dvec4(0,0,0,1),far=inverse*glm::dvec4(0,0,1,1);
		if(!std::isfinite(near.w)||!std::isfinite(far.w)||std::abs(near.w)<1e-15||std::abs(far.w)<1e-15)return {};
		near/=near.w;far/=far.w;const auto delta=glm::dvec3(far-near);
		if(!std::isfinite(delta.y)||std::abs(delta.y)<1e-12)return {};
		// Only Y is needed: distant canonical XZ must not defeat a local plane.
		auto sea=reference.canonicalOrigin;sea.cell.y=ocean.seaLevel.cell.y;sea.offsetMetres.y=ocean.seaLevel.offsetMetres.y;
		const auto local=Scene::LocalizeWorldPosition(sea,reference.canonicalOrigin,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
		if(!local.Succeeded())return {};
		const double amount=(local.offsetMetres.y-near.y)/delta.y;
		if(!std::isfinite(amount)||amount<0||amount>1)return {};
		const auto point=glm::dvec3(near)+amount*delta;
		if(!std::isfinite(point.x)||!std::isfinite(point.y)||!std::isfinite(point.z))return {};
		const auto canonical=Scene::ApplyWorldDelta(reference.canonicalOrigin,{{},point});
		if(!canonical.Succeeded())return {};
		const auto wet=Water::ClassifyWaterOcean(ocean,canonical.position);
		if(wet.reason!=Water::WaterOceanReason::None||!wet.wet)return {};
		return canonical.position;
	}
	OceanViewReach PrepareOceanViewReach(const Water::WaterPreparedOceanBoundary& ocean,const RenderReferenceFrame& reference,
		const glm::mat4& viewProjection,const Scene::WorldPosition& camera,glm::uvec2 extent,double displacement)
	{
		OceanViewReach result;
		if(!reference.IsValid()||!extent.x||!extent.y||!std::isfinite(displacement)||displacement<0) {result.reason=OceanViewReason::InvalidInput;return result;}
		auto sea=reference.canonicalOrigin;sea.cell.y=ocean.seaLevel.cell.y;sea.offsetMetres.y=ocean.seaLevel.offsetMetres.y;
		const auto localSea=Scene::LocalizeWorldPosition(sea,reference.canonicalOrigin,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
		const auto localCamera=Scene::LocalizeWorldPosition(camera,reference.canonicalOrigin,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
		if(!localSea.Succeeded()||!localCamera.Succeeded()) {result.reason=OceanViewReason::UnsafeLocalRange;result.worldError=!localSea.Succeeded()?localSea.error:localCamera.error;return result;}
		glm::dmat4 matrix(viewProjection);const glm::dvec2 expansion=1.0+2.0/glm::dvec2(extent);
		for(int column=0;column<4;++column) {matrix[column].x/=expansion.x;matrix[column].y/=expansion.y;}
		const double determinant=glm::determinant(matrix);if(!std::isfinite(determinant)||determinant==0) {result.reason=OceanViewReason::InvalidInput;return result;}
		const auto inverse=glm::inverse(matrix);std::array<glm::dvec3,8> corners;
		for(std::uint32_t i=0;i<8;++i)
		{
			const auto homogeneous=inverse*glm::dvec4{(i&1)?1.0:-1.0,(i&2)?1.0:-1.0,(i&4)?1.0:0.0,1};
			if(!std::isfinite(homogeneous.w)||homogeneous.w==0) {result.reason=OceanViewReason::InvalidInput;return result;}
			corners[i]=glm::dvec3(homogeneous)/homogeneous.w;
			if(!std::isfinite(corners[i].x)||!std::isfinite(corners[i].y)||!std::isfinite(corners[i].z)) {result.reason=OceanViewReason::InvalidInput;return result;}
		}
		const double low=localSea.offsetMetres.y-displacement,high=localSea.offsetMetres.y+displacement;
		const auto include=[&](glm::dvec3 p) {result.surfaceInView=true;result.requiredRadiusMetres=std::max(result.requiredRadiusMetres,std::hypot(p.x-localCamera.offsetMetres.x,p.z-localCamera.offsetMetres.z));};
		for(const auto p:corners) if(p.y>=low&&p.y<=high) include(p);
		for(std::uint32_t i=0;i<8;++i) for(std::uint32_t bit=1;bit<=4;bit<<=1)
		{
			const auto j=i^bit;if(j<i)continue;const auto a=corners[i],b=corners[j];
			for(const double plane:{low,high})
			{
				if((a.y<plane&&b.y<plane)||(a.y>plane&&b.y>plane))continue;
				if(a.y==b.y) {if(a.y==plane){include(a);include(b);}continue;}
				const double t=(plane-a.y)/(b.y-a.y);if(t>=0&&t<=1)include(a+(b-a)*t);
			}
		}
		if(result.surfaceInView) result.requiredRadiusMetres=std::nextafter(result.requiredRadiusMetres,std::numeric_limits<double>::infinity());
		return result;
	}
	static OceanViewResult PrepareOceanViewImpl(const OceanViewRequest& input,bool visibleBudgetLimited)
	{
		OceanViewResult result;
		try
		{
			if(!input.state||!input.reference.IsValid()||input.bodyIndex>=input.state->bodies.size()||!input.outputExtent.x||!input.outputExtent.y
				||!input.state->sceneGeneration||!input.state->publicationRevision||!input.state->time.epoch
				||!input.limits.maximumVertices||input.limits.maximumVertices>131072||!input.limits.maximumTriangles||input.limits.maximumTriangles>262144
				||!input.limits.maximumClipPairs||input.limits.maximumClipPairs>4000000||!input.limits.maximumVerificationPairs||input.limits.maximumVerificationPairs>16000000)
				throw Failure{OceanViewReason::InvalidInput};
			const auto& body=input.state->bodies[input.bodyIndex];
			if(!body||!body->enabled||!Water::MatchesWaterOutdoorBody(*body)||body->identity.sceneGeneration!=input.state->sceneGeneration
				||body->outdoor->preset!=Water::WaterPreset::Ocean) throw Failure{OceanViewReason::StaleOwner};
			const auto axesOrigin=Scene::NormalizeWorldPosition(input.sourceAxes.origin);
			const auto u=input.sourceAxes.axisU,v=input.sourceAxes.axisV;constexpr double axesError=64*std::numeric_limits<double>::epsilon();
			if(!axesOrigin.Succeeded()||axesOrigin.position!=input.sourceAxes.origin||!Finite(u)||!Finite(v)||std::abs(glm::dot(u,u)-1)>axesError||std::abs(glm::dot(v,v)-1)>axesError
				||std::abs(glm::dot(u,v))>axesError||Cross(u,v)<=0) throw Failure{OceanViewReason::InvalidAxes};
			const auto referenceOrigin=Scene::NormalizeWorldPosition(input.reference.canonicalOrigin);
			if(!referenceOrigin.Succeeded()||referenceOrigin.position!=input.reference.canonicalOrigin) throw Failure{OceanViewReason::InvalidInput};
			const auto topology=Water::PrepareWaterOceanTopology(body->outdoor->ocean,input.camera,input.requiredRadiusMetres,input.topology);
			if(!topology.Succeeded()) { result.topologyReason=topology.reason;throw Failure{OceanViewReason::TopologyRejected,topology.worldError}; }
			if(input.inlandDryRegions.size()>64) throw Failure{OceanViewReason::InputBudget};
			auto output=std::make_shared<OceanPreparedView>();output->visibleRefinementBudgetLimited=visibleBudgetLimited||topology.topology->visibleWaveRefinementBudgetLimited;output->state=input.state;output->body=body;output->bodyIndex=input.bodyIndex;
			output->reference=input.reference;output->sourceAxes=input.sourceAxes;output->inlandDryRegions=input.inlandDryRegions;output->topology=topology.topology;output->geometryOrigin=topology.topology->rootOrigin;
			const auto origin=LocalizeRenderPosition(output->geometryOrigin,input.reference);
			if(!origin.Succeeded()) throw Failure{OceanViewReason::UnsafeLocalRange,origin.error};output->localGeometryOrigin=origin.offsetMetres;
			const double extent=topology.topology->rootExtentUnits*input.topology.finestCellMetres;
			const auto exactOrigin=Scene::LocalizeWorldPosition(output->geometryOrigin,input.reference.canonicalOrigin,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			if(!exactOrigin.Succeeded()) throw Failure{OceanViewReason::UnsafeLocalRange,exactOrigin.error};
			const double nativeMaximum=std::max({std::abs(exactOrigin.offsetMetres.x),std::abs(exactOrigin.offsetMetres.z),std::abs(exactOrigin.offsetMetres.x+extent),std::abs(exactOrigin.offsetMetres.z+extent)});
			// Three float operations form the actual vertex+body origin. Eight
			// full ULPs conservatively cover conversion/addition and a guard for
			// reconstructed shore intersections; measured errors are checked below.
			output->conservativeShoreGuardMetres=8*std::max({Ulp(extent),Ulp(origin.offsetMetres.x),Ulp(origin.offsetMetres.z),Ulp(nativeMaximum)});
			output->maximumConservativeShoreOcclusionMetres=16*output->conservativeShoreGuardMetres;
			const auto canonicalPoint=[&](Point p)
			{
				const auto world=Scene::ApplyWorldDelta(output->geometryOrigin,{{},{p.x,0,p.y}});
				if(!world.Succeeded()) throw Failure{OceanViewReason::WorldCoordinateFailure,world.error};
				return world.position;
			};
			std::vector<std::shared_ptr<const Water::WaterPreparedBoundary>> regions=body->outdoor->ocean->exclusions;
			if(input.inlandDryRegions.size()>64) throw Failure{OceanViewReason::InputBudget};
			for(const auto& source:input.inlandDryRegions)
			{
				const auto retained=std::find_if(input.state->bodies.begin(),input.state->bodies.end(),[&](const auto& candidate){return candidate&&candidate->identity==source.sourceIdentity&&candidate->componentGeneration==source.componentGeneration&&candidate->transformRevision==source.transformRevision&&candidate->boundary==source.region;});
				if(retained==input.state->bodies.end()||!source.region) throw Failure{OceanViewReason::StaleOwner};regions.push_back(source.region);
			}
			std::vector<DryTriangle> dry;std::size_t sourceTriangleCount=0;
			const auto viewMaximum=canonicalPoint({extent,extent});
			for(const auto& region:regions)
			{
				if(!region||region->triangles.size()>8192-sourceTriangleCount) throw Failure{OceanViewReason::InputBudget};sourceTriangleCount+=region->triangles.size();
				const auto low=Scene::ApplyWorldDelta(region->waterlineOrigin,{{},{region->minimumMetres.x,0,region->minimumMetres.y}});
				const auto high=Scene::ApplyWorldDelta(region->waterlineOrigin,{{},{region->maximumMetres.x,0,region->maximumMetres.y}});
				if(!low.Succeeded()||!high.Succeeded()) throw Failure{OceanViewReason::WorldCoordinateFailure,!low.Succeeded()?low.error:high.error};
				// Exact canonical AABB rejection precedes subtraction/localization:
				// a distant retained island is irrelevant, not a failed world delta.
				const auto& min=low.position;const auto& max=high.position;const auto& root=output->geometryOrigin;
				if(AxisCompare(max.cell.x,max.offsetMetres.x,root.cell.x,root.offsetMetres.x)<0||AxisCompare(min.cell.x,min.offsetMetres.x,viewMaximum.cell.x,viewMaximum.offsetMetres.x)>0
					||AxisCompare(max.cell.z,max.offsetMetres.z,root.cell.z,root.offsetMetres.z)<0||AxisCompare(min.cell.z,min.offsetMetres.z,viewMaximum.cell.z,viewMaximum.offsetMetres.z)>0) continue;
				OceanDryRegionGpu gpuRegion;gpuRegion.viewMinusSourceCell={CellDifference(input.reference.canonicalOrigin.cell.x,region->waterlineOrigin.cell.x),CellDifference(input.reference.canonicalOrigin.cell.z,region->waterlineOrigin.cell.z)};
				gpuRegion.viewOriginOffset={input.reference.canonicalOrigin.offsetMetres.x,input.reference.canonicalOrigin.offsetMetres.z};gpuRegion.sourceOriginOffset={region->waterlineOrigin.offsetMetres.x,region->waterlineOrigin.offsetMetres.z};gpuRegion.firstRing=static_cast<std::uint32_t>(output->dryRings.size());
				const auto appendRing=[&](const Water::WaterRing& ring,std::uint32_t role)
				{
					if(ring.vertices.size()<3||ring.vertices.size()>4096||output->dryVertices.size()+ring.vertices.size()>32768||output->dryRings.size()>=8320) throw Failure{OceanViewReason::InputBudget};
					output->dryRings.push_back({static_cast<std::uint32_t>(output->dryVertices.size()),static_cast<std::uint32_t>(ring.vertices.size()),role,0});output->dryVertices.insert(output->dryVertices.end(),ring.vertices.begin(),ring.vertices.end());++gpuRegion.ringCount;
				};
				appendRing(region->outer,0);for(const auto& hole:region->cutouts)appendRing(hole,1);if(gpuRegion.ringCount>65) throw Failure{OceanViewReason::InputBudget};output->dryRegions.push_back(gpuRegion);
				for(const auto& triangle:region->triangles)
				{
					DryTriangle entry;
					for(std::size_t corner=0;corner<3;++corner)
					{
						const auto world=Scene::ApplyWorldDelta(region->waterlineOrigin,{{},{triangle[corner].x,0,triangle[corner].y}});
					if(!world.Succeeded()) throw Failure{OceanViewReason::WorldCoordinateFailure,world.error};
					const auto local=Scene::LocalizeWorldPosition(world.position,output->geometryOrigin,4*Water::kMaximumWaterBoundaryCoordinateMetres+2*extent);
					if(!local.Succeeded()) throw Failure{OceanViewReason::WorldCoordinateFailure,local.error};entry.points[corner]={local.offsetMetres.x,local.offsetMetres.z};
				}
					entry.minimum=glm::min(entry.points[0],glm::min(entry.points[1],entry.points[2]));entry.maximum=glm::max(entry.points[0],glm::max(entry.points[1],entry.points[2]));
					if(BoundsOverlap({0,0},{extent,extent},entry.minimum,entry.maximum,output->conservativeShoreGuardMetres)) { (void)Lines(entry,0);dry.push_back(entry); }
				}
			}
			std::map<std::pair<double,double>,std::uint32_t> vertices;
			const auto appendVertex=[&](Point p)
			{
				const auto canonical=canonicalPoint(p);const auto relative=Scene::LocalizeWorldPosition(canonical,output->geometryOrigin,2*extent);
				const auto native=LocalizeRenderPosition(canonical,input.reference);
				if(!relative.Succeeded()||!native.Succeeded()) throw Failure{OceanViewReason::UnsafeLocalRange,!native.Succeeded()?native.error:relative.error};
				p={relative.offsetMetres.x,relative.offsetMetres.z};const auto key=std::pair{p.x==0?0:p.x,p.y==0?0:p.y};
				const auto found=vertices.find(key);if(found!=vertices.end()) return found->second;
				if(output->vertices.size()>=input.limits.maximumVertices) throw Failure{OceanViewReason::InputBudget};
				Vulkan::WaterDraft::WaterVertexGpu vertex{};vertex.currentPosition={float(p.x),0,float(p.y),1};vertex.currentSurface={0,0,0,1};
				const double rasterX=double(float(vertex.currentPosition[0]+output->localGeometryOrigin.x));
				const double rasterZ=double(float(vertex.currentPosition[2]+output->localGeometryOrigin.z));
				const auto exact=Scene::LocalizeWorldPosition(canonical,input.reference.canonicalOrigin,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				if(!exact.Succeeded()||std::hypot(rasterX-exact.offsetMetres.x,rasterZ-exact.offsetMetres.z)>output->conservativeShoreGuardMetres*.5) throw Failure{OceanViewReason::UnsafeRasterCoverage};
				const auto index=static_cast<std::uint32_t>(output->vertices.size());vertices.emplace(key,index);output->canonicalVertices.push_back(canonical);output->vertices.push_back(vertex);return index;
			};
			for(std::uint32_t patchIndex=0;patchIndex<topology.topology->patches.size();++patchIndex)
			{
				const auto& patch=topology.topology->patches[patchIndex];OceanViewDraw draw{patchIndex,static_cast<std::uint32_t>(output->triangles.size()),0,patch.boundsMinimum,patch.boundsMaximum};
				for(std::uint32_t triangleIndex=patch.firstTriangle;triangleIndex<patch.firstTriangle+patch.triangleCount;++triangleIndex)
				{
					std::vector<Point> base;for(const auto index:topology.topology->triangles[triangleIndex]) { const auto& vertex=topology.topology->vertices[index];base.push_back({vertex.x2*input.topology.finestCellMetres*.5,vertex.z2*input.topology.finestCellMetres*.5}); }
					std::vector<std::vector<Point>> pieces{std::move(base)};
					for(const auto& exclusion:dry)
					{
						const auto lines=Lines(exclusion,output->conservativeShoreGuardMetres);std::vector<std::vector<Point>> next;
						for(const auto& piece:pieces)
						{
							if(++output->clipPairs>input.limits.maximumClipPairs) throw Failure{OceanViewReason::InputBudget};
							Point low=piece[0],high=piece[0];for(const auto p:piece) {low=glm::min(low,p);high=glm::max(high,p);}
							if(!BoundsOverlap(low,high,exclusion.minimum,exclusion.maximum,output->conservativeShoreGuardMetres)) {if(next.size()>=kMaximumClipPolygons) throw Failure{OceanViewReason::InputBudget};next.push_back(piece);continue;}
							auto remaining=piece;
							for(const auto line:lines)
							{
								auto outside=Clip(remaining,line,false);if(outside.size()>=3) {if(next.size()>=kMaximumClipPolygons) throw Failure{OceanViewReason::InputBudget};next.push_back(std::move(outside));}remaining=Clip(remaining,line,true);if(remaining.size()<3) break;
							}
							if(next.size()>input.limits.maximumTriangles) throw Failure{OceanViewReason::InputBudget};
						}
						pieces=std::move(next);if(pieces.empty()) break;
					}
					for(const auto& piece:pieces) for(std::size_t corner=1;corner+1<piece.size();++corner)
					{
						std::array<Point,3> triangle{piece[0],piece[corner],piece[corner+1]};const double area=Cross(triangle[1]-triangle[0],triangle[2]-triangle[0]);if(area==0) continue;
						if(!std::isfinite(area)||area>0) throw Failure{OceanViewReason::NumericallyAmbiguous};
						if(output->triangles.size()>=input.limits.maximumTriangles) throw Failure{OceanViewReason::InputBudget};
						Vulkan::WaterDraft::WaterTriangleGpu indices{};for(std::size_t c=0;c<3;++c) indices.indicesAndBody[c]=appendVertex(triangle[c]);
						// This sentinel is deliberately not a fabricated native body row.
						indices.indicesAndBody[3]=std::numeric_limits<std::uint32_t>::max();
						std::array<Point,3> raster;
						for(std::size_t c=0;c<3;++c) {const auto& vertex=output->vertices[indices.indicesAndBody[c]];raster[c]={double(float(vertex.currentPosition[0]+output->localGeometryOrigin.x))-exactOrigin.offsetMetres.x,double(float(vertex.currentPosition[2]+output->localGeometryOrigin.z))-exactOrigin.offsetMetres.z};}
						if(Cross(raster[1]-raster[0],raster[2]-raster[0])>=0) throw Failure{OceanViewReason::UnsafeRasterCoverage};
						for(const auto& exclusion:dry) { if(++output->verificationPairs>input.limits.maximumVerificationPairs) throw Failure{OceanViewReason::InputBudget};if(!Separated(raster,exclusion.points)) throw Failure{OceanViewReason::UnsafeRasterCoverage}; }
						output->triangles.push_back(indices);
					}
				}
				draw.triangleCount=static_cast<std::uint32_t>(output->triangles.size())-draw.firstTriangle;output->draws.push_back(draw);
			}
			result.view=std::move(output);
		}
		catch(const Failure& failure) {result.reason=failure.reason;result.worldError=failure.world;}
		return result;
	}
	OceanViewResult PrepareOceanView(const OceanViewRequest& input)
	{
		return PrepareOceanView(input,{});
	}
	OceanViewResult PrepareOceanView(const OceanViewRequest& input,
		const std::shared_ptr<const OceanPreparedView>& previous)
	{
		if(previous&&CanReuseGeometry(input,*previous))
		{
			// Copy only the bounded, already verified geometry arrays. Avoid the
			// topology builder, clipping and raster-shore verification, but never
			// return the old frame packet or evaluate waves using the old state.
			auto output=std::make_shared<OceanPreparedView>(*previous);
			output->state=input.state;output->body=input.state->bodies[input.bodyIndex];
			output->bodyIndex=input.bodyIndex;output->reference=input.reference;
			output->geometryReused=true;
			// Fast render frames can reuse the packed vertices for a Water step.
			// Pack only along the exact geometry reuse path so moving cameras
			// with a rebuilt mesh do not pay for an extra copy of the vertices.
			const auto& time=input.state->time;
			const auto& oldTime=previous->state->time;
			auto displaced=previous->geometryReuseKey->displacedWaveVertices;
			if (!displaced || time.epoch!=oldTime.epoch || time.tick!=oldTime.tick
				|| std::bit_cast<std::uint64_t>(time.seconds)!=std::bit_cast<std::uint64_t>(oldTime.seconds))
				displaced=PrepareDisplacedWaveVertices(*output);
			output->geometryReuseKey=std::make_shared<const OceanGeometryReuseKey>(OceanGeometryReuseKey{input,output.get(),std::move(displaced)});
			OceanViewResult reused;reused.view=std::move(output);return reused;
		}
		auto result = PrepareOceanViewImpl(input, false);
		const auto exhausted=[](const OceanViewResult& value){return value.reason==OceanViewReason::InputBudget
			|| (value.reason==OceanViewReason::TopologyRejected&&value.topologyReason==Water::WaterOceanReason::InputBudget);};
		auto base=input;bool budgetLimited=false;
		if(!result.Succeeded()&&base.topology.visibleWaveError)
		{
			// An optional error policy must never remove a viable original
			// horizon when a downstream clip/triangle limit rejects its mesh.
			budgetLimited=exhausted(result);base.topology.visibleWaveError.reset();
			result=PrepareOceanViewImpl(base,budgetLimited);
		}
		if(!result.Succeeded()&&base.topology.visibleRefinementFocus)
		{
			budgetLimited=budgetLimited||exhausted(result);base.topology.visibleRefinementFocus.reset();
			result=PrepareOceanViewImpl(base,budgetLimited);
		}
		if(result.Succeeded())
		{
			// Keep the original requested focus in the key, including a fallback.
			// This certificate owns current inputs only, never a prior view chain.
			auto output=std::const_pointer_cast<OceanPreparedView>(result.view);
			const auto& outdoor = output->body->outdoor;
			if (outdoor->waveField && outdoor->waveField->HasDisplacement())
				output->waveBasis = Water::PrepareWaterWaveSpatialBasis(*outdoor->waveField,
					output->canonicalVertices, outdoor->shoreDepth.get(), outdoor->uniformBottomDepthMetres);
			output->geometryReuseKey=std::make_shared<const OceanGeometryReuseKey>(OceanGeometryReuseKey{input,output.get(),{}});
		}
		return result;
	}
	std::span<const Vulkan::WaterDraft::WaterVertexGpu> ReadOceanDisplacedWaveVertices(const OceanPreparedView& view) noexcept
	{
		const auto& key=view.geometryReuseKey;
		// The owner keeps the array alive. Copies and views rebound to a
		// different state cannot borrow the original view's packed data.
		if (!key || key->certifiedView!=&view || key->request.state!=view.state || !key->displacedWaveVertices)
			return {};
		return *key->displacedWaveVertices;
	}
	bool SameOceanTopologyForPrior(const OceanPreparedView& a,const OceanPreparedView& b) noexcept
	{
		if(!a.state||!b.state||!a.body||!b.body||a.state->sceneGeneration!=b.state->sceneGeneration||a.state->time.epoch!=b.state->time.epoch||a.state->time.tick<b.state->time.tick
			||a.body->identity!=b.body->identity||a.body->componentGeneration!=b.body->componentGeneration||a.body->transformRevision!=b.body->transformRevision
			||a.body->outdoor!=b.body->outdoor||a.body->resources!=b.body->resources||a.reference.viewId!=b.reference.viewId||a.reference.outputId!=b.reference.outputId
			||a.geometryOrigin!=b.geometryOrigin||a.sourceAxes.origin!=b.sourceAxes.origin||a.sourceAxes.axisU!=b.sourceAxes.axisU||a.sourceAxes.axisV!=b.sourceAxes.axisV
			||a.conservativeShoreGuardMetres!=b.conservativeShoreGuardMetres||a.canonicalVertices!=b.canonicalVertices||a.triangles.size()!=b.triangles.size()||a.inlandDryRegions.size()!=b.inlandDryRegions.size()) return false;
		for(std::size_t i=0;i<a.inlandDryRegions.size();++i) {const auto& x=a.inlandDryRegions[i];const auto& y=b.inlandDryRegions[i];if(x.sourceIdentity!=y.sourceIdentity||x.componentGeneration!=y.componentGeneration||x.transformRevision!=y.transformRevision||x.region!=y.region) return false;}
		for(std::size_t i=0;i<a.triangles.size();++i) if(a.triangles[i].indicesAndBody!=b.triangles[i].indicesAndBody) return false;return true;
	}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	const OceanViewRequest* ReadOceanPreparedViewRequest(const OceanPreparedView& view) noexcept
	{
		return view.geometryReuseKey&&view.geometryReuseKey->certifiedView==&view
			?&view.geometryReuseKey->request:nullptr;
	}
#endif
	std::optional<OceanVertexHistory> PrepareOceanVertexHistory(std::shared_ptr<const OceanPreparedView> current,
		std::shared_ptr<const OceanPreparedView> previous,std::uint64_t expected,const Scene::WorldPosition& previousReference)
	{
		if(!current||!previous||!expected||previous->reference.frameId!=expected||current->reference.frameId<=expected
			||previous->reference.canonicalOrigin!=previousReference||!SameOceanTopologyForPrior(*current,*previous)) return std::nullopt;
		return OceanVertexHistory{std::move(current),std::move(previous)};
	}
	Vulkan::WaterDraft::WaterVertexGpu ReadOceanHistoryVertex(const OceanVertexHistory& history,std::uint32_t vertex) noexcept
	{
		Vulkan::WaterDraft::WaterVertexGpu output{};
		if(!history.current||!history.previous||vertex>=history.current->vertices.size()||vertex>=history.previous->vertices.size()) return output;
		output=history.current->vertices[vertex];output.previousPosition=history.previous->vertices[vertex].currentPosition;return output;
	}
}
