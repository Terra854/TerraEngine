// Detached exact geometry and copied native contract regressions. These cases
// do not manufacture a provider completion or claim a rendered/Applied impulse.
#include "TestHarness.h"
#include "Water/WaterPiecewiseContact.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterBoundary.h"
#include <cmath>
namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		void Need(bool value,const char* why){if(!value)throw TestFailure(why);}
		Scene::WorldPosition Point(glm::dvec3 value){const auto p=Scene::ApplyWorldDelta({},{{},value});Need(p.Succeeded(),"Canonical fixture point prepares.");return p.position;}
		ContactDraft::SourceKey Source(){return {{2},1,1,1};}
		ContactDraft::StepKey Step(){return {{{7},1},{{1},1},1,7,1};}
		std::shared_ptr<WaterSurfaceState> Outdoor(WaterPreset preset,bool hole=false,bool ridge=false)
		{
			WaterPreparedBody metadata;metadata.identity={{1},1,1,1};metadata.componentGeneration=metadata.transformRevision=1;
			WaterOutdoorAuthoredInput input;input.preset=preset;input.waves=MakeDefaultWaterAuthoredWaves(preset);
			input.boundary.outer.vertices={{-3,-3},{3,-3},{3,3},{-3,3}};input.boundary.bottomDepthMetres=2;
			if(hole)input.boundary.cutouts={{{{-.5,-.5},{.5,-.5},{.5,.5},{-.5,.5}}}};
			input.river.knots={{{-3,0},0,4,1,2},{{3,0},1,4,1,2}};
			if(ridge)input.river.knots={{{-3,0},0,4,1,2},{{0,0},1,4,1,2},{{3,0},0,4,1,2}};
			const auto prepared=PrepareWaterOutdoorBody(metadata,input,{});Need(prepared.Succeeded(),"Actual typed calm outdoor body prepares.");
			auto root=std::make_shared<WaterSurfaceState>();root->sceneGeneration=root->publicationRevision=1;root->time={7,1,1./60};root->bodies={prepared.body};return root;
		}
		WaterPiecewiseContactResult Line(std::shared_ptr<const WaterSurfaceState> root,glm::dvec3 from,glm::dvec3 to,double elapsed=1)
		{
			const WaterContactLinearPiece line{Point(from),Point(to),0,1};return PrepareWaterPiecewiseContact(root,Source(),Source(),Step(),{},{&line,1},elapsed,.02);
		}
	}
	void RegisterWaterOutdoorContactTests(TestRegistry& registry)
	{
		registry.Add("Water.OutdoorContact.CalmLakeCutoutAndSignedCrossings",[](TestContext&){
			const auto root=Outdoor(WaterPreset::Lake,true);Need(IsCalmFiniteWaterContactBody(*root->bodies[0]),"Real calm Lake domain is eligible.");
			const auto hole=Line(root,{-2,-.1,.2},{2,-.1,.2});Need(hole.contact&&hole.contact->contact.events.size()==2,"Actual dry hole creates Exit then Entry despite both wet endpoints.");
			const auto& e=hole.contact->contact.events;Need(e[0].transition==ContactDraft::Transition::Exit&&e[1].transition==ContactDraft::Transition::Entry&&!e[0].observation.wet&&e[1].observation.wet,"Original reducer keeps actual dry/wet observations across Lake cutout.");
			bool exitCut=false,entryCut=false;for(const auto& probe:hole.contact->probes)if(probe.transitionBoundary){exitCut|=probe.transitionBoundary->fraction==.375;entryCut|=probe.transitionBoundary->fraction==.625;}Need(exitCut&&entryCut,"Exact original shoreline cut metadata is retained without changing Pool footprint-event policy.");
			const auto vertical=Line(root,{-2,.25,.2},{-2,-.25,.2});Need(vertical.contact&&vertical.contact->contact.events.size()==1&&std::abs(vertical.contact->contact.events[0].fraction-.48)<1e-12,"Uniform Lake top crossing uses exact signed hysteresis root.");
		});
		registry.Add("Water.OutdoorContact.RiverUsesActualSlopingTriangleTop",[](TestContext&){
			const auto root=Outdoor(WaterPreset::River);const auto contact=Line(root,{-2,.5,.3},{2,.5,.3});
			Need(contact.contact&&contact.contact->contact.events.size()==1,"A horizontal actor crosses the real rising River top, not a flat Pool plane.");
			const auto& e=contact.contact->contact.events[0];Need(e.transition==ContactDraft::Transition::Entry&&std::abs(e.fraction-.485)<1e-11,"Actual strip affine top yields the analytic hysteresis fraction.");
			Need(std::abs(e.observation.surface.surfacePosition.offsetMetres.y-.49)<1e-11,"Transition retained sampled surface is the exact authored strip top.");
			Need(contact.contact->probes.size()>4,"Real strip diagonal partitions are retained even with a globally planar top.");
			const auto folded=Outdoor(WaterPreset::River,false,true);const auto overRidge=Line(folded,{-2,.5,.3},{2,.5,.3});
			Need(overRidge.contact&&overRidge.contact->contact.events.size()==2,"A genuine top-slope change cannot be flattened across a River knot.");
			const auto& ridgeEvents=overRidge.contact->contact.events;Need(ridgeEvents[0].transition==ContactDraft::Transition::Entry&&ridgeEvents[1].transition==ContactDraft::Transition::Exit&&std::abs(ridgeEvents[0].fraction-.1175)<1e-11&&std::abs(ridgeEvents[1].fraction-.8975)<1e-11,"Each retained triangle plane owns its analytic signed crossing fraction.");
		});
		registry.Add("Water.OutdoorContact.RiverRelativeCurrentAndFiniteShore",[](TestContext&){
			const auto root=Outdoor(WaterPreset::River);const auto contact=Line(root,{-2,.1,.3},{2,.1,.3});Need(bool(contact.contact),"Calm River continuous path classifies.");
			bool observed=false;for(const auto& observation:contact.contact->contact.observations)if(observation.wet){const auto expected=glm::dvec3(4,0,0)-observation.surface.meanCurrentMetresPerSecond;Need(glm::length(observation.relativeToFluid-expected)<1e-12&&observation.surface.meanCurrentMetresPerSecond.x>0,"Relative fluid velocity retains actual authored downstream current.");observed=true;}Need(observed,"At least one real wet River sample is retained.");
			const auto dry=Line(root,{-2,.1,3},{2,.1,3});Need(dry.contact&&dry.contact->contact.events.empty(),"Outside actual banks cannot become a River contact.");
		});
		registry.Add("Water.OutdoorContact.ActiveUncertifiedAndOverlappingBodiesReject",[](TestContext&){
			const auto root=Outdoor(WaterPreset::Lake);auto body=std::make_shared<WaterPreparedBody>(*root->bodies[0]);auto outdoor=std::make_shared<WaterPreparedOutdoorBody>(*body->outdoor);auto field=std::make_shared<WaterPreparedWaveField>(*outdoor->waveField);field->maximumDisplacementMetres=.1;outdoor->waveField=field;body->outdoor=outdoor;root->bodies={body};
			Need(!IsCalmFiniteWaterContactBody(*body)&&!Line(root,{-2,.2,.3},{-2,-.2,.3}).contact,"Active surface rejects without pretending continuous moving-wave authority.");
			outdoor->waveField.reset();Need(!IsCalmFiniteWaterContactBody(*body),"Missing prepared wave authority cannot masquerade as still.");
			auto overlap=Outdoor(WaterPreset::River);overlap->bodies.push_back(overlap->bodies.front());Need(!Line(overlap,{-2,.5,.3},{2,.5,.3}).contact,"Ambiguous multiple enabled recipients reject the entire packet.");
			const auto lake=Outdoor(WaterPreset::Lake);body=std::make_shared<WaterPreparedBody>(*lake->bodies[0]);body->resources.push_back({{9},1});Need(!IsCalmFiniteWaterContactBody(*body),"Uncertified linked-depth/resource domain stays rejected.");
		});
		registry.Add("Water.OutdoorContact.PoolOriginalSignedPathRetained",[](TestContext&){
			WaterBoundaryInput input;const auto boundary=PrepareWaterBoundary(input,{});Need(boundary.Succeeded(),"Actual Pool boundary prepares.");auto body=std::make_shared<WaterPreparedBody>();body->identity={{1},1,1,1};body->componentGeneration=body->transformRevision=1;body->boundary=boundary.boundary;
			auto root=std::make_shared<WaterSurfaceState>();root->sceneGeneration=root->publicationRevision=1;root->time={7,1,1./60};root->bodies={body};const auto contact=Line(root,{0,.2,0},{0,-.2,0});Need(contact.contact&&contact.contact->contact.events.size()==1&&std::abs(contact.contact->contact.events[0].fraction-.475)<1e-12,"Existing exact Pool signed crossing remains unchanged.");
		});
		registry.Add("Water.OutdoorContact.CopiedKinematicAdaptersRetainNativeGates",[](TestContext&){
			// These are copied structural contracts, not a fabricated native run.
			// Installed Jolt trajectory/serial receipts are a separate parent gate.
			using namespace Physics;using namespace Physics::Backend;
			for(const auto preset:{WaterPreset::Lake,WaterPreset::River}){
				const auto root=Outdoor(preset);PhysicsKinematicTranslation motion;motion.participant={{{7},1,0,1},{2},1,1};motion.frame={{1},1};motion.request={{{7},1},1,1.f/60,1};motion.commandId=motion.nativeAuthoritySerial=1;motion.completed=motion.targetAccepted=true;motion.status=PhysicsKinematicTrajectoryStatus::Completed;
				motion.pre.handle=motion.post.handle=motion.participant.body;motion.pre.objectId=motion.post.objectId={2};motion.pre.objectGeneration=motion.post.objectGeneration=motion.pre.componentGeneration=motion.post.componentGeneration=1;motion.pre.motionType=motion.post.motionType=PhysicsMotionType::Kinematic;
				motion.pre.pose.position=preset==WaterPreset::Lake?PhysicsVector3{-2,.2f,.3f}:PhysicsVector3{-2,.5f,.3f};motion.post.pose.position=preset==WaterPreset::Lake?PhysicsVector3{-2,-.2f,.3f}:PhysicsVector3{2,.5f,.3f};motion.pre.linearVelocity=motion.post.linearVelocity=preset==WaterPreset::Lake?PhysicsVector3{0,-24,0}:PhysicsVector3{240,0,0};motion.worldHalfExtents={.02f,.02f,.02f};
				const auto result=PrepareWaterKinematicContact(motion,root,Source(),Source(),{},{},{},.02,.01);Need(result.contact&&result.reason==WaterKinematicContactReason::Ready,"Completed fixed-rotation copied target delegates to exact calm outdoor partition.");motion.completed=false;Need(!PrepareWaterKinematicContact(motion,root,Source(),Source(),{},{},{},.02,.01).contact,"Missing provider completion never grants outdoor contact authority.");
			}
		});
	}
}
