// CPU owner/transport contracts. These tests do not manufacture a completed
// provider trajectory or claim native fragment coverage.
#include "TestHarness.h"
#include "Water/WaterInteractionFoam.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterWaveEffectsPublication.h"
#include <numeric>
#include <cmath>
namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		struct Fixture
		{
			std::shared_ptr<WaterSurfaceState> source,target;
			std::shared_ptr<const WaterFoamDomain> domain;
			WaterFoamOwnerSettings settings;
			explicit Fixture(TestContext& c)
			{
				WaterPreparedBody authored;authored.identity.objectId[0]=7;
				authored.identity.sceneGeneration=authored.identity.objectGeneration=authored.identity.authoredRevision=1;
				authored.componentGeneration=authored.transformRevision=1;
				WaterOutdoorAuthoredInput input;input.preset=WaterPreset::River;
				input.river.knots={{{-2,0},0,4,1,1.5},{{2,0},0,4,1,1.5}};
				const auto prepared=PrepareWaterOutdoorBody(authored,input,{});c.Expect(prepared.Succeeded(),"Real straight River geometry must prepare.");
				source=std::make_shared<WaterSurfaceState>();source->sceneGeneration=1;source->publicationRevision=10;source->time={2,10,1};source->bodies={prepared.body};
				target=std::make_shared<WaterSurfaceState>(*source);target->publicationRevision=11;target->time={2,11,1.1};
				const auto grid=WaterFoamFiniteGrid(*prepared.body,1,1);c.Expect(bool(grid),"A real finite River supplies the bounded foam grid.");
				const auto ready=PrepareWaterFoamDomain(source,prepared.body,*grid);c.Expect(bool(ready.value),"Real banks qualify the exact wet-cell/corridor domain.");domain=ready.value;
				settings.maximumCrestProbes=0;settings.transport.decayPerSecond=0;settings.transport.retirementThreshold=0;
			}
			std::uint32_t Wet() const {for(std::uint32_t i=0;i<domain->mask->wet.size();++i)if(domain->mask->wet[i]&&domain->mask->rightOpen[i])return i;throw TestFailure("No eligible wet River transfer face.");}
		};
		struct LocalFixture
		{
			std::shared_ptr<WaterSurfaceState> source,target;
			std::shared_ptr<const WaterPreparedBody> body;
			WaterFoamOwnerSettings settings;
			explicit LocalFixture(TestContext& c,bool lakeHole=false)
			{
				WaterPreparedBody authored;authored.identity.objectId[0]=17;authored.identity.sceneGeneration=authored.identity.objectGeneration=authored.identity.authoredRevision=1;authored.componentGeneration=authored.transformRevision=1;
				WaterOutdoorAuthoredInput input;input.preset=lakeHole?WaterPreset::Lake:WaterPreset::River;
				input.river.knots={{{-45,0},0,12,1.5,1.5},{{45,0},0,12,1.5,1.5}};
				if(lakeHole){input.boundary.outer.vertices={{-45,-6},{45,-6},{45,6},{-45,6}};input.boundary.cutouts={{{{-.1,-.5},{.1,-.5},{.1,.5},{-.1,.5}}}};}
				const auto ready=PrepareWaterOutdoorBody(authored,input,{});c.Expect(ready.Succeeded(),"Original-sized finite outdoor body must prepare.");body=ready.body;
				source=std::make_shared<WaterSurfaceState>();source->sceneGeneration=1;source->publicationRevision=20;source->time={3,20,2};source->bodies={body};target=std::make_shared<WaterSurfaceState>(*source);target->publicationRevision++;target->time={3,21,2.1};
				settings.maximumCrestProbes=0;settings.transport.decayPerSecond=0;settings.transport.retirementThreshold=0;
			}
			WaterInteractionMark Mark(TestContext& c,double x,double z=0) const
			{
				const auto point=Scene::ApplyWorldDelta({},{{},{x,0,z}});c.Expect(point.Succeeded(),"Local source canonical position must exist.");const auto sample=SampleWaterSurfaceBody(*source,body->identity,point.position);c.Expect(sample.Succeeded()&&sample.sample.has_value(),"Real source mark must be wet in the exact retained outdoor body.");
				WaterInteractionMark mark;mark.body=body->identity;mark.componentGeneration=mark.transformRevision=1;mark.time=source->time;mark.sequence=1;mark.position=sample.sample->surfacePosition;mark.intensity=.5;return mark;
			}
			void Next(){source=target;target=std::make_shared<WaterSurfaceState>(*source);target->publicationRevision++;target->time.tick++;target->time.seconds+=.1;}
		};
		double Density(const WaterFoamLogicalState& state){return std::accumulate(state.current->interaction.begin(),state.current->interaction.end(),0.0);}

	}
	void RegisterWaterInteractionFoamTests(TestRegistry& registry)
	{
		registry.Add("Water.InteractionFoam.RealRiverAdvectsPreviousTickDeposits",[](TestContext& c){
			Fixture f(c);const auto cell=f.Wet();const auto& mask=*f.domain->mask;
			const auto point=Scene::ApplyWorldDelta(mask.origin,{{},{(cell%mask.width+.5)*mask.spacingMetres,0,(cell/mask.width+.5)*mask.spacingMetres}});
			c.Expect(point.Succeeded(),"The real selected wet cell has a canonical position.");
			WaterInteractionMark mark;mark.body=f.domain->body->identity;mark.componentGeneration=mark.transformRevision=1;
			mark.position=point.position;mark.time=f.source->time;mark.sequence=3;mark.intensity=.5;
			std::vector<FoamDeposit> deposits;c.Expect(PrepareWaterInteractionFoam(std::span(&mark,1),mask,f.source->time,1,deposits)==InteractionReason::None&&deposits.size()==1,"Existing mark adapter preserves source tick N.");
			const auto result=AdvanceWaterFoamOwner({},f.domain,f.target,f.source->time,f.settings,{},deposits);
			c.Expect(result.reason==FoamOwnerReason::None&&result.value&&result.value->current,"External optical deposits must use real River transport.");
			const auto& density=result.value->current->interaction;
			c.Expect(density[cell]>.44&&density[cell]<.46&&density[cell+1]>.049&&density[cell+1]<.051,"One metre/second River carries the exact 0.1-second fraction across a real wet face.");
			c.Expect(std::abs(std::accumulate(density.begin(),density.end(),0.0)-.5)<1e-12,"No-decay transfer conserves deposited optical density.");
		});
		registry.Add("Water.InteractionFoam.DryCellsCannotReceiveAndStaleTicksRollback",[](TestContext& c){
			Fixture f(c);std::uint32_t dry=0;while(dry<f.domain->mask->wet.size()&&f.domain->mask->wet[dry])++dry;
			c.Expect(dry<f.domain->mask->wet.size(),"Actual finite banks exclude at least one grid cell.");
			FoamDeposit deposit{f.source->time.tick,1,dry,FoamDepositKind::Interaction,.5};
			const auto dryResult=AdvanceWaterFoamOwner({},f.domain,f.target,f.source->time,f.settings,{},std::span(&deposit,1));
			c.Expect(dryResult.value&&std::accumulate(dryResult.value->current->interaction.begin(),dryResult.value->current->interaction.end(),0.0)==0,"Dry authored bank cells never receive foam.");
			const auto prior=dryResult.value;deposit.sourceTick--;
			const auto rejected=AdvanceWaterFoamOwner(prior,f.domain,f.target,f.source->time,f.settings,{},std::span(&deposit,1));
			c.Expect(rejected.reason==FoamOwnerReason::Stale&&rejected.value==prior,"A stale source tick retains the complete usable owner before same-time shortcut.");
		});
		registry.Add("Water.InteractionFoam.RequiresConsecutiveImmutableTarget",[](TestContext& c){
			Fixture f(c);auto empty=PrepareWaterInteractionFoamSources({},f.source,f.target,f.domain,{});
			c.Expect(empty.reason==InteractionFoamReason::None&&empty.sources&&empty.sources->deposits.empty(),"Absent genuine contacts create no invented deposit.");
			f.target->time.tick++;
			const auto stale=PrepareWaterInteractionFoamSources({},f.source,f.target,f.domain,{});
			c.Expect(stale.reason==InteractionFoamReason::Stale&&!stale.sources,"A skipped Water tick cannot relabel old marks as current foam input.");
		});
		registry.Add("Water.InteractionFoam.ClassifierAloneCannotInventProviderCompletion",[](TestContext& c){
			Fixture f(c);auto contacts=std::make_shared<WaterNativeContactPublication>();contacts->surface=f.source;
			contacts->guard.sceneGeneration=1;contacts->guard.waterEpoch=2;contacts->inputGeneration=1;
			auto schedule=std::make_shared<WaterPhysicsSchedule>();schedule->guard=contacts->guard;contacts->schedule=schedule;
			WaterNativeContactRow row;row.recipe.source={{},1,1,1};row.recipe.source.objectId[0]=42;
			WaterInteractionMark mark;mark.body=f.domain->body->identity;mark.componentGeneration=mark.transformRevision=1;
			mark.source=row.recipe.source;mark.time=f.source->time;mark.sequence=1;mark.providerTick=7;mark.intensity=.5;
			row.observedMarks.push_back(mark);auto context=std::make_shared<WaterInteractionContactFrame>();
			context->water=f.source;context->source=mark.source;context->contact.reason=ContactDraft::Reason::Complete;
			context->step.providerTick=7;context->step.waterEpoch=2;context->step.waterTick=10;
			// A real sequence association alone still cannot certify an applied step.
			context->step.world={{7},1};context->step.frame={{1},1};row.recipe.frame=context->step.frame;
			row.observedContexts.push_back({1,2,context});
			contacts->rows.push_back(row);const std::array recipes{row.recipe};
			const auto rejected=PrepareWaterInteractionFoamSources(contacts,f.source,f.target,f.domain,recipes);
			c.Expect(rejected.reason==InteractionFoamReason::Stale&&!rejected.sources,"A classifier flag with no actual retained native completion is not foam authority.");
		});
		registry.Add("Water.InteractionFoam.OriginalLargeRiverUsesExactLocalDetail",[](TestContext& c){
			LocalFixture f(c);c.Expect(!WaterFoamFiniteGrid(*f.body,.1,1),"The original90x12m whole grid exceeds the existing bounds.");const auto mark=f.Mark(c,-20);
			const auto local=PrepareWaterFoamLocalDomain(f.source,f.body,std::span(&mark,1),{},.1,.1,65536);
			c.Expect(local.reason==FoamOwnerReason::None&&local.domain&&local.domain->sourceLocal&&local.domain->mask->spacingMetres==.1&&local.domain->mask->wet.size()<2048,"Actual source receives bounded local detail without coarsening the original spacing.");
			std::vector<FoamDeposit> deposits;c.Expect(PrepareWaterInteractionFoam(std::span(&mark,1),*local.domain->mask,f.source->time,1,deposits)==InteractionReason::None&&deposits.size()==1,"Actual wet local cell receives the existing typed optical deposit.");
			const auto advanced=AdvanceWaterFoamOwner({},local.domain,f.target,f.source->time,f.settings,{},deposits);
			c.Expect(advanced.value&&std::abs(Density(*advanced.value)-.5)<1e-12,"Local River transport conserves density without a computational edge wall.");
		});
		registry.Add("Water.InteractionFoam.LocalRelocationPreservesEveryLiveCell",[](TestContext& c){
			LocalFixture f(c);auto mark=f.Mark(c,-20);const auto first=PrepareWaterFoamLocalDomain(f.source,f.body,std::span(&mark,1),{},.1,.1,65536);std::vector<FoamDeposit> deposits;c.Expect(PrepareWaterInteractionFoam(std::span(&mark,1),*first.domain->mask,f.source->time,1,deposits)==InteractionReason::None,"Qualified local mark deposit must prepare.");
			const auto advanced=AdvanceWaterFoamOwner({},first.domain,f.target,f.source->time,f.settings,{},deposits);c.Expect(bool(advanced.value),"Original local source must advance.");const auto original=advanced.value;f.Next();auto wrong=std::make_shared<WaterFoamLogicalState>(*original);auto wrongField=std::make_shared<FoamField>(*original->current);auto wrongMask=std::make_shared<FoamWetMask>(*wrongField->domain);wrongMask->rightOpen[0]=!wrongMask->rightOpen[0];wrongField->domain=wrongMask;wrong->current=wrongField;const auto staleMask=PrepareWaterFoamLocalDomain(f.source,f.body,{},wrong,.1,.1,65536);c.Expect(staleMask.reason==FoamOwnerReason::Stale&&!staleMask.domain,"A different copied transfer mask cannot borrow local-domain authority.");const auto reused=PrepareWaterFoamLocalDomain(f.source,f.body,{},original,.1,.1,65536);c.Expect(reused.reason==FoamOwnerReason::None&&reused.reused&&reused.domain==first.domain,"Zero-margin guard reuses the actual immutable domain while support stays inside.");mark=f.Mark(c,-16);
			const auto moved=PrepareWaterFoamLocalDomain(f.source,f.body,std::span(&mark,1),original,.1,.1,65536);
			c.Expect(moved.reason==FoamOwnerReason::None&&moved.prior&&moved.prior!=original&&moved.domain!=first.domain,"Source movement prepares a detached aligned window.");
			c.Expect(std::abs(Density(*moved.prior)-Density(*original))<1e-15&&original->domain==first.domain,"Relocation copies all positive density exactly and leaves retained owners untouched.");
			const auto next=AdvanceWaterFoamOwner(moved.prior,moved.domain,f.target,f.source->time,f.settings,{},{});c.Expect(next.value&&std::abs(Density(*next.value)-.5)<1e-12,"The rehomed density continues genuine River current advection.");
			const std::array distant{f.Mark(c,-40),f.Mark(c,40)};const auto capacity=PrepareWaterFoamLocalDomain(f.source,f.body,distant,original,.1,.1,65536);c.Expect(capacity.reason==FoamOwnerReason::Capacity&&!capacity.domain&&capacity.prior==original,"Widely separated sources reject rather than coarse sampling or dropping a live tail.");
		});
		registry.Add("Water.InteractionFoam.LocalDryCutoutAndRetirement",[](TestContext& c){
			LocalFixture f(c,true);auto mark=f.Mark(c,-.3);const auto local=PrepareWaterFoamLocalDomain(f.source,f.body,std::span(&mark,1),{},.1,.1,65536);c.Expect(bool(local.domain),"A real hole-bearing Lake prepares local detail.");const auto& mask=*local.domain->mask;
			const auto hole=Scene::LocalizeWorldPosition({},mask.origin,1000);c.Expect(hole.Succeeded(),"The dry hole has an exact local grid address.");const auto x=std::uint32_t(std::floor(hole.offsetMetres.x/mask.spacingMetres)),z=std::uint32_t(std::floor(hole.offsetMetres.z/mask.spacingMetres));const auto i=std::size_t(z)*mask.width+x;c.Expect(i<mask.wet.size()&&!mask.wet[i]&&!mask.rightOpen[i]&&!mask.upOpen[i],"Actual excluded cells and their transfer faces stay dry.");
			std::vector<FoamDeposit> deposits;c.Expect(PrepareWaterInteractionFoam(std::span(&mark,1),mask,f.source->time,1,deposits)==InteractionReason::None,"Actual local mark must map to the checked mask.");f.settings.transport.decayPerSecond=1000;f.settings.transport.retirementThreshold=1e-8;
			const auto faded=AdvanceWaterFoamOwner({},local.domain,f.target,f.source->time,f.settings,{},deposits);c.Expect(faded.value&&Density(*faded.value)==0,"Stopped optical density retires through the existing solver threshold.");f.Next();const auto idle=PrepareWaterFoamLocalDomain(f.source,f.body,{},faded.value,.1,.1,65536);c.Expect(idle.reason==FoamOwnerReason::Disabled&&!idle.domain,"No source and no density allocates no new local domain.");
		});
		registry.Add("Water.InteractionFoam.PublicationRetainsLocalTailWithoutNewMarks",[](TestContext& c){
			LocalFixture f(c);auto mark=f.Mark(c,-20);const auto local=PrepareWaterFoamLocalDomain(f.source,f.body,std::span(&mark,1),{},.1,.1,65536);std::vector<FoamDeposit> deposits;c.Expect(PrepareWaterInteractionFoam(std::span(&mark,1),*local.domain->mask,f.source->time,1,deposits)==InteractionReason::None,"Retained tail source must prepare.");const auto advanced=AdvanceWaterFoamOwner({},local.domain,f.target,f.source->time,f.settings,{},deposits);c.Expect(bool(advanced.value),"Local tail initial transport must exist.");f.Next();auto prior=std::make_shared<WaveEffectsPublication>();prior->currentWater=f.source;WaveEffectsBody row;row.body=f.body;row.gate=WaveEffectsBodyGate::Prepared;row.interactionOnly=row.foamEnabled=true;row.domain=local.domain;row.foam=advanced.value;prior->bodies.push_back(row);WaveEffectsSettings settings;settings.foam=f.settings;
			const auto result=PrepareWaveEffectsPublication(f.target,f.source,prior,settings,{});c.Expect(result.reason==WaveEffectsReason::None&&result.candidate&&result.candidate->bodies[0].foam,"Publication advances retained local foam after new contacts stop.");c.Expect(result.candidate->bodies[0].domain->sourceLocal&&std::abs(Density(*result.candidate->bodies[0].foam)-.5)<1e-12,"The original oversized body remains local while conserving its real tail.");
		});

		registry.Add("Water.InteractionFoam.AmbientBudgetPrecedesOptionalLocalDetail",[](TestContext& c){
			LocalFixture f(c);WaterPreparedBody authored;authored.identity=f.body->identity;authored.identity.objectId[0]=99;authored.componentGeneration=authored.transformRevision=1;
			WaterOutdoorAuthoredInput input;input.preset=WaterPreset::Lake;input.boundary.outer.vertices={{-2,-2},{2,-2},{2,2},{-2,2}};input.waves.still=false;input.waves.swellEnabled=true;WaveSource wave;wave.amplitudeMetres=.01;wave.angularFrequency=1;input.waves.swell.push_back(wave);
			const auto position=Scene::ApplyWorldDelta({},{{},{100,0,0}});c.Expect(position.Succeeded(),"Independent ambient body's canonical origin exists.");const auto ambient=PrepareWaterOutdoorBody(authored,input,position.position);c.Expect(ambient.Succeeded(),"Independent actual ambient Lake prepares.");f.source->bodies.push_back(ambient.body);f.target->bodies=f.source->bodies;
			auto mark=f.Mark(c,-20);const auto local=PrepareWaterFoamLocalDomain(f.source,f.body,std::span(&mark,1),{},.1,.1,65536);std::vector<FoamDeposit> deposits;c.Expect(PrepareWaterInteractionFoam(std::span(&mark,1),*local.domain->mask,f.source->time,1,deposits)==InteractionReason::None,"Actual local source deposition prepares.");const auto advanced=AdvanceWaterFoamOwner({},local.domain,f.target,f.source->time,f.settings,{},deposits);c.Expect(bool(advanced.value),"Local tail must exist before checking shared budget.");f.Next();
			auto prior=std::make_shared<WaveEffectsPublication>();prior->currentWater=f.source;WaveEffectsBody old;old.body=f.body;old.interactionOnly=old.foamEnabled=true;old.domain=local.domain;old.foam=advanced.value;prior->bodies.push_back(old);WaveEffectsSettings settings;settings.foam=f.settings;const auto grid=WaterFoamFiniteGrid(*ambient.body,.1,1);c.Expect(bool(grid),"Ambient work has its original full finite grid.");settings.maximumTotalCells=grid->width*grid->height;
			const auto result=PrepareWaveEffectsPublication(f.target,f.source,prior,settings,{});c.Expect(result.reason==WaveEffectsReason::None&&result.candidate&&result.candidate->bodies.size()==2,"Optional local capacity cannot reject ambient publication.");c.Expect(result.candidate->bodies[0].interactionCapacityLimited&&result.candidate->bodies[0].retiredDensity==advanced.value->current&&!result.candidate->bodies[0].foam,"Local capacity remains explicit and retains the old density for retirement.");c.Expect(result.candidate->bodies[1].gate==WaveEffectsBodyGate::Prepared&&result.candidate->bodies[1].domain&&!result.candidate->bodies[1].domain->sourceLocal&&result.candidate->reservedCells==settings.maximumTotalCells,"Later-sorted ambient body retains its complete original grid allocation.");
		});

	}
}
