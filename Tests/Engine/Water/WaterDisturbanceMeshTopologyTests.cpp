// Exact integer-provenance topology tests use real kernels and immutable fields.
#include "TestHarness.h"
#include "Water/WaterDisturbanceMeshTopology.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		struct MeshFixture
		{
			std::shared_ptr<const WaterRippleFrame> flat,wave;
			std::shared_ptr<const WaterDisturbanceMeshCache> cache;
		};
		MeshFixture Prepare(TestContext& context,bool hole=false,glm::dvec2 size={40,24},WaterRippleMeshSettings limits={},bool padded=false)
		{
			WaterBoundaryInput input;input.poolSizeMetres=size;
			if(hole)input.cutouts={{{{-2,-1},{2,-1},{2,1},{-2,1}}}};
			const auto boundary=PrepareWaterBoundary(input,{});context.Expect(boundary.Succeeded(),"Actual boundary must prepare.");
			WaterBodyIdentity id;id.objectId[0]=1;id.sceneGeneration=id.objectGeneration=id.authoredRevision=1;
			auto preparedBoundary=boundary.boundary;
			if(padded){
				// A conservative padded grid box changes no authored ring/cutout.
				// The real grid kernel still computes all wet cells/neighbors.
				auto copy=std::make_shared<WaterPreparedBoundary>(*preparedBoundary);copy->minimumMetres-=glm::dvec2(1);copy->maximumMetres+=glm::dvec2(1);preparedBoundary=std::move(copy);}
			const auto flat=CreateWaterRippleField(id,preparedBoundary,{}, {2,0,0});context.Expect(flat.Succeeded(),"The original .10m field must prepare.");
			const auto cache=PrepareWaterDisturbanceMeshCache(flat.current->grid,limits);context.Expect(cache.reason==WaterDisturbanceMeshReason::None&&cache.cache,"Detached topology cache must prepare.");
			WaterRippleImpulse impulse;impulse.body=id;impulse.sourceId[0]=2;impulse.sequence=1;impulse.epoch=2;impulse.targetTick=1;
			impulse.radiusMetres=.3;impulse.velocityImpulseMetresPerSecond=.1;impulse.position.offsetMetres.x=hole?8:0;
			const auto wave=AdvanceWaterRipples(flat.current,{2,1,1.0/60},2,{&impulse,1});context.Expect(wave.Succeeded(),"The actual solver must create the test field.");
			return {flat.current,wave.current,cache.cache};
		}
		void Verify(TestContext& context,const WaterDisturbanceMeshFrameResult& frame)
		{
			context.Expect(frame.reason==WaterDisturbanceMeshReason::None&&frame.mesh,"A complete mesh is required.");
			context.Expect(!frame.usedFullMesh&&frame.vertexKeys.size()==frame.mesh->vertices.size(),"Large topology must retain one provenance key per vertex.");
			const auto& grid=*frame.cache->grid;const auto& boundary=*grid.boundary;std::vector<glm::dvec2> positions;
			for(const auto& vertex:frame.mesh->vertices)
			{
				const auto point=Scene::LocalizeWorldPosition(vertex.basePosition,boundary.waterlineOrigin,2*kMaximumWaterBoundaryCoordinateMetres);
				context.Expect(point.Succeeded()&&vertex.stencil.grid==frame.current->grid&&(!frame.previous||vertex.stencil.grid==frame.previous->grid),"Current/accepted previous samples must retain the exact grid.");
				positions.push_back({point.offsetMetres.x,point.offsetMetres.z});
			}
			std::map<std::pair<std::uint32_t,std::uint32_t>,std::pair<unsigned,int>> edges;double area=0;
			for(const auto& triangle:frame.mesh->triangles)
			{
				const auto a=positions[triangle[0]],b=positions[triangle[1]],c=positions[triangle[2]];
				const double signedArea=std::fma(b.x-a.x,c.y-a.y,-(b.y-a.y)*(c.x-a.x));context.Expect(signedArea<0,"Every admitted triangle has positive extent and native clockwise winding.");area-=signedArea*.5;
				const auto center=Scene::ApplyWorldDelta(boundary.waterlineOrigin,{{},{(a.x+b.x+c.x)/3,0,(a.y+b.y+c.y)/3}});
				context.Expect(center.Succeeded(),"Triangle centroid is canonical.");const auto wet=ClassifyWaterFootprint(boundary,center.position);context.Expect(wet.Succeeded()&&wet.wet,"No triangle may fill a cutout or dry domain.");
				for(unsigned i=0;i<3;++i){const auto a=triangle[i],b=triangle[(i+1)%3];auto& edge=edges[{std::min(a,b),std::max(a,b)}];++edge.first;edge.second+=a<b?1:-1;}
			}
			const auto on=[](glm::dvec2 p,glm::dvec2 a,glm::dvec2 b){return std::fma(p.x-a.x,b.y-a.y,-(p.y-a.y)*(b.x-a.x))==0&&p.x>=std::min(a.x,b.x)&&p.x<=std::max(a.x,b.x)&&p.y>=std::min(a.y,b.y)&&p.y<=std::max(a.y,b.y);};
			for(const auto& [key,value]:edges)
			{
				context.Expect(value.first<=2,"No duplicated/nonmanifold edge is admitted.");
				if(value.first==2){context.Expect(value.second==0,"Shared edges have opposite winding.");continue;}
				bool authored=false;const auto ring=[&](const auto& ring){for(std::size_t i=0;i<ring.vertices.size();++i)if(on(positions[key.first],ring.vertices[i],ring.vertices[(i+1)%ring.vertices.size()])&&on(positions[key.second],ring.vertices[i],ring.vertices[(i+1)%ring.vertices.size()]))authored=true;};
				ring(boundary.outer);for(const auto& hole:boundary.cutouts)ring(hole);
				context.Expect(authored,"Every unpaired edge must be on a true authored outer/cutout boundary, never an interior seam.");
			}
			double expected=0;for(const auto& triangle:boundary.triangles)expected+=std::abs(std::fma(triangle[1].x-triangle[0].x,triangle[2].y-triangle[0].y,-(triangle[1].y-triangle[0].y)*(triangle[2].x-triangle[0].x)))*.5;
			context.Expect(std::abs(expected-area)<=expected*1e-8,"Complete original XZ coverage must be retained.");
			context.Expect(frame.mesh->vertices.size()<=frame.cache->frameLimits.maximumVertices&&frame.mesh->triangles.size()<=frame.cache->frameLimits.maximumTriangles,"The original per-frame authored budgets remain exact.");
		}
	}
	void RegisterWaterDisturbanceMeshTopologyTests(TestRegistry& registry)
	{
		registry.Add("Water.MeshTopology.LargeDefaultGridSeamsAndCutout",[](TestContext& context){
			for(bool hole:{false,true}){const auto fixture=Prepare(context,hole);context.Expect(!fixture.cache->fullMesh&&fixture.flat->grid->width==400&&fixture.flat->grid->height==240&&fixture.flat->grid->settings.cellSpacingMetres==.1,"Large exact .10m physical grid is unchanged.");const auto frame=PrepareWaterDisturbanceMeshFrame(fixture.cache,fixture.wave,fixture.flat);Verify(context,frame);context.Expect(frame.detailedTileCount>0&&frame.detailedTileCount<fixture.cache->tiles.size(),"Only active/adjacent/mixed tiles require detailed geometry.");}
		});
		registry.Add("Water.MeshTopology.PartialEdgesAndAcceptedPrevious",[](TestContext& context){
			const auto fixture=Prepare(context,false,{39.9,23.7});const auto frame=PrepareWaterDisturbanceMeshFrame(fixture.cache,fixture.wave,fixture.flat);Verify(context,frame);
			auto retired=fixture.wave;for(std::uint64_t tick=2;!retired->tiles.empty()&&tick<=1000;++tick){const auto next=AdvanceWaterRipples(retired,{2,tick,double(tick)/60},2,{});context.Expect(next.Succeeded(),"Real bounded decay must advance without altering physical settings.");retired=next.current;}
			context.Expect(retired->tiles.empty(),"Actual solver must reach a quiescent field.");const auto restored=PrepareWaterDisturbanceMeshFrame(fixture.cache,retired,fixture.wave);Verify(context,restored);context.Expect(restored.detailedTileCount==frame.detailedTileCount,"Accepted prior displacement retains its fine stencil support.");
		});
		registry.Add("Water.MeshTopology.PaddedGridKeepsOriginalDomain",[](TestContext& context){
			const auto fixture=Prepare(context,false,{40,24},{},true);
			context.Expect(fixture.flat->grid->width>400&&fixture.flat->grid->height>240,"The test must use real dry grid padding.");
			const auto frame=PrepareWaterDisturbanceMeshFrame(fixture.cache,fixture.wave,fixture.flat);Verify(context,frame);
		});
		registry.Add("Water.MeshTopology.BudgetAndForeignHistoryRejectAtomically",[](TestContext& context){
			WaterRippleMeshSettings limits;limits.maximumTriangles=1;const auto fixture=Prepare(context,false,{40,24},limits);const auto old=fixture.flat;
			const auto rejected=PrepareWaterDisturbanceMeshFrame(fixture.cache,fixture.wave,fixture.flat);context.Expect(rejected.reason==WaterDisturbanceMeshReason::InputBudget&&!rejected.mesh&&old==fixture.flat&&old->tiles.empty(),"Budget failure cannot publish a partial mesh or mutate the old field.");
			const auto normal=Prepare(context);auto foreign=std::make_shared<WaterRippleFrame>(*normal.flat);foreign->grid=std::make_shared<const WaterRippleGrid>(*normal.flat->grid);
			context.Expect(PrepareWaterDisturbanceMeshFrame(normal.cache,normal.wave,foreign).reason==WaterDisturbanceMeshReason::InvalidFrame,"Equivalent data with a different sampler owner cannot substitute for accepted history.");
		});
		registry.Add("Water.MeshTopology.ReuseBindsNewFieldsAndExactSupport",[](TestContext& context){
			const auto fixture=Prepare(context);const auto first=PrepareWaterDisturbanceMeshFrame(fixture.cache,fixture.wave,fixture.flat);
			context.Expect(first.reason==WaterDisturbanceMeshReason::None&&first.mesh,"Original complete adaptive topology prepares.");
			const auto next=AdvanceWaterRipples(fixture.wave,{2,2,2.0/60},2,{});context.Expect(next.Succeeded(),"Actual next field prepares.");
			const auto reused=PrepareWaterDisturbanceMeshFrame(fixture.cache,next.current,fixture.wave,&first);
			context.Expect(reused.reason==WaterDisturbanceMeshReason::None&&reused.mesh==first.mesh&&reused.current==next.current&&reused.previous==fixture.wave,
				"Stable support reuses only immutable topology, binding the new actual field pair.");Verify(context,reused);
			WaterRippleImpulse pulse;pulse.body=fixture.wave->grid->identity;pulse.sourceId[0]=2;pulse.sequence=2;pulse.epoch=2;pulse.targetTick=3;pulse.position.offsetMetres.x=8;pulse.radiusMetres=.3;pulse.velocityImpulseMetresPerSecond=.1;
			const auto changed=AdvanceWaterRipples(next.current,{2,3,3.0/60},2,{&pulse,1});context.Expect(changed.Succeeded(),"New actual source expands support.");
			const auto rebuilt=PrepareWaterDisturbanceMeshFrame(fixture.cache,changed.current,next.current,&reused);
			context.Expect(rebuilt.reason==WaterDisturbanceMeshReason::None&&rebuilt.mesh!=first.mesh,"Changed current/previous support must rebuild complete topology.");Verify(context,rebuilt);
			WaterRippleMeshSettings tiny;tiny.maximumTriangles=1;const auto limited=PrepareWaterDisturbanceMeshCache(fixture.wave->grid,tiny);
			context.Expect(limited.reason==WaterDisturbanceMeshReason::None,"Different frame policy has its own immutable cache.");
			const auto rejected=PrepareWaterDisturbanceMeshFrame(limited.cache,next.current,fixture.wave,&first);
			context.Expect(rejected.reason==WaterDisturbanceMeshReason::InputBudget&&!rejected.mesh,"Old reusable topology cannot bypass a new cache budget.");
		});
		registry.Add("Water.MeshTopology.LegacyFullMeshAndUnsupportedContour",[](TestContext& context){
			const auto small=Prepare(context,false,{2,3});const auto full=PrepareWaterDisturbanceMeshFrame(small.cache,small.wave,small.flat);context.Expect(full.reason==WaterDisturbanceMeshReason::None&&full.usedFullMesh&&full.mesh==small.cache->fullMesh,"Existing full mesh must be retained exactly when it fits.");
			WaterBoundaryInput input;input.poolSizeMetres={40,24};input.yawRadians=.1;const auto boundary=PrepareWaterBoundary(input,{});context.Expect(boundary.Succeeded(),"Original rotated contour prepares without edits.");WaterBodyIdentity id;id.objectId[0]=3;id.sceneGeneration=id.objectGeneration=id.authoredRevision=1;const auto field=CreateWaterRippleField(id,boundary.boundary,{}, {2,0,0});context.Expect(field.Succeeded(),"Rotated original field stays valid.");context.Expect(PrepareWaterDisturbanceMeshCache(field.current->grid).reason==WaterDisturbanceMeshReason::UnsupportedDomain,"A large nonaligned contour is explicitly unsupported, never snapped or cut away.");
		});
	}
}
