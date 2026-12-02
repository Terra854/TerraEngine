// WaterPoolTests.cpp - CPU-only checks of the actual immutable still sampler.
// Disturbance settling/reflection needs its production solver and is not mocked.
#include "TestHarness.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterPresets.h"
#include "Water/WaterDisturbance.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		std::shared_ptr<const WaterPreparedBody> Pool(TestContext& context, WaterBoundaryInput input,
			std::uint8_t marker = 1u, std::int32_t priority = 0)
		{
			const auto prepared = PrepareWaterBoundary(input, {});
			context.Expect(prepared.Succeeded(), "The original authored pool must prepare through the actual kernel.");
			auto body = std::make_shared<WaterPreparedBody>();
			body->identity.objectId[0] = marker;
			body->identity.sceneGeneration = body->identity.objectGeneration = body->identity.authoredRevision = 1u;
			body->componentGeneration=body->transformRevision=1u;
			body->boundary = prepared.boundary; body->priority = priority;
			return body;
		}
		WaterSurfaceState Surface(std::vector<std::shared_ptr<const WaterPreparedBody>> bodies)
		{
			WaterSurfaceState state; state.sceneGeneration = 1u; state.publicationRevision = 4u;
			state.time = {2u, 30u, 0.5}; state.bodies = std::move(bodies); return state;
		}
		void Wet(TestContext& context, const WaterSurfaceState& state, glm::dvec3 point, bool expected,
			WaterSampleDomain domain = WaterSampleDomain::Surface)
		{
			const auto sampled = SampleStillWater(state, {{},point}, domain);
			context.Expect(sampled.Succeeded(), "Valid wet/dry input must return a successful actual sample.");
			context.Expect(bool(sampled.sample) == expected, "The sampler must respect authored footprint and vertical limits.");
		}
	}

	namespace
	{
		// All controls call the production-shaped solver, not a copied integrator.
		std::shared_ptr<const WaterRippleFrame> RippleField(TestContext& context,WaterBoundaryInput input)
		{
			const auto prepared=PreparePoolBoundary(input,{});
			context.Expect(prepared.Succeeded(),"The checked pool boundary must prepare for a ripple domain.");
			WaterBodyIdentity identity;identity.objectId[0]=1u;
			identity.sceneGeneration=identity.objectGeneration=identity.authoredRevision=1u;
			const auto result=CreateWaterRippleField(identity,prepared.geometry.boundary,{}, {1,0,0});
			context.Expect(result.Succeeded(),"The actual detached ripple solver must create a qualified field.");
			return result.current;
		}
		WaterRippleImpulse RipplePulse(TestContext& context,const WaterRippleFrame& frame,double x,double z,std::uint8_t source=1u)
		{
			WaterRippleImpulse impulse;impulse.body=frame.grid->identity;impulse.sourceId[0]=source;
			impulse.sequence=1u;impulse.epoch=frame.time.epoch;impulse.targetTick=frame.time.tick+1u;
			const auto position=Scene::ApplyWorldDelta(frame.grid->boundary->waterlineOrigin,{{},{x,0,z}});
			context.Expect(position.Succeeded(),"The original test impulse must have a representable canonical position.");
			impulse.position=position.position;impulse.radiusMetres=0.3;impulse.velocityImpulseMetresPerSecond=0.2;
			return impulse;
		}
		WaterRippleResult RippleStep(TestContext& context,std::shared_ptr<const WaterRippleFrame> previous,
			std::span<const WaterRippleImpulse> impulses={},std::uint32_t substeps=2u)
		{
			auto target=previous->time;++target.tick;target.seconds+=substeps*previous->grid->settings.fixedStepSeconds;
			const auto next=AdvanceWaterRipples(previous,target,substeps,impulses);
			context.Expect(next.Succeeded()&&next.previous==previous,"The actual solver must adopt one complete current/previous step.");
			return next;
		}
		WaterRippleSample RippleAt(TestContext& context,const WaterRippleFrame& frame,double x,double z)
		{
			const auto point=Scene::ApplyWorldDelta(frame.grid->boundary->waterlineOrigin,{{},{x,0,z}});
			context.Expect(point.Succeeded(),"Ripple query point must be representable.");
			const auto sampled=SampleWaterRipple(frame,point.position);
			context.Expect(sampled.reason==WaterRippleReason::None,"Actual ripple sampling must succeed.");return sampled.sample;
		}
	}

	namespace
	{
		WaterSurfaceState DisplacedPool(TestContext& context)
		{
			WaterBoundaryInput input;input.waterlineMetres=1.25;
			const auto body=Pool(context,input);const WaterTime base{9u,0u,0.0},target{9u,1u,1.0/60.0};
			WaterRippleImpulse impulse;impulse.body=body->identity;impulse.sourceId[0]=2u;
			impulse.sequence=1u;impulse.epoch=9u;impulse.targetTick=1u;
			impulse.position=body->boundary->waterlineOrigin;impulse.radiusMetres=0.3;impulse.velocityImpulseMetresPerSecond=0.2;
			const auto controls=std::make_shared<WaterPoolDisturbanceControls>();
			const auto pending=PrepareWaterPoolBodyDisturbance(*body,nullptr,base,{&target,1u},controls,{&impulse,1u});
			context.Expect(pending.reason==WaterRippleReason::PendingPreparation&&!pending.state.frame,
				"The first event must report pending without manufacturing a timed frame before detached resources exist.");
			const auto ready=PrepareWaterPoolResources(*body,controls);
			context.Expect(ready.reason==WaterRippleReason::None&&ready.resources,
				"The time-free worker prewarm must prepare the actual grid/mesh owner before first-event admission.");
			const auto prepared=PrepareWaterPoolBodyDisturbance(*body,nullptr,base,{&target,1u},controls,{&impulse,1u},ready.resources);
			context.Expect(prepared.reason==WaterRippleReason::None&&prepared.state.frame&&prepared.state.mesh,
				"The real disturbance helper must produce a coherent frame/mesh/body row for the unified sampler.");
			WaterSurfaceState state;state.sceneGeneration=1u;state.publicationRevision=7u;
			state.time=target;state.bodies={body};state.disturbances={prepared.state};return state;
		}
		WaterStillSample UnifiedAt(TestContext& context,const WaterSurfaceState& state,glm::dvec3 point)
		{
			const auto sampled=SampleWaterSurface(state,{{},point});
			context.Expect(sampled.Succeeded()&&sampled.sample.has_value(),"The actual unified wet surface must sample.");return *sampled.sample;
		}
	}

	void RegisterWaterPoolTests(TestRegistry& registry)
	{
		registry.Add("Water.Pool.OrdinarySizesAndOuterEdges", [](TestContext& context) {
			for(const glm::dvec2 size : {glm::dvec2{2.0,3.0}, glm::dvec2{25.0,10.0}})
			{
				WaterBoundaryInput input; input.poolSizeMetres = size;
				const auto state = Surface({Pool(context,input)});
				Wet(context,state,{0,0,0},true);
				Wet(context,state,{size.x*0.5,0,0},true);
				Wet(context,state,{size.x*0.5+0.01,0,0},false);
				Wet(context,state,{0,0,-size.y*0.5},true);
				Wet(context,state,{0,0,-size.y*0.5-0.01},false);
			}
		});
		registry.Add("Water.Pool.CutoutInteriorAndBoundaryAreDry", [](TestContext& context) {
			WaterBoundaryInput input; input.poolSizeMetres = {6.0,6.0};
			input.cutouts = {{{{-1.0,-1.0},{1.0,-1.0},{1.0,1.0},{-1.0,1.0}}}};
			const auto state = Surface({Pool(context,input)});
			Wet(context,state,{0,0,0},false);
			Wet(context,state,{1.0,0,0},false);
			Wet(context,state,{1.01,0,0},true);
			Wet(context,state,{-1.0,-0.5,-1.0},false,WaterSampleDomain::Volume);
		});
		registry.Add("Water.Pool.VolumeExitsAndSurfaceQueryHaveDistinctDomains", [](TestContext& context) {
			WaterBoundaryInput input; input.waterlineMetres = 2.0; input.bottomDepthMetres = 1.5;
			const auto state = Surface({Pool(context,input)});
			Wet(context,state,{0,2.1,0},true);
			Wet(context,state,{0,2.1,0},false,WaterSampleDomain::Volume);
			Wet(context,state,{0,2.0,0},true,WaterSampleDomain::Volume);
			Wet(context,state,{0,0.5,0},true,WaterSampleDomain::Volume);
			Wet(context,state,{0,0.49,0},false,WaterSampleDomain::Volume);
			Wet(context,state,{0,0.49,0},false);
			Wet(context,state,{1.01,1.0,0},false,WaterSampleDomain::Volume);
		});
		registry.Add("Water.Pool.StillSampleRetainsIdentityTickAndZeroMotion", [](TestContext& context) {
			WaterBoundaryInput input; input.waterlineMetres = 1.25;
			const auto body = Pool(context,input); const auto state = Surface({body});
			const auto sampled = SampleStillWater(state, {{},{0.25,2.0,0.5}});
			context.Expect(sampled.Succeeded() && sampled.sample.has_value(), "The original pool center must sample wet.");
			const auto& sample = *sampled.sample;
			context.Expect(sample.identity == body->identity && sample.time.epoch == state.time.epoch
				&& sample.time.tick == state.time.tick && sample.time.seconds == state.time.seconds,
				"Gameplay samples must identify their exact immutable body and published time.");
			context.Expect(sample.surfacePosition == Scene::WorldPosition{{},{0.25,1.25,0.5}}
				&& sample.normal == glm::dvec3(0,1,0)
				&& sample.surfaceVelocityMetresPerSecond == glm::dvec3(0)
				&& sample.meanCurrentMetresPerSecond == glm::dvec3(0),
				"Still water keeps an authored horizontal level, unit normal and zero motion independently of query height.");
		});
		registry.Add("Water.Pool.OverlapPriorityStableIdAndCutoutEligibility", [](TestContext& context) {
			WaterBoundaryInput input;
			const auto lowId = Pool(context,input,1u), highId = Pool(context,input,2u);
			for(const auto& bodies : {std::vector{highId,lowId},std::vector{lowId,highId}})
			{
				const auto sampled = SampleStillWater(Surface(bodies), {});
				context.Expect(sampled.Succeeded() && sampled.sample && sampled.sample->identity == lowId->identity,
					"Equal-priority selection must use stable UUID, independent of source order.");
			}
			const auto higher = Pool(context,input,3u,10);
			const auto selected = SampleStillWater(Surface({lowId,higher}), {});
			context.Expect(selected.Succeeded() && selected.sample && selected.sample->identity == higher->identity,
				"Authored higher priority wins before stable ID.");
			input.cutouts = {{{{-0.25,-0.25},{0.25,-0.25},{0.25,0.25},{-0.25,0.25}}}};
			const auto excluded = Pool(context,input,4u,20);
			const auto fallback = SampleStillWater(Surface({excluded,lowId}), {});
			context.Expect(fallback.Succeeded() && fallback.sample && fallback.sample->identity == lowId->identity,
				"A high-priority body's dry hole must not suppress eligible water from another body.");
		});
		registry.Add("Water.Pool.UndisturbedRippleFieldIsExactlyStill",[](TestContext& context){
			const auto defaults=MakeWaterPoolDefaults(WaterPoolReferenceSize::Plunge);
			context.Expect(!defaults.motion.ambientWavesEnabled&&!defaults.motion.windRipplesEnabled
				&&defaults.motion.meanCurrentMetresPerSecond==glm::dvec2(0),"Ordinary pool defaults must be exact ambient still controls.");
			auto field=RippleField(context,defaults.boundary);const auto retained=field;
			for(unsigned i=0;i<1800u;++i)
			{
				field=RippleStep(context,field).current;
				context.Expect(field->tiles.empty(),"Thirty seconds without an impulse must allocate no active disturbance tiles.");
			}
			const auto sample=RippleAt(context,*field,0,0);
			context.Expect(sample.wet&&sample.displacementMetres==0.0&&sample.verticalVelocityMetresPerSecond==0.0
				&&sample.gradient==glm::dvec2(0)&&retained->tiles.empty()&&retained->time.tick==0u,
				"Still evolution must preserve authored level, zero motion/gradient and retained immutable input.");
		});
		registry.Add("Water.Pool.RippleHeightDerivativeAndVelocityAreDirectlyConsistent",[](TestContext& context){
			const auto field=RippleField(context,WaterBoundaryInput{});const auto pulse=RipplePulse(context,*field,0,0);
			const auto next=RippleStep(context,field,{&pulse,1u},1u);const double x=0.073,z=0.083,epsilon=1e-5;
			const auto sample=RippleAt(context,*next.current,x,z);
			context.Expect(sample.wet&&std::abs(sample.displacementMetres)>1e-8,"The parity witness must have real nonzero displaced height.");
			const double dx=(RippleAt(context,*next.current,x+epsilon,z).displacementMetres
				-RippleAt(context,*next.current,x-epsilon,z).displacementMetres)/(2*epsilon);
			const double dz=(RippleAt(context,*next.current,x,z+epsilon).displacementMetres
				-RippleAt(context,*next.current,x,z-epsilon).displacementMetres)/(2*epsilon);
			context.Expect(std::abs(sample.gradient.x-dx)<1e-8&&std::abs(sample.gradient.y-dz)<1e-8,
				"The CPU surface differential consumed for normals must match its actual sampled displacement.");
			const double velocity=(sample.displacementMetres-RippleAt(context,*field,x,z).displacementMetres)
				/field->grid->settings.fixedStepSeconds;
			context.Expect(std::abs(sample.verticalVelocityMetresPerSecond-velocity)<1e-10,
				"Reported surface velocity must match the actual last-substep height change including height damping.");
		});
		registry.Add("Water.Pool.ReflectedRippleMatchesIndependentMirroredSource",[](TestContext& context){
			WaterBoundaryInput input;auto pool=RippleField(context,input);
			input.outer.vertices={{-3,-1.5},{1,-1.5},{1,1.5},{-3,1.5}};
			auto mirror=RippleField(context,input),open=mirror;
			const auto pulse=RipplePulse(context,*pool,-0.7,0);
			const std::array symmetric{RipplePulse(context,*mirror,-0.7,0,1u),RipplePulse(context,*mirror,-1.3,0,2u)};
			const auto control=RipplePulse(context,*open,-0.7,0);
			pool=RippleStep(context,pool,{&pulse,1u}).current;mirror=RippleStep(context,mirror,symmetric).current;
			open=RippleStep(context,open,{&control,1u}).current;
			double independentResponse=0.0,mirrorError=0.0;
			for(unsigned i=0;i<120u;++i)
			{
				pool=RippleStep(context,pool).current;mirror=RippleStep(context,mirror).current;open=RippleStep(context,open).current;
				const double p=RippleAt(context,*pool,-0.45,0.05).displacementMetres;
				const double m=RippleAt(context,*mirror,-0.45,0.05).displacementMetres;
				const double o=RippleAt(context,*open,-0.45,0.05).displacementMetres;
				mirrorError=std::max(mirrorError,std::abs(p-m));
				if(i>35u&&i<95u)independentResponse=std::max(independentResponse,std::abs(p-o));
			}
			context.Expect(mirrorError<2.0*pool->grid->settings.retireHeightMetres,
				"No-flux pool reflection must agree with the independent enlarged mirrored-source solution.");
			context.Expect(independentResponse>1e-4,
				"A source-only enlarged control must prove a real returning wall response, not just an outgoing pulse.");
		});
		registry.Add("Water.Pool.LocalDisturbanceSpreadsThenSettlesToAuthoredLevel",[](TestContext& context){
			auto field=RippleField(context,WaterBoundaryInput{});const auto retained=field;
			const auto pulse=RipplePulse(context,*field,0,0);field=RippleStep(context,field,{&pulse,1u}).current;
			context.Expect(!field->tiles.empty(),"A wet impulse must create an actual local disturbance.");double outgoing=0.0;
			for(unsigned i=0;i<1800u;++i)
			{
				field=RippleStep(context,field).current;
				if(i<120u)outgoing=std::max(outgoing,std::abs(RippleAt(context,*field,0.65,0).displacementMetres));
			}
			context.Expect(outgoing>1e-5,"The local impulse must propagate into a separately declared outgoing witness.");
			const auto sample=RippleAt(context,*field,0,0);
			context.Expect(field->tiles.empty()&&sample.displacementMetres==0.0&&sample.gradient==glm::dvec2(0)
				&&sample.verticalVelocityMetresPerSecond==0.0&&retained->tiles.empty(),
				"A stopped disturbance must retire to exact authored stillness without mutating its retained initial state.");
		});
		registry.Add("Water.Pool.DryCutoutRejectsImpulseAndRippleCoverage",[](TestContext& context){
			WaterBoundaryInput input;input.cutouts={{{{-0.2,-0.3},{0.2,-0.3},{0.2,0.3},{-0.2,0.3}}}};
			const auto field=RippleField(context,input);const auto pulse=RipplePulse(context,*field,0,0);
			const auto next=RippleStep(context,field,{&pulse,1u});const auto sample=RippleAt(context,*next.current,0,0);
			context.Expect(next.missedImpulses==1u&&next.current->tiles.empty()&&!sample.wet
				&&sample.displacementMetres==0.0&&sample.gradient==glm::dvec2(0),
				"The same shared dry predicate must exclude impulse deposition and sampled disturbance coverage.");
		});

		registry.Add("Water.Pool.UnifiedDisplacedHeightNormalVelocityMatchesAuthoritativeField",[](TestContext& context){
			const auto state=DisplacedPool(context);const glm::dvec3 point{0.073,10.0,0.083};
			const auto raw=SampleWaterRipple(*state.disturbances.front().frame,{{},point});
			context.Expect(raw.reason==WaterRippleReason::None&&raw.sample.wet&&raw.sample.displacementMetres>1e-6,
				"The unified parity witness must have a real positive displaced crest.");
			const auto sampled=UnifiedAt(context,state,point);
			const auto height=Scene::LocalizeWorldPosition(sampled.surfacePosition,state.bodies.front()->boundary->waterlineOrigin,100.0);
			context.Expect(height.Succeeded()&&std::abs(height.offsetMetres.y-raw.sample.displacementMetres)<1e-12,
				"The gameplay surface position must include the exact authoritative ripple displacement.");
			const double epsilon=1e-5;
			const auto px=UnifiedAt(context,state,point+glm::dvec3{epsilon,0,0}),mx=UnifiedAt(context,state,point-glm::dvec3{epsilon,0,0});
			const auto pz=UnifiedAt(context,state,point+glm::dvec3{0,0,epsilon}),mz=UnifiedAt(context,state,point-glm::dvec3{0,0,epsilon});
			const double dx=(px.surfacePosition.offsetMetres.y-mx.surfacePosition.offsetMetres.y)/(2*epsilon);
			const double dz=(pz.surfacePosition.offsetMetres.y-mz.surfacePosition.offsetMetres.y)/(2*epsilon);
			const auto expectedNormal=glm::normalize(glm::dvec3{-dx,1,-dz});
			context.Expect(glm::length(sampled.normal-expectedNormal)<1e-8
				&&std::abs(sampled.surfaceVelocityMetresPerSecond.y-raw.sample.verticalVelocityMetresPerSecond)<1e-12
				&&sampled.surfaceVelocityMetresPerSecond.x==0.0&&sampled.surfaceVelocityMetresPerSecond.z==0.0,
				"The actual unified normal and local velocity must match that same height field, not the flat baseline.");
			context.Expect(sampled.identity==state.bodies.front()->identity&&sampled.time.tick==state.time.tick
				&&sampled.time.epoch==state.time.epoch&&sampled.meanCurrentMetresPerSecond==glm::dvec3(0),
				"Displacement preserves exact dated body identity and does not invent sustained mean current.");
		});
		registry.Add("Water.Pool.UnifiedVolumeUsesMovingTopAndAuthoredBottom",[](TestContext& context){
			const auto state=DisplacedPool(context);const auto crest=UnifiedAt(context,state,{0.073,10,0.083});
			const double top=crest.surfacePosition.offsetMetres.y;
			context.Expect(top>1.25+1e-6,"The displaced top witness must exceed the authored still waterline.");
			const auto test=[&](glm::dvec3 point,bool expected){
				const auto sample=SampleWaterSurface(state,{{},point},WaterSampleDomain::Volume);
				context.Expect(sample.Succeeded()&&bool(sample.sample)==expected,
					"Unified underwater classification must use moving top, authored bottom and the same wet side boundary.");
			};
			test({0.073,0.5*(1.25+top),0.083},true);
			test({0.073,top+1e-5,0.083},false);
			test({0.073,1.25-1.5,0.083},true);
			test({0.073,1.25-1.5-1e-5,0.083},false);
			test({1.01,1.0,0.083},false);
		});
		registry.Add("Water.Pool.UnifiedNoDisturbanceIsExactStillFallback",[](TestContext& context){
			WaterBoundaryInput input;input.waterlineMetres=1.25;const auto state=Surface({Pool(context,input)});
			for(const auto point:{glm::dvec3{0,2,0},glm::dvec3{1.01,0,0},glm::dvec3{0,-1,0}})
			{
				const auto still=SampleStillWater(state,{{},point}),unified=SampleWaterSurface(state,{{},point});
				context.Expect(still.reason==unified.reason&&still.worldError==unified.worldError&&bool(still.sample)==bool(unified.sample),
					"No-disturbance unified queries must preserve exact still wet/dry/error outcomes.");
				if(still.sample)context.Expect(still.sample->surfacePosition==unified.sample->surfacePosition
					&&still.sample->normal==unified.sample->normal&&still.sample->surfaceVelocityMetresPerSecond==unified.sample->surfaceVelocityMetresPerSecond,
					"No-disturbance fallback must preserve the exact still position, normal and zero velocity.");
			}
		});
		registry.Add("Water.Pool.UnifiedRejectsMismatchedDisturbanceOwnerAndTime",[](TestContext& context){
			const auto original=DisplacedPool(context);
			for(unsigned mismatch=0u;mismatch<4u;++mismatch)
			{
				auto state=original;
				if(mismatch==0u)++state.disturbances.front().componentGeneration;
				if(mismatch==1u)++state.disturbances.front().transformRevision;
				if(mismatch==2u)++state.time.tick;
				if(mismatch==3u)state.disturbances.front().mesh.reset();
				const auto sampled=SampleWaterSurface(state,{{},{0,10,0}});
				context.Expect(!sampled.Succeeded()&&!sampled.sample,
					"An active displaced surface must reject mismatched attachment/transform/tick/mesh proof instead of silently sampling stale height.");
			}
			context.Expect(SampleWaterSurface(original,{{},{0,10,0}}).Succeeded(),
				"Rejected copies must not alter the retained qualified unified surface.");
		});

	}
}
