// Isolated numerical controls over declared exact finite-grid coverage.
#include "TestHarness.h"
#include "Water/WaterFoam.h"
#include "Water/WaterFoamLogical.h"
#include "Water/WaterShoreDepthAsset.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <numeric>
#include <limits>
#include <bit>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		FoamWetMask Domain(std::uint32_t width,std::uint32_t height)
		{
			FoamWetMask mask; mask.body.objectId[0]=1u;
			mask.body.sceneGeneration=mask.body.objectGeneration=mask.body.authoredRevision=1u;
			mask.revision=7u;mask.width=width;mask.height=height;mask.spacingMetres=1.0;
			const auto n=std::size_t(width)*height;mask.wet.assign(n,1u);mask.attenuation.assign(n,1.0);
			mask.rightOpen.resize(n);mask.upOpen.resize(n);
			for(std::size_t i=0;i<n;++i) {mask.rightOpen[i]=i%width+1u<width;mask.upOpen[i]=i/width+1u<height;}
			return mask;
		}
		std::shared_ptr<const FoamField> Empty(TestContext& c,const FoamWetMask& mask)
		{
			const auto field=CreateWaterFoamField(mask,{1u,10u,1.0});
			c.Expect(field.Succeeded(),"The bounded exact-mask fixture must create a real foam owner.");return field.value;
		}
		FoamSettings NoDecay() { FoamSettings s;s.decayPerSecond=0.0;s.retirementThreshold=0.0;return s; }
		std::shared_ptr<const FoamPublication> Advance(TestContext& c,std::shared_ptr<const FoamField> field,
			const std::vector<glm::dvec2>& velocities,std::vector<FoamDeposit> deposits,double elapsed=0.1,FoamSettings settings=NoDecay())
		{
			const auto result=AdvanceWaterFoam(field,field->domain->body,field->domain->revision,
				{field->time.epoch,field->time.tick+1u,field->time.seconds+elapsed},velocities,deposits,settings);
			c.Expect(result.Succeeded(),"Qualified detached foam advancement must succeed.");return result.value;
		}
		double Mass(const std::vector<double>& values) {return std::accumulate(values.begin(),values.end(),0.0);}
		void Near(TestContext& c,double actual,double expected,double tolerance,const char* message)
		{c.Expect(std::isfinite(actual)&&std::abs(actual-expected)<=tolerance,message);}
	}
	void RegisterWaterFoamTests(TestRegistry& registry)
	{
		registry.Add("Water.Foam.ShaderLookupPreservesCellsCarriesAndDryGuards",[](TestContext& c){
			for(unsigned scenario=0;scenario<4;++scenario)
			{
				auto mask=Domain(8,4);mask.wet[3]=0;mask.rightOpen[2]=mask.rightOpen[3]=mask.upOpen[3]=0;
				mask.origin.offsetMetres={-1.3,0,-1.1};Scene::WorldPosition reference;reference.offsetMetres={.1,0,-.3};
				if(scenario==1){reference.cell.x=mask.origin.cell.x=INT64_MAX-2;reference.cell.z=mask.origin.cell.z=INT64_MIN+2;}
				if(scenario==2){reference.cell.x=mask.origin.cell.x=INT64_MAX;reference.offsetMetres.x=32767.5;mask.origin.offsetMetres.x=32758;}
				if(scenario==3){reference.offsetMetres.x=65536.1;mask.origin.offsetMetres.x=65534.7;}
				const auto initial=CreateWaterFoamField(mask,{1,1,1});c.Expect(initial.Succeeded(),"The controlled actual foam field must validate.");
				auto field=*initial.value;for(std::size_t i=0;i<field.crest.size();++i)if(mask.wet[i]){field.crest[i]=double(i%7)/7;field.interaction[i]=double(i%3)/3;}
				WaterFoamCoverageLookup lookup(field,reference);
				for(float x:{-1.f,0.f,.1f,.5f,1.f,7.999f,8.f,32768.f,-32768.f,std::numeric_limits<float>::infinity()})
				for(float z:{-1.f,0.f,.5f,1.f,3.999f})
				{
					const glm::vec3 position{x,0,z};const auto world=Scene::ApplyWorldDelta(reference,{{},glm::dvec3(position)});
					FoamCoverageSample expected;if(world.Succeeded())expected=SampleWaterFoamCoverage(field,world.position);else expected.reason=FoamReason::InvalidInput;
					const auto actual=lookup.Sample(position);
					c.Expect(expected.reason==actual.reason&&expected.inDomain==actual.inDomain&&expected.wet==actual.wet
						&&std::bit_cast<std::uint64_t>(expected.coverage)==std::bit_cast<std::uint64_t>(actual.coverage),"Shader-local lookup must exactly retain checked world/cell selection, dry masks and coverage bits.");
				}
				field.crest.pop_back();WaterFoamCoverageLookup invalid(field,reference);
				c.Expect(invalid.Sample({}).reason==FoamReason::InvalidMask,"Malformed field layout cannot bypass original scalar validation.");
			}
		});
		registry.Add("Water.Foam.StationaryFastPathMatchesExplicitZeroFlux", [](TestContext& context) {
			auto mask = Domain(11, 7);
			mask.attenuation[42] = .5;
			const auto initial = Empty(context, mask);
			const std::vector<FoamDeposit> deposits{
				{10, 1, 42, FoamDepositKind::Interaction, .7},
				{10, 2, 9, FoamDepositKind::Crest, .2}};
			const FoamSettings settings;
			const auto explicitFlow = Advance(context, initial, std::vector<glm::dvec2>(mask.wet.size(), {0, 0}), deposits, .1, settings);
			const auto still = Advance(context, initial, {}, deposits, .1, settings);
			context.Expect(still && explicitFlow && still->previous == explicitFlow->previous
				&& still->current->crest == explicitFlow->current->crest
				&& still->current->interaction == explicitFlow->current->interaction
				&& still->currentCoverage == explicitFlow->currentCoverage,
				"Zero-mean-current optimization must apply identical deposits, clock decay and optical coverage.");
		});
		registry.Add("Water.Foam.SurfaceSuppressesIsolatedCrestStamps", [](TestContext& c) {
			auto mask = Domain(6, 2);
			mask.rightOpen[4] = 0;
			mask.presentationAttenuation.assign(mask.wet.size(), 1.0);
			mask.presentationAttenuation[1] = 0.5;
			auto field = *Empty(c, mask);
			// One real connected crest, two cells separated by a barrier, and
			// one isolated probe. A wake can still originate in a single cell.
			field.crest[1] = 0.8;
			field.crest[2] = 0.6;
			field.crest[4] = field.crest[5] = 0.9;
			field.crest[9] = 0.7;
			field.interaction[4] = 0.35;
			const WaterFoamCoverageLookup surface(field, mask.origin);
			Near(c, surface.SampleForSurface({1.5f, 0, 0.5f}).coverage, 0.3, 1e-15,
				"Connected crests preserve optical attenuation while limiting point brightness.");
			Near(c, surface.SampleForSurface({4.5f, 0, 0.5f}).coverage, 0.35, 1e-15,
				"Blocked crest neighbors cannot support each other, and the wake stays visible.");
			Near(c, surface.SampleForSurface({5.5f, 0, 0.5f}).coverage, 0.0, 1e-15,
				"An unsupported crest on the opposite side of the barrier stays hidden.");
			const auto isolated = surface.SampleForSurface({3.5f, 0, 1.5f});
			c.Expect(isolated.wet && isolated.coverage == 0.0, "An isolated stamp disappears without changing wetness.");
			Near(c, SampleWaterFoamCoverage(field, {{}, {3.5, 0, 1.5}}).coverage, 0.7, 1e-15,
				"The optical filter does not erase transported crest density.");
		});
		registry.Add("Water.Foam.SeparateDepositsRespectAuthoredAttenuation",[](TestContext& c){
			auto mask=Domain(3,1);mask.attenuation[1]=0.25;const auto field=Empty(c,mask);
			const auto result=Advance(c,field,std::vector<glm::dvec2>(3),{{10,1,1,FoamDepositKind::Crest,0.8},{10,2,1,FoamDepositKind::Interaction,0.4}});
			Near(c,result->current->crest[1],0.2,1e-15,"Crest deposition uses authored foam attenuation.");
			Near(c,result->current->interaction[1],0.1,1e-15,"Interaction deposition remains independently attributable.");
			c.Expect(result->previous==field&&field->crest[1]==0.0&&result->currentCoverage[1]==1u
				&&result->previousCoverage[1]==0u,"Detached advancement retains previous owner and explicit changed coverage.");
		});
		registry.Add("Water.Foam.PresentationMaskDoesNotChangeDensityOrWetness",[](TestContext& c){
			auto mask=Domain(3,1);mask.presentationAttenuation={1.0,.25,0.0};const auto field=Empty(c,mask);
			const auto deposited=Advance(c,field,std::vector<glm::dvec2>(3),{{10,1,1,FoamDepositKind::Crest,.8}});
			Scene::WorldPosition point;point.offsetMetres={1.5,0,.5};
			const auto visible=SampleWaterFoamCoverage(*deposited->current,point);
			Near(c,deposited->current->crest[1],.8,1e-15,"Presentation masks must not secretly alter physical transport density.");
			Near(c,visible.coverage,.2,1e-15,"The optical mask is applied exactly once at presentation.");
			c.Expect(visible.reason==FoamReason::None&&visible.inDomain&&visible.wet,"Optical attenuation does not turn real water into dry geometry.");
			const auto moved=Advance(c,deposited->current,std::vector<glm::dvec2>(3,{1,0}),{});
			point.offsetMetres.x=2.5;const auto hidden=SampleWaterFoamCoverage(*moved->current,point);
			c.Expect(moved->current->crest[2]>0&&hidden.wet&&hidden.coverage==0,"Advected foam stays transported but cannot appear in an authored zero-visibility cell.");
			Near(c,Mass(moved->current->crest),.8,1e-14,"The presentation mask cannot destroy or create transported density.");
		});
		registry.Add("Water.Foam.PresentationMaskIsCopiedAndValidated",[](TestContext& c){
			auto mask=Domain(2,1);mask.presentationAttenuation={1,.5};const auto field=Empty(c,mask);mask.presentationAttenuation[0]=0;
			c.Expect(field->domain->presentationAttenuation[0]==1,"Detached publication retains a copied authored optical mask.");
			mask.presentationAttenuation={1};c.Expect(!CreateWaterFoamField(mask,{1,10,1}).Succeeded(),"A truncated optional mask must reject atomically.");
			mask.presentationAttenuation={1,std::numeric_limits<double>::quiet_NaN()};c.Expect(!CreateWaterFoamField(mask,{1,10,1}).Succeeded(),"Nonfinite optical weights cannot publish.");
		});
		registry.Add("Water.Foam.AuthoredDomainCopiesMasksAndRejectsForeignResources",[](TestContext& c){
			auto body=std::make_shared<WaterPreparedBody>();body->identity=Domain(1,1).body;body->componentGeneration=body->transformRevision=1;
			WaterBoundaryInput boundary;boundary.poolSizeMetres={6,6};const auto prepared=PrepareWaterBoundary(boundary,{});c.Expect(prepared.Succeeded(),"Use the actual finite boundary authority.");body->boundary=prepared.boundary;
			WaterResourceIdentity asset;asset.assetId[0]=2;asset.generation=5;body->resources={asset};
			auto root=std::make_shared<WaterSurfaceState>();root->sceneGeneration=root->publicationRevision=1;root->time={1,10,1};root->bodies={body};
			const auto grid=WaterFoamFiniteGrid(*body,1,7);c.Expect(bool(grid),"The original bounded grid must prepare.");std::vector<double> formation(36,1),presentation(36,1);formation[14]=.5;presentation[14]=.2;
			FoamDomainMaskInput masks{formation,presentation,asset};const auto domain=PrepareWaterFoamDomain(root,body,*grid,masks);
			c.Expect(domain.reason==FoamOwnerReason::None&&domain.value&&domain.value->maskResource==asset,"A copied authored mask retains the exact source identity.");
			formation[14]=0;presentation[14]=0;c.Expect(domain.value->mask->attenuation[14]==.5&&domain.value->mask->presentationAttenuation[14]==.2,"Later producer edits cannot mutate published masks.");
			masks.resource.generation++;c.Expect(PrepareWaterFoamDomain(root,body,*grid,masks).reason==FoamOwnerReason::Stale,"An unretained asset generation cannot replace a current mask.");
			masks.resource=asset;masks.presentationAttenuation=std::span<const double>(presentation).first(35);const auto invalid=PrepareWaterFoamDomain(root,body,*grid,masks);c.Expect(!invalid.value&&invalid.reason==FoamOwnerReason::Invalid,"A truncated mask rejects without partial publication.");
			c.Expect(domain.value->mask->attenuation[14]==.5,"Rejected preparation preserves the preceding immutable domain.");
		});
		registry.Add("Water.Foam.ShoreAssetOpticalWeightsShareTheRealDepthStencil",[](TestContext& c){
			nlohmann::json json={{"schemaVersion",1},{"assetId","e5100000000000000000000000000001"},{"width",2},{"height",2},{"origin",{{"cell",{{"x","0"},{"y","0"},{"z","0"}}},{"offsetMetres",{0,0,0}}}},{"sampleSpacingMetres",{1,1}},{"depthMetres",{1,2,3,4}}};
			const WaterResourceIdentity resource{*ParseUUID("e5100000000000000000000000000001"),5};
			const auto legacy=DecodeWaterShoreDepthAsset(json.dump(),resource);c.Expect(bool(legacy.input),"Original seven-key assets must remain accepted.");
			const auto base=PrepareWaterShoreDepth(*legacy.input);Scene::WorldPosition point;point.offsetMetres={.5,0,.5};const auto unmasked=SampleWaterShoreDepth(base.field.get(),point,9);
			c.Expect(unmasked.foamAttenuation==1&&base.field->foamAttenuation.empty(),"Omitted optical samples retain unity without allocating an extra mask.");
			json["foamAttenuation"]={1,.5,0,.5};const auto decoded=DecodeWaterShoreDepthAsset(json.dump(),resource);c.Expect(bool(decoded.input),"The optional v1 optical array must decode on the same actual asset identity.");
			const auto prepared=PrepareWaterShoreDepth(*decoded.input);const auto sample=SampleWaterShoreDepth(prepared.field.get(),point,9);
			Near(c,sample.foamAttenuation,.5,1e-15,"Optical samples use the same four-node bilinear weights.");
			c.Expect(sample.depthMetres==unmasked.depthMetres&&sample.gradient==unmasked.gradient&&sample.resource==resource,"An optical mask cannot modify physical depth, slope or resource identity.");
			json["depthMetres"][0]=nullptr;const auto missing=DecodeWaterShoreDepthAsset(json.dump(),resource);c.Expect(bool(missing.input),"Missing physical samples retain the established explicit fallback rule.");const auto gap=PrepareWaterShoreDepth(*missing.input);const auto fallback=SampleWaterShoreDepth(gap.field.get(),point,9);
			c.Expect(fallback.foamAttenuation==1&&fallback.depthMetres==9&&fallback.diagnostic==WaterDepthDiagnostic::MissingSamples,"An incomplete physical stencil cannot partially blend optical weights.");
			json["foamAttenuation"]={1,.5,2,.5};c.Expect(!DecodeWaterShoreDepthAsset(json.dump(),resource).input,"Out-of-range authored optical samples must reject atomically.");
			json.erase("foamAttenuation");json["unknownMask"]={1,1,1,1};c.Expect(!DecodeWaterShoreDepthAsset(json.dump(),resource).input,"An unknown eighth member is not silently treated as an optical mask.");
		});
		registry.Add("Water.Foam.CurrentMovesMassAndCentroidWithoutCreatingFoam",[](TestContext& c){
			const auto field=Empty(c,Domain(5,1));const std::vector<glm::dvec2> still(5),flow(5,{1,0});
			const auto deposited=Advance(c,field,still,{{10,1,1,FoamDepositKind::Crest,0.5}});
			const auto moved=Advance(c,deposited->current,flow,{});
			Near(c,Mass(moved->current->crest),0.5,1e-14,"Open wet transfers conserve mass below saturation.");
			Near(c,moved->current->crest[1],0.45,1e-14,"Upwind source loses the physically specified flux.");
			Near(c,moved->current->crest[2],0.05,1e-14,"The downstream cell receives that same flux.");
			double center=0;for(std::size_t i=0;i<5;++i)center+=double(i)*moved->current->crest[i];
			Near(c,center/0.5,1.1,1e-13,"Foam centroid follows the supplied1m/s flow over0.1s.");
		});
		registry.Add("Water.Foam.DryCutoutAndClosedCorridorNeverTransmit",[](TestContext& c){
			auto mask=Domain(5,1);mask.wet[2]=0u;mask.rightOpen[1]=mask.rightOpen[2]=0u;
			auto state=Empty(c,mask);const std::vector<glm::dvec2> flow(5,{4,0}),still(5);
			state=Advance(c,state,still,{{10,1,0,FoamDepositKind::Crest,0.5},{10,2,2,FoamDepositKind::Crest,0.5}})->current;
			for(unsigned i=0;i<20;++i)state=Advance(c,state,flow,{})->current;
			c.Expect(state->crest[2]==0.0&&state->crest[3]==0.0&&state->crest[4]==0.0,
				"Neither dry deposition nor transport may cross a closed cutout barrier.");
			Near(c,Mass(state->crest),0.5,1e-12,"Closed wet shore gates retain bounded mass without leaking across land.");
			auto corridor=Domain(2,1);corridor.rightOpen[0]=0u;
			const auto blocked=Advance(c,Empty(c,corridor),std::vector<glm::dvec2>(2,{10,0}),{{10,1,0,FoamDepositKind::Crest,0.4}});
			c.Expect(blocked->current->crest[1]==0.0,"A geometry-certified closed corridor blocks transfer even with two wet endpoint cells.");
		});
		registry.Add("Water.Foam.DecayAndThresholdRetireCoverage",[](TestContext& c){
			const auto field=Empty(c,Domain(1,1));const std::vector<glm::dvec2> still(1);
			const auto deposited=Advance(c,field,still,{{10,1,0,FoamDepositKind::Interaction,0.8}});
			FoamSettings settings;settings.maximumElapsedSeconds=2.0;settings.decayPerSecond=std::log(2.0);
			const auto faded=Advance(c,deposited->current,still,{},1.0,settings);
			Near(c,faded->current->interaction[0],0.4,1e-15,"Foam decays exponentially at the declared physical rate.");
			settings.decayPerSecond=50.0;settings.retirementThreshold=1e-6;
			const auto retired=Advance(c,faded->current,still,{},1.0,settings);
			c.Expect(retired->current->interaction[0]==0.0&&retired->currentCoverage[0]==0u&&retired->previousCoverage[0]==1u,
				"Expired foam is exact zero while prior coverage survives for temporal rejection.");
		});
		registry.Add("Water.Foam.EventPermutationIsBitwiseDeterministic",[](TestContext& c){
			const auto field=Empty(c,Domain(3,2));const std::vector<glm::dvec2> flow(6,{0.3,0.1});
			std::vector<FoamDeposit> deposits{{10,7,0,FoamDepositKind::Crest,0.1},{10,3,0,FoamDepositKind::Crest,0.2},{10,8,1,FoamDepositKind::Interaction,0.3}};
			const auto first=Advance(c,field,flow,deposits);std::reverse(deposits.begin(),deposits.end());const auto second=Advance(c,field,flow,deposits);
			c.Expect(first->current->crest==second->current->crest&&first->current->interaction==second->current->interaction
				&&first->currentCoverage==second->currentCoverage,"Stable event ordering must make input permutation bitwise deterministic.");
		});
		registry.Add("Water.Foam.InvalidStaleAndSaturatedInputsLeaveOwnerUntouched",[](TestContext& c){
			const auto field=Empty(c,Domain(2,2));const auto before=field->crest;const std::vector<glm::dvec2> flow(4,{100,100});
			const WaterTime target{1,11,1.1};auto wrong=field->domain->body;++wrong.authoredRevision;
			c.Expect(AdvanceWaterFoam(field,wrong,7,target,flow,{}).reason==FoamReason::StaleIdentity,"Stale body generation must reject.");
			c.Expect(AdvanceWaterFoam(field,field->domain->body,8,target,flow,{}).reason==FoamReason::StaleIdentity,"Stale mask revision must reject.");
			c.Expect(AdvanceWaterFoam(field,field->domain->body,7,{2,11,1.1},flow,{}).reason==FoamReason::InvalidTime,"A different timeline cannot borrow foam history.");
			auto settings=NoDecay();settings.maximumSubsteps=1;
			c.Expect(AdvanceWaterFoam(field,field->domain->body,7,target,flow,{},settings).reason==FoamReason::Saturated,"Insufficient CFL budget rejects the whole step.");
			const std::vector<FoamDeposit> duplicate{{10,1,0,FoamDepositKind::Crest,0.1},{10,1,1,FoamDepositKind::Crest,0.1}};
			c.Expect(AdvanceWaterFoam(field,field->domain->body,7,target,flow,duplicate).reason==FoamReason::DuplicateEvent,"One stable event cannot deposit twice in one channel.");
			c.Expect(field->crest==before&&field->time.tick==10u,"Every rejected preparation leaves the old immutable owner unchanged.");
		});
		registry.Add("Water.Foam.MaskCopyAndRetirementRetainExactHistory",[](TestContext& c){
			auto mask=Domain(2,1);const auto field=Empty(c,mask);mask.wet[0]=0u;
			c.Expect(field->domain->wet[0]==1u,"Later caller edits cannot mutate a retained exact mask.");
			const auto deposited=Advance(c,field,std::vector<glm::dvec2>(2),{{10,1,0,FoamDepositKind::Crest,0.4}});
			const auto retired=RetireWaterFoam(deposited->current);
			c.Expect(retired.Succeeded()&&!retired.value->current&&retired.value->previous==deposited->current
				&&retired.value->previousCoverage[0]==1u&&retired.value->currentCoverage[0]==0u,
				"Disable/delete publishes no new foam and retains old coverage until actual borrowers retire.");
		});
		registry.Add("Water.Foam.InvalidMaskCannotOpenDryTransfer",[](TestContext& c){
			auto mask=Domain(2,1);mask.wet[1]=0u;
			c.Expect(!CreateWaterFoamField(mask,{1,10,1}).Succeeded(),"A transfer gate with a dry endpoint is invalid, never silently repaired.");
			mask=Domain(2,1);mask.rightOpen[1]=1u;
			c.Expect(!CreateWaterFoamField(mask,{1,10,1}).Succeeded(),"A gate beyond the outer grid must reject before any indexed access.");
			mask=Domain(2,1);mask.origin={{std::numeric_limits<std::int64_t>::max(),0,0},{32767.0,0,0}};
			c.Expect(!CreateWaterFoamField(mask,{1,10,1}).Succeeded(),"A canonical grid whose far bound overflows must reject before publishing a mask owner.");
		});
	}
}
