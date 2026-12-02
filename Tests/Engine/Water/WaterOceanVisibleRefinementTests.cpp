// Visible refinement supplements the original dyadic Ocean mesh and budgets.
#include "TestHarness.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include "Renderer/Frame/WaterViewPreparation.h"
#include "Renderer/RHI/Vulkan/VulkanWaterPass.h"
#include "Water/WaterOutdoorPreparation.h"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstring>
#include <map>
namespace TerraEngine::Tests
{
	namespace
	{
		Renderer::OceanViewRequest Request(TestContext& c, bool island = false)
		{
			Water::WaterPreparedBody source;
			source.identity.objectId[0] = 1;
			source.identity.sceneGeneration = source.identity.objectGeneration = source.identity.authoredRevision = 1;
			source.componentGeneration = source.transformRevision = 1;
			Water::WaterOutdoorAuthoredInput authored;
			authored.preset = Water::WaterPreset::Ocean;
			if (island)
				authored.oceanExclusions = {{{{-2, -2}, {2, -2}, {2, 2}, {-2, 2}}}};
			const auto body = Water::PrepareWaterOutdoorBody(source, authored, {});
			c.Expect(body.Succeeded(), "Actual canonical Ocean preparation must succeed.");
			auto state = std::make_shared<Water::WaterSurfaceState>();
			state->sceneGeneration = state->publicationRevision = 1;
			state->time = {1, 0, 0};
			state->bodies = {body.body};
			Renderer::OceanViewRequest request;
			request.state = state;
			request.reference = {1, 2, 2, {}, 1, 1, 1};
			request.camera.offsetMetres = {0, 5, 12};
			request.outputExtent = {640, 360};
			request.requiredRadiusMetres = 128;
			request.topology.finestCellMetres = .25;
			return request;
		}
		glm::mat4 View(glm::vec3 target = {0, 0, 0})
		{
			return glm::perspectiveRH_ZO(1.04719755f, 640.f / 360.f, .1f, 500.f) *
				   glm::lookAtRH(glm::vec3{0, 5, 12}, target, glm::vec3{0, 1, 0});
		}
	} // namespace
	void RegisterWaterOceanVisibleRefinementTests(TestRegistry& registry)
	{
		registry.Add("Water.Outdoor.Ocean.ActualViewCallerClampsDefaultAndAuthoredCaps", [](TestContext& c) {
			const auto r=Request(c);
			for(const auto budget:{Water::WaterQualitySettings{}.waveTriangleBudget,4096u})
			{
				auto source=*r.state->bodies[0];source.quality.waveTriangleBudget=budget;
				Water::WaterOutdoorAuthoredInput authored;authored.preset=Water::WaterPreset::Ocean;
				authored.boundary.bottomDepthMetres=80;authored.waves.referenceDepthMetres=80;
				authored.waves.still=false;authored.waves.swellEnabled=true;authored.waves.meanCurrentEnabled=false;
				const double k=2*std::acos(-1.0)/24;
				authored.waves.swell={{Water::WaveBand::Swell,std::sqrt(9.80665*k*std::tanh(k*80)),.15,{1,0},0}};
				const auto body=Water::PrepareWaterOutdoorBody(source,authored,{});
				c.Expect(body.Succeeded(),"The actual Ocean body must retain the requested authored quality cap.");
				auto state=std::make_shared<Water::WaterSurfaceState>(*r.state);state->bodies={body.body};
				// Exercise the production caller, not a manually assembled topology
				// request: this is where a larger default native cap must be clamped.
				const auto actual=Renderer::PrepareWaterView(state,r.reference,View(),glm::vec3(r.camera.offsetMetres),r.outputExtent);
				c.Expect(actual.patches.size()==1&&actual.patches[0].oceanView,"A valid real view cannot silently lose Water under default or lower authored budgets.");
				const auto& view=*actual.patches[0].oceanView;const auto cap=std::min(budget,Water::kMaximumWaterOceanTriangles);
				c.Expect(view.body==body.body&&view.topology&&view.topology->settings.maximumTriangles==cap
					&&!view.triangles.empty()&&view.triangles.size()<=cap,"The actual caller retains the exact body and enforces both native and topology ceilings.");
			}
		});
		registry.Add("Water.Outdoor.Ocean.CarrierCurvatureBoundsUniformAndShoaling", [](TestContext& c) {
			Water::WaterPreparedWaveField field;Water::PreparedWave wave;
			wave.alongWaveNumber=.2;wave.rows={{0,20,.3,0,.4,0}};field.swell={wave};
			c.Expect(std::abs(Water::BoundWaterWaveHeightCurvature(field)-.1)<1e-12,
				"Uniform A*(|kx|+|kz|)^2 must bound every phase's L1 height Hessian.");
			wave.angularFrequency=1;wave.rows={{0,20,.3,0,.4,.03},{8,2,.9,4.8,.7,-.02}};field.swell={wave};
			const double bound=Water::BoundWaterWaveHeightCurvature(field),epsilon=1e-3;
			for(unsigned i=1;i<80;++i)for(unsigned tick=0;tick<8;++tick)
			{
				const glm::dvec2 point{double(i)*.1,1.2};
				const auto sample=[&](glm::dvec2 at){return *Water::SamplePreparedWave(wave,at,tick*.71).value;};
				const auto dx=(sample(point+glm::dvec2(epsilon,0)).heightGradient-sample(point-glm::dvec2(epsilon,0)).heightGradient)/(2*epsilon);
				const auto dz=(sample(point+glm::dvec2(0,epsilon)).heightGradient-sample(point-glm::dvec2(0,epsilon)).heightGradient)/(2*epsilon);
				c.Expect(std::abs(dx.x)+std::abs(dx.y)+std::abs(dz.x)+std::abs(dz.y)<=bound+1e-6,
					"Hermite amplitude and integrated variable phase derivatives must remain inside the analytic bound.");
			}
		});
		registry.Add("Water.Outdoor.Ocean.VisibleCurvatureKeepsBudgetAndStitches", [](TestContext& c) {
			auto r=Request(c);r.topology.finestCellMetres=1;r.topology.maximumDisplacementMetres=.3;
			const auto base=Renderer::PrepareOceanView(r);c.Expect(base.Succeeded(),"The exact legacy ring must prepare.");
			Water::WaterOceanVisibleWaveError policy;policy.reference=r.reference.canonicalOrigin;
			policy.rasterExtent={640,360};policy.curvaturePerMetre=.36;const auto vp=View();
			for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)policy.viewProjection[column*4+row]=vp[column][row];
			r.topology.maximumPatches=std::uint32_t(base.view->topology->patches.size())+24;
			r.topology.visibleWaveError=policy;
			const auto actual=Renderer::PrepareOceanView(r);
			c.Expect(actual.Succeeded()&&actual.view->visibleRefinementBudgetLimited,"The constrained optional policy must report incomplete refinement, not remove Water.");
			const auto& topology=*actual.view->topology;
			c.Expect(topology.patches.size()>base.view->topology->patches.size()&&topology.patches.size()<=r.topology.maximumPatches
				&&topology.rootOrigin==base.view->topology->rootOrigin&&topology.coveredRadiusMetres==base.view->topology->coveredRadiusMetres,
				"Admitted visible splits preserve the original horizon root/reach and hard cap.");
			for(const auto& a:topology.patches)for(const auto& b:topology.patches)
			{
				const auto sa=1u<<a.level,sb=1u<<b.level;
				const bool edge=((a.x+sa==b.x||b.x+sb==a.x)&&std::max(a.z,b.z)<std::min(a.z+sa,b.z+sb))
					||((a.z+sa==b.z||b.z+sb==a.z)&&std::max(a.x,b.x)<std::min(a.x+sa,b.x+sb));
				c.Expect(!edge||std::abs(int(a.level)-int(b.level))<=1,"An atomic highest-error split must retain every 2:1 seam.");
			}
			const auto again=Renderer::PrepareOceanView(r);
			c.Expect(again.Succeeded()&&again.view->canonicalVertices==actual.view->canonicalVertices,
				"Priority ties and balancing must generate deterministic exact keys.");
			r.reference.frameId=2;const auto reused=Renderer::PrepareOceanView(r,actual.view);
			c.Expect(reused.Succeeded()&&reused.view->geometryReused,"An unchanged error certificate must use the existing geometry cache.");
			r.topology.visibleWaveError->rasterExtent[0]=641;
			const auto changed=Renderer::PrepareOceanView(r,actual.view);
			c.Expect(changed.Succeeded()&&!changed.view->geometryReused,"Projection/raster policy is part of the exact geometry certificate.");
		});
		registry.Add("Water.Outdoor.Ocean.VisibleCurvatureFallbackAndCanonicalReference", [](TestContext& c) {
			auto r=Request(c);r.topology.finestCellMetres=1;r.topology.maximumDisplacementMetres=.3;
			const auto baseline=Renderer::PrepareOceanView(r);c.Expect(baseline.Succeeded(),"Legacy geometry must prepare before applying the optional policy.");
			Water::WaterOceanVisibleWaveError policy;policy.reference=r.reference.canonicalOrigin;
			policy.rasterExtent={640,360};policy.curvaturePerMetre=.36;const auto vp=View();
			for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)policy.viewProjection[column*4+row]=vp[column][row];
			r.topology.visibleWaveError=policy;r.limits.maximumTriangles=std::uint32_t(baseline.view->triangles.size());
			const auto limited=Renderer::PrepareOceanView(r);
			c.Expect(limited.Succeeded()&&limited.view->visibleRefinementBudgetLimited&&Renderer::SameOceanTopologyForPrior(*baseline.view,*limited.view),
				"A stricter native triangle cap must retain the exact viable legacy mesh and report the optional failure.");
			const auto boundary=r.state->bodies[0]->outdoor->ocean;
			const auto near=Water::PrepareWaterOceanTopology(boundary,r.camera,r.requiredRadiusMetres,r.topology);
			r.camera.cell.x=1'000'000;r.camera.cell.z=-1'000'000;
			r.topology.visibleWaveError->reference.cell.x=r.camera.cell.x;r.topology.visibleWaveError->reference.cell.z=r.camera.cell.z;
			const auto far=Water::PrepareWaterOceanTopology(boundary,r.camera,r.requiredRadiusMetres,r.topology);
			c.Expect(near.Succeeded()&&far.Succeeded()&&near.topology->triangles==far.topology->triangles
				&&near.topology->vertices.size()==far.topology->vertices.size(),"Canonical rebase must retain every exact dyadic connectivity key.");
			for(std::size_t i=0;i<near.topology->vertices.size();++i)c.Expect(near.topology->vertices[i].x2==far.topology->vertices[i].x2
				&&near.topology->vertices[i].z2==far.topology->vertices[i].z2,"Large world cells must never enter projected float coordinates.");
		});
		registry.Add("Water.Outdoor.Ocean.SubpatchTrianglesKeepDrawOwnersAndMeshCaps", [](TestContext& c) {
			auto r=Request(c);r.topology.finestCellMetres=1;r.topology.maximumDisplacementMetres=.3;
			Water::WaterOceanVisibleWaveError policy;policy.reference=r.reference.canonicalOrigin;
			policy.rasterExtent={640,360};policy.curvaturePerMetre=.36;const auto vp=View();
			for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)policy.viewProjection[column*4+row]=vp[column][row];
			r.topology.visibleWaveError=policy;r.topology.maximumPatches=512;
			const auto prepared=Renderer::PrepareOceanView(r);c.Expect(prepared.Succeeded(),"Subpatch geometry must prepare within its original draw-owner budget.");
			const auto& t=*prepared.view->topology;
			c.Expect(t.patches.size()<=512&&t.triangles.size()>8*t.patches.size()
				&&t.triangles.size()<=r.topology.maximumTriangles&&t.vertices.size()<=Water::kMaximumWaterOceanVertices,
				"Unused mesh storage may refine inside a draw patch, without increasing draws or global caps.");
			std::uint32_t cursor=0;
			for(const auto& patch:t.patches)
			{
				c.Expect(patch.firstTriangle==cursor&&patch.triangleCount>0,"Every actual subpatch primitive belongs to exactly one contiguous draw owner.");
				const auto size=1u<<patch.level;
				for(std::uint32_t i=patch.firstTriangle;i<patch.firstTriangle+patch.triangleCount;++i)for(auto index:t.triangles[i])
				{
					const auto& v=t.vertices[index];c.Expect(v.x2>=2*patch.x&&v.x2<=2*(patch.x+size)&&v.z2>=2*patch.z&&v.z2<=2*(patch.z+size),
						"A culling/identity owner may retain only geometry inside its exact canonical patch.");
				}
				cursor+=patch.triangleCount;
			}
			c.Expect(cursor==t.triangles.size(),"The draw ranges cover every actual primitive exactly once.");
			// Check the actual fine lattice, not merely adjacency of its coarser
			// draw owners. Every non-root edge must have its exact reverse mate.
			std::map<std::pair<std::uint32_t,std::uint32_t>,unsigned> edges;
			std::int64_t area=0;const auto extent=2*t.rootExtentUnits;
			for(const auto& triangle:t.triangles)
			{
				const auto& a=t.vertices[triangle[0]];const auto& b=t.vertices[triangle[1]];const auto& d=t.vertices[triangle[2]];
				const auto cross=(std::int64_t(b.x2)-a.x2)*(std::int64_t(d.z2)-a.z2)-(std::int64_t(b.z2)-a.z2)*(std::int64_t(d.x2)-a.x2);
				c.Expect(cross<0,"Every actual subpatch primitive keeps the original nonfolded winding.");area-=cross;
				for(unsigned edge=0;edge<3;++edge){auto x=triangle[edge],y=triangle[(edge+1)%3];if(x>y)std::swap(x,y);++edges[{x,y}];}
			}
			c.Expect(area==2*std::int64_t(extent)*extent,"The fine triangle area preserves the whole original horizon root.");
			for(const auto& [edge,count]:edges)
			{
				const auto& a=t.vertices[edge.first];const auto& b=t.vertices[edge.second];
				const bool boundary=(a.x2==b.x2&&(a.x2==0||a.x2==extent))||(a.z2==b.z2&&(a.z2==0||a.z2==extent));
				c.Expect(count==(boundary?1u:2u),"No interior T-junction, crack, overlapping edge or duplicated primitive is admissible.");
			}

			r.reference.frameId=2;--r.topology.maximumTriangles;
			const auto changed=Renderer::PrepareOceanView(r,prepared.view);
			c.Expect(changed.Succeeded()&&!changed.view->geometryReused,"A changed actual triangle budget cannot borrow the old geometry certificate.");
		});
		registry.Add("Water.Outdoor.Ocean.ExactGeometryReuseRebindsCurrentFrame", [](TestContext& c) {
			auto r=Request(c,true);
			const auto first=Renderer::PrepareOceanView(r);
			c.Expect(first.Succeeded()&&!first.view->geometryReused,"First geometry must run the ordinary verified preparation.");
			auto state=std::make_shared<Water::WaterSurfaceState>(*r.state);
			state->publicationRevision=2;state->time={1,1,1.0/60};r.state=state;r.reference.frameId=2;
			// The renderer advances this stamp even for an unchanged camera.
			r.reference.originGeneration=2;
			const auto reused=Renderer::PrepareOceanView(r,first.view);
			c.Expect(reused.Succeeded()&&reused.view->geometryReused,"The exact retained fixed-view geometry must be reused.");
			c.Expect(reused.view->state==state&&reused.view->state!=first.view->state&&reused.view->reference.frameId==2&&reused.view->reference.originGeneration==2
				&&first.view->state->time.tick==0&&first.view->reference.frameId==1,"Reused geometry must bind fresh state/time/frame without changing the prior root.");
			c.Expect(reused.view->topology==first.view->topology&&reused.view->canonicalVertices==first.view->canonicalVertices
				&&reused.view->vertices.size()==first.view->vertices.size()&&reused.view->triangles.size()==first.view->triangles.size()
				&&reused.view->conservativeShoreGuardMetres==first.view->conservativeShoreGuardMetres
				&&reused.view->clipPairs==first.view->clipPairs&&reused.view->verificationPairs==first.view->verificationPairs,
				"Topology, canonical coverage and completed shore verification must remain exact.");
			c.Expect(std::memcmp(reused.view->vertices.data(),first.view->vertices.data(),first.view->vertices.size()*sizeof(first.view->vertices[0]))==0
				&&std::memcmp(reused.view->triangles.data(),first.view->triangles.data(),first.view->triangles.size()*sizeof(first.view->triangles[0]))==0,
				"Every admitted native float and index must remain byte-identical.");
			r.reference.frameId=3;r.reference.originGeneration=3;
			const auto again=Renderer::PrepareOceanView(r,reused.view);
			c.Expect(again.Succeeded()&&again.view->geometryReused,"A reused frame can itself supply bounded next-frame geometry.");
		});
		registry.Add("Water.Outdoor.Ocean.PackedWaveTickKeepsExactNativeUpload", [](TestContext& c) {
			using namespace Renderer::Vulkan;
			auto request = Request(c);
			Water::WaterOutdoorAuthoredInput authored;
			authored.preset = Water::WaterPreset::Ocean;
			authored.boundary.bottomDepthMetres = authored.waves.referenceDepthMetres = 80;
			authored.waves.still = false;
			authored.waves.swellEnabled = true;
			const double waveNumber = 2 * std::acos(-1.0) / 24;
			authored.waves.swell = {{Water::WaveBand::Swell, std::sqrt(9.80665 * waveNumber * std::tanh(waveNumber * 80)), .15, {1, 0}, 0}};
			const auto body = Water::PrepareWaterOutdoorBody(*request.state->bodies[0], authored, {});
			c.Expect(body.Succeeded(), "Prepare a real animated Ocean owner.");
			auto state = std::make_shared<Water::WaterSurfaceState>(*request.state);
			state->bodies = {body.body};
			request.state = state;
			const auto initial = Renderer::PrepareOceanView(request);
			c.Expect(initial.Succeeded(), "The first view must have usable geometry.");
			++request.reference.frameId;
			const auto packed = Renderer::PrepareOceanView(request, initial.view);
			c.Expect(packed.Succeeded(), "A second render frame can prepare the wave sample for its retained mesh.");
			const auto first = Renderer::ReadOceanDisplacedWaveVertices(*packed.view);
			c.Expect(!first.empty(), "Animated reused geometry must produce an exact packed array.");
			++request.reference.frameId;
			const auto held = Renderer::PrepareOceanView(request, packed.view);
			c.Expect(held.Succeeded() && Renderer::ReadOceanDisplacedWaveVertices(*held.view).data() == first.data(),
				"The next render frame at the same Water step borrows the same immutable bytes.");

			auto next = std::make_shared<Water::WaterSurfaceState>(*state);
			next->time = {1, 1, 1.0 / 60};
			++next->publicationRevision;
			request.state = next;
			++request.reference.frameId;
			const auto advanced = Renderer::PrepareOceanView(request, held.view);
			c.Expect(advanced.Succeeded() && Renderer::ReadOceanDisplacedWaveVertices(*advanced.view).data() != first.data(),
				"A new Water step cannot reuse displaced vertices from the previous phase.");

			// Caller-made copies force the scalar packing path. Compare both
			// current and accepted previous native data against that reference.
			const auto upload = [&](std::shared_ptr<const Renderer::OceanPreparedView> view,
				std::shared_ptr<const Renderer::OceanPreparedView> prior) {
				const Renderer::WaterViewPatch patch{0, view->localGeometryOrigin, view};
				const WaterAppearance appearance{{0, 0, 0, .5f}, {0, 0, 0, 1.33f}};
				WaterUploadRequest input;
				input.publication.current = view->state;
				input.token = {view->reference.frameId, 1, 1, view->reference.viewId, 1,
					view->state->publicationRevision, view->state->time.epoch, view->state->time.tick, 0};
				input.identityMode = WaterIdentityMode::ColorOnlyUnselectable;
				input.patches = {&patch, 1};
				input.appearance = {&appearance, 1};
				input.view.extents = {640, 360, 640, 360};
				input.view.recordingTokens[0] = static_cast<std::uint32_t>(view->reference.frameId);
				if (prior)
				{
					input.previousRenderedWater = prior->state;
					input.previousAcceptedNativeFrameId = prior->reference.frameId;
					input.previousRenderedRows.push_back({prior->body, {}, {}, false, prior});
					input.view.state[0] = 1;
					input.view.recordingTokens[2] = static_cast<std::uint32_t>(prior->reference.frameId);
				}
				std::string reason;
				const auto result = PrepareWaterSurfaceUpload(input, reason);
				c.Expect(bool(result), "Both real native upload paths must succeed.");
				return result;
			};
			const auto uncachedNow = std::make_shared<Renderer::OceanPreparedView>(*advanced.view);
			const auto uncachedPrior = std::make_shared<Renderer::OceanPreparedView>(*held.view);
			for (bool temporal : {false, true})
			{
				const auto fast = upload(advanced.view, temporal ? held.view : nullptr);
				const auto scalar = upload(uncachedNow, temporal ? uncachedPrior : nullptr);
				c.Expect(fast->vertices.size() == scalar->vertices.size() && fast->triangles.size() == scalar->triangles.size()
					&& std::memcmp(fast->vertices.data(), scalar->vertices.data(), fast->vertices.size() * sizeof(fast->vertices[0])) == 0
					&& std::memcmp(fast->triangles.data(), scalar->triangles.data(), fast->triangles.size() * sizeof(fast->triangles[0])) == 0,
					"Packed and fallback paths must upload byte-identical current/history vertices and triangle indices.");
				if (temporal)
					c.Expect(fast->vertices.front().previousPosition[3] == 1, "The byte comparison must exercise accepted motion history.");
			}
		});
		registry.Add("Water.Outdoor.Ocean.GeometryReuseRejectsChangedInputsAndCopiedProof", [](TestContext& c) {
			auto original=Request(c);
			const auto first=Renderer::PrepareOceanView(original);c.Expect(first.Succeeded(),"The source geometry must prepare.");
			const auto miss=[&](Renderer::OceanViewRequest changed) {
				changed.reference.frameId=2;
				const auto result=Renderer::PrepareOceanView(changed,first.view);
				c.Expect(!result.Succeeded()||!result.view->geometryReused,"Any changed physical input must run full preparation or reject.");
			};
			auto r=original;r.camera.offsetMetres.x+=.125;miss(r);
			r=original;r.reference.canonicalOrigin.offsetMetres.x+=.125;miss(r);
			r=original;++r.reference.spatialGeneration;miss(r);
			r=original;++r.reference.residencyGeneration;miss(r);
			r=original;++r.reference.viewId;miss(r);
			r=original;++r.reference.outputId;miss(r);
			r=original;++r.outputExtent.x;miss(r);
			r=original;r.requiredRadiusMetres+=1;miss(r);
			r=original;r.topology.finestCellMetres=.5;miss(r);
			r=original;r.topology.maximumDisplacementMetres=.5;miss(r);
			r=original;r.topology.visibleRefinementFocus=r.camera;miss(r);
			r=original;r.topology.waveAttenuationRegion=Water::WaterOceanRefinementRegion{{},r.camera};miss(r);
			r=original;--r.limits.maximumVertices;miss(r);
			r=original;--r.limits.maximumTriangles;miss(r);
			r=original;--r.limits.maximumClipPairs;miss(r);
			r=original;--r.limits.maximumVerificationPairs;miss(r);
			r=original;r.sourceAxes.origin.offsetMetres.x=1;miss(r);
			r=original;std::swap(r.sourceAxes.axisU,r.sourceAxes.axisV);miss(r);
			auto state=std::make_shared<Water::WaterSurfaceState>(*original.state);
			state->bodies[0]=std::make_shared<const Water::WaterPreparedBody>(*state->bodies[0]);r=original;r.state=state;miss(r);
			state=std::make_shared<Water::WaterSurfaceState>(*original.state);++state->time.epoch;r=original;r.state=state;miss(r);
			r=original;r.reference.frameId=2;
			const auto copy=std::make_shared<const Renderer::OceanPreparedView>(*first.view);
			const auto copied=Renderer::PrepareOceanView(r,copy);
			c.Expect(copied.Succeeded()&&!copied.view->geometryReused,"A caller-created packet copy cannot carry the issuing object's reuse certificate.");
		});
		registry.Add("Water.Outdoor.Ocean.GeometryReusePreservesFallbackAndDryRetirement", [](TestContext& c) {
			auto r=Request(c);const auto base=Renderer::PrepareOceanView(r);c.Expect(base.Succeeded(),"Base horizon must prepare.");
			r.limits.maximumTriangles=std::uint32_t(base.view->triangles.size());
			r.topology.visibleRefinementFocus=Renderer::PrepareOceanVisibleRefinementFocus(*r.state->bodies[0]->outdoor->ocean,r.reference,View());
			const auto fallback=Renderer::PrepareOceanView(r);c.Expect(fallback.Succeeded()&&fallback.view->visibleRefinementBudgetLimited,"The actual optional budget must fall back.");
			r.reference.frameId=2;const auto reuse=Renderer::PrepareOceanView(r,fallback.view);
			c.Expect(reuse.Succeeded()&&reuse.view->geometryReused&&reuse.view->visibleRefinementBudgetLimited,"Exact fallback geometry must preserve its explicit limited status.");
			// The fallback case reserves only the unclipped triangle count. Give
			// the separate dry-owner case its ordinary clipping budget.
			r=Request(c);
			auto dryBody=std::make_shared<Water::WaterPreparedBody>();dryBody->identity=r.state->bodies[0]->identity;dryBody->identity.objectId[0]=2;
			dryBody->componentGeneration=dryBody->transformRevision=1;
			const auto island=Request(c,true);
			const auto& exclusions=island.state->bodies[0]->outdoor->ocean->exclusions;
			c.Expect(exclusions.size()==1,"The canonical dry fixture must prepare one exclusion.");
			dryBody->boundary=exclusions.front();
			auto withDry=std::make_shared<Water::WaterSurfaceState>(*r.state);withDry->bodies.push_back(dryBody);r.state=withDry;
			r.inlandDryRegions.push_back({dryBody->identity,1,1,dryBody->boundary});r.reference.frameId=3;
			const auto clipped=Renderer::PrepareOceanView(r);c.Expect(clipped.Succeeded()&&!clipped.view->dryRegions.empty()&&clipped.view->clipPairs>0,"Current exact dry membership must prepare and clip the visible geometry.");
			r.reference.frameId=4;const auto sameDry=Renderer::PrepareOceanView(r,clipped.view);c.Expect(sameDry.Succeeded()&&sameDry.view->geometryReused,"A live exact dry owner may reuse verified clipping.");
			r.state=base.view->state;r.reference.frameId=5;
			const auto retired=Renderer::PrepareOceanView(r,sameDry.view);
			c.Expect(!retired.Succeeded()&&retired.reason==Renderer::OceanViewReason::StaleOwner,"A retired dry owner must reject rather than borrow old clipping proof.");
		});
		registry.Add("Water.Outdoor.Ocean.AuthoredWaveMaskRefinesOutsideCameraRing", [](TestContext &context) {
			auto request = Request(context);
			const auto original = Renderer::PrepareOceanView(request);
			context.Expect(original.Succeeded(), "The original horizon must prepare.");
			const Scene::WorldPosition minimum{{}, {34, 0, 14}}, maximum{{}, {36, 0, 16}};
			request.topology.waveAttenuationRegion = Water::WaterOceanRefinementRegion{minimum, maximum};
			const auto masked = Renderer::PrepareOceanView(request);
			context.Expect(masked.Succeeded(), "The authored mask adds a bounded detached topology region.");
			const auto &a = *original.view->topology;
			const auto &b = *masked.view->topology;
			context.Expect(a.rootOrigin == b.rootOrigin && a.coveredRadiusMetres == b.coveredRadiusMetres &&
				b.patches.size() > a.patches.size(), "An off-camera-ring mask preserves exactly the original horizon reach.");
			const auto origin = Scene::LocalizeWorldPosition(minimum, b.rootOrigin, 1024);
			const auto limit = Scene::LocalizeWorldPosition(maximum, b.rootOrigin, 1024);
			context.Expect(origin.Succeeded() && limit.Succeeded(), "Both mask corners localize to the retained root.");
			std::size_t covered = 0;
			for (const auto &patch : b.patches)
			{
				const double size = std::ldexp(request.topology.finestCellMetres, patch.level);
				const double x = patch.x * request.topology.finestCellMetres, z = patch.z * request.topology.finestCellMetres;
				if (x < limit.offsetMetres.x && z < limit.offsetMetres.z && x + size > origin.offsetMetres.x && z + size > origin.offsetMetres.z)
				{
					++covered;
					context.Expect(patch.level == 0, "Every intersecting leaf resolves the authored mask at the finest spacing.");
				}
			}
			context.Expect(covered == 64, "The fixed two-metre mask covers 64 quarter-metre leaves.");
		});
		registry.Add("Water.Outdoor.Ocean.VisibleFocusRejectsInvalidDryAndParallelRays",
					 [](TestContext& c)
					 {
						 auto r = Request(c);
						 const auto& ocean = *r.state->bodies[0]->outdoor->ocean;
						 c.Expect(!Renderer::PrepareOceanVisibleRefinementFocus(ocean, r.reference, glm::mat4{0}),
								  "A singular view must not add a focus.");
						 c.Expect(!Renderer::PrepareOceanVisibleRefinementFocus(ocean, r.reference, View({1, 5, 12})),
								  "A horizontal center ray must leave the camera mesh alone.");
						 c.Expect(!Renderer::PrepareOceanVisibleRefinementFocus(ocean, r.reference, View({1, 6, 12})),
								  "A sea intersection behind the camera cannot add density.");
						 auto dry = Request(c, true);
						 c.Expect(!Renderer::PrepareOceanVisibleRefinementFocus(*dry.state->bodies[0]->outdoor->ocean,
																				dry.reference, View()),
								  "The actual island exclusion must reject a dry center intersection.");
					 });
		registry.Add(
			"Water.Outdoor.Ocean.VisibleFocusPreservesHorizonAndBalancedStitches",
			[](TestContext& c)
			{
				auto r = Request(c);
				const auto base = Renderer::PrepareOceanView(r);
				c.Expect(base.Succeeded(), "The original camera mesh must prepare.");
				r.topology.visibleRefinementFocus = Renderer::PrepareOceanVisibleRefinementFocus(
					*r.state->bodies[0]->outdoor->ocean, r.reference, View());
				c.Expect(bool(r.topology.visibleRefinementFocus), "The true visible center must intersect wet sea.");
				const auto focused = Renderer::PrepareOceanView(r);
				c.Expect(focused.Succeeded() && !focused.view->visibleRefinementBudgetLimited,
						 "This bounded focus must fit normal budgets.");
				const auto& a = *base.view->topology;
				const auto& b = *focused.view->topology;
				c.Expect(a.rootOrigin == b.rootOrigin && a.rootExtentUnits == b.rootExtentUnits &&
							 a.levels == b.levels && a.coveredRadiusMetres == b.coveredRadiusMetres,
						 "Density must not shrink or shift true horizon coverage.");
				c.Expect(a.settings.refinementRadiusCells == b.settings.refinementRadiusCells &&
							 !a.settings.visibleRefinementFocus,
						 "The base camera ring and retained original owner stay unchanged.");
				c.Expect(focused.view->triangles.size() > base.view->triangles.size() &&
							 focused.view->triangles.size() <= r.limits.maximumTriangles,
						 "Additional visible geometry obeys the same exact triangle budget.");
				for (const auto& x : b.patches)
					for (const auto& y : b.patches)
					{
						auto sx = 1u << x.level, sy = 1u << y.level;
						bool adjacent =
							((x.x + sx == y.x || y.x + sy == x.x) &&
							 std::max(x.z, y.z) < std::min(x.z + sx, y.z + sy)) ||
							((x.z + sx == y.z || y.z + sy == x.z) && std::max(x.x, y.x) < std::min(x.x + sx, y.x + sy));
						if (adjacent)
							c.Expect(std::abs(int(x.level) - int(y.level)) <= 1,
									 "Every shared edge keeps the exact dyadic 2:1 balance.");
					}
			});
		registry.Add("Water.Outdoor.Ocean.OptionalFocusBudgetRetainsExactBaseMesh",
					 [](TestContext& c)
					 {
						 auto r = Request(c);
						 const auto base = Renderer::PrepareOceanView(r);
						 c.Expect(base.Succeeded(), "The initial camera mesh must prepare.");
						 r.limits.maximumTriangles = std::uint32_t(base.view->triangles.size());
						 r.topology.visibleRefinementFocus = Renderer::PrepareOceanVisibleRefinementFocus(
							 *r.state->bodies[0]->outdoor->ocean, r.reference, View());
						 const auto fallback = Renderer::PrepareOceanView(r);
						 c.Expect(fallback.Succeeded() && fallback.view->visibleRefinementBudgetLimited,
								  "Optional density exhaustion must explicitly retain the viable base route.");
						 c.Expect(
							 Renderer::SameOceanTopologyForPrior(*base.view, *fallback.view) &&
								 fallback.view->triangles.size() == base.view->triangles.size(),
							 "Fallback must use the exact original geometry and horizon, not relax authored budgets.");
						 c.Expect(!base.view->visibleRefinementBudgetLimited &&
									  !base.view->topology->settings.visibleRefinementFocus,
								  "Fallback cannot mutate the retained original owner.");
						 r.topology.visibleRefinementRadiusCells = 0;
						 const auto malformed = Renderer::PrepareOceanView(r);
						 c.Expect(malformed.Succeeded() && !malformed.view->visibleRefinementBudgetLimited &&
									  Renderer::SameOceanTopologyForPrior(*base.view, *malformed.view),
								  "A rejected optional focus must preserve the base without reporting a false budget failure.");
					 });
	}
} // namespace TerraEngine::Tests
