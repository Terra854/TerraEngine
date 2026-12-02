#include "Water/WaterWaveEffectsPublication.h"
#include "Water/WaterInteractionFoam.h"
#include <algorithm>
#include <cmath>
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/Water/WaterNativeTrace.h"
#include "Tests/Support/Water/WaterPerformanceGpu.h"
#include "Tests/Support/Water/WaterPerformanceReadiness.h"
#endif
namespace TerraEngine::Water
{
	namespace
	{
		bool TimeEqual(WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
		bool ValidRoot(const std::shared_ptr<const WaterSurfaceState>& p){return p&&p->sceneGeneration&&p->publicationRevision&&p->time.epoch&&std::isfinite(p->time.seconds)&&p->time.seconds>=0;}
		const WaveEffectsBody* Find(const WaveEffectsPublication* p,const UUID& id){if(p)for(const auto& row:p->bodies)if(row.body&&row.body->identity.objectId==id)return &row;return nullptr;}
		bool Live(const WaveEffectsBody& row)
		{
			if(row.crests&&!row.crests->spills.empty())return true;
			if(!row.foam||!row.foam->current)return false;
			// Calm bodies release their temporary field after decay reaches zero.
			return !row.interactionOnly||std::ranges::any_of(row.foam->current->interaction,[](double density){return density>0;});
		}
		bool HasInteractionMark(const WaveEffectsInteractionInput& input,WaterTime source,const WaterPreparedBody* body=nullptr)
		{
			if(!input.contacts||input.recipes.empty())return false;
			for(const auto& row:input.contacts->rows)for(const auto& mark:row.observedMarks)
				if(TimeEqual(mark.time,source)&&(!body||mark.body==body->identity))return true;
			return false;
		}
		std::optional<FoamDomainGrid> Grid(const WaterPreparedBody& body,const WaveEffectsSettings& s){return body.outdoor&&body.outdoor->shoreDepth?WaterFoamShoreGrid(body,body.identity.authoredRevision):WaterFoamFiniteGrid(body,s.finiteCellSpacingMetres,body.identity.authoredRevision);}
		bool Reuse(const WaterFoamDomain& d,const WaterPreparedBody& body,const WaterSurfaceState& current,const FoamDomainGrid& grid)
		{
			return d.body.get()==&body&&d.bodyOwners==current.bodies&&d.mask&&d.mask->body==body.identity&&d.mask->revision==grid.revision
				&&d.mask->origin==grid.origin&&d.mask->spacingMetres==grid.spacingMetres&&d.mask->width==grid.width&&d.mask->height==grid.height;
		}
	}
	WaveEffectsBodyGate ClassifyWaveEffectsBody(const WaterPreparedBody& body,const WaveEffectsSettings& settings)
	{
		if(!settings.enabled||!body.enabled||(!settings.spillsEnabled&&(!settings.foamEnabled||!settings.foam.enabled||!body.quality.foamEnabled)))return WaveEffectsBodyGate::Disabled;
		if(!body.outdoor||!body.outdoor->waveField||!body.outdoor->waveField->HasDisplacement())return WaveEffectsBodyGate::Still;
		if(!Grid(body,settings))return WaveEffectsBodyGate::NoDomain;
		return WaveEffectsBodyGate::Prepared;
	}
	bool AllowsWaterInteractionFoam(const WaterPreparedBody& body,const WaveEffectsSettings& settings)
	{
		return settings.enabled&&settings.foamEnabled&&settings.foam.enabled&&body.enabled&&body.quality.foamEnabled
			&&body.outdoor&&body.outdoor->hasFiniteBounds&&(body.outdoor->preset==WaterPreset::Lake||body.outdoor->preset==WaterPreset::River);
	}
	bool HasWaveEffectsDemand(const WaterSurfaceState& water,const WaveEffectsPublication* previous,const WaveEffectsSettings& settings)
	{
		for(const auto& body:water.bodies)if(body&&ClassifyWaveEffectsBody(*body,settings)==WaveEffectsBodyGate::Prepared)return true;
		if(previous)for(const auto& row:previous->bodies)if(Live(row))return true;
		return false;
	}
	WaveEffectsResult PrepareWaveEffectsPublication(std::shared_ptr<const WaterSurfaceState> current,std::shared_ptr<const WaterSurfaceState> previous,std::shared_ptr<const WaveEffectsPublication> prior,const WaveEffectsSettings& settings,const WaveEffectsInteractionInput& interaction)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// Trace only owned performance captures and attribute worker cost to the
		// exact water revision. Neither a completed GPU frame nor a display
		// timestamp can be inferred from this independent preparation clock.
		using TestSupport::WaterPerformance::ReadQpc;
		const auto begin = TestSupport::WaterPerformanceGpu::Enabled() && TestSupport::WaterPerformance::Enabled()
			? ReadQpc() : 0;
		std::uint64_t crestTicks = 0;
		std::uint64_t foamTicks = 0;
#endif
		WaveEffectsResult out;out.lastValid=prior;
		if(!ValidRoot(current)||current->bodies.size()>256||!std::isfinite(settings.finiteCellSpacingMetres)||settings.finiteCellSpacingMetres<=0
			||!settings.maximumBodies||settings.maximumBodies>64||!settings.maximumTotalCells||settings.maximumTotalCells>65536
			||settings.maximumTotalCrestProbes>4096||settings.foam.maximumCrestProbes>4096)return out;
		for(std::size_t i=0;i<current->bodies.size();++i){if(!current->bodies[i])return out;for(std::size_t j=0;j<i;++j)if(current->bodies[i]->identity.objectId==current->bodies[j]->identity.objectId)return out;}
		// Genuine previous completion is separate from last-visible rendering.
		// A stale worker candidate is useful only as lastValid, never current.
		if(prior&&prior->currentWater!=previous){out.reason=WaveEffectsReason::Stale;return out;}
		if(previous&&!ValidRoot(previous))return out;
		const bool reset=previous&&(previous->sceneGeneration!=current->sceneGeneration||previous->time.epoch!=current->time.epoch);
		if(reset&&(current->time.tick!=0||current->time.seconds!=0)){out.reason=WaveEffectsReason::Stale;return out;}
		if(previous&&!reset&&(previous->time.tick==UINT64_MAX||current->time.tick!=previous->time.tick+1||current->time.seconds<=previous->time.seconds)){out.reason=WaveEffectsReason::Stale;return out;}
		if(!HasWaveEffectsDemand(*current,prior.get(),settings)&&(!previous||!HasInteractionMark(interaction,previous->time))){out.reason=WaveEffectsReason::None;out.elided=true;return out;}
		auto result=std::make_shared<WaveEffectsPublication>();result->currentWater=current;result->previousCompletedWater=previous;
		std::vector<std::shared_ptr<const WaterPreparedBody>> bodies=current->bodies;std::sort(bodies.begin(),bodies.end(),[](const auto& a,const auto& b){return a->identity.objectId<b->identity.objectId;});std::uint32_t activeBodies=0;
		// Original ambient work keeps its existing budget. Optional interaction
		// windows cannot displace a later ambient body merely by UUID ordering.
		std::uint64_t pendingAmbientCells=0;std::uint32_t pendingAmbientBodies=0;
		for(const auto& body:bodies)if(ClassifyWaveEffectsBody(*body,settings)==WaveEffectsBodyGate::Prepared){const auto grid=Grid(*body,settings);pendingAmbientCells+=std::uint64_t(grid->width)*grid->height;++pendingAmbientBodies;}

		for(const auto& body:bodies)
		{
			WaveEffectsBody row;row.body=body;row.gate=ClassifyWaveEffectsBody(*body,settings);const auto old=Find(prior.get(),body->identity.objectId);
			if(row.gate==WaveEffectsBodyGate::Prepared){const auto grid=Grid(*body,settings);pendingAmbientCells-=std::uint64_t(grid->width)*grid->height;--pendingAmbientBodies;}
			const bool foamAllowed=AllowsWaterInteractionFoam(*body,settings);
			const bool hasContact=foamAllowed&&previous&&!reset&&HasInteractionMark(interaction,previous->time,body.get());
			if(row.gate==WaveEffectsBodyGate::Still&&foamAllowed&&(hasContact||(old&&old->interactionOnly&&Live(*old)))) {
				row.gate=WaveEffectsBodyGate::Prepared;
				row.interactionOnly=true;
			}
			const auto retire=[&]{if(old){row.retiredDensity=old->foam?old->foam->current:nullptr;row.retiredCrests=old->crests;}};
			if(row.gate!=WaveEffectsBodyGate::Prepared){retire();result->bodies.push_back(std::move(row));continue;}
			if(!previous||reset){row.gate=WaveEffectsBodyGate::AwaitingPreviousOwner;retire();result->bodies.push_back(std::move(row));continue;}
			const auto previousBody=std::find(previous->bodies.begin(),previous->bodies.end(),body);
			if(previousBody==previous->bodies.end()){row.gate=WaveEffectsBodyGate::SourceChanged;retire();result->bodies.push_back(std::move(row));continue;}
			std::shared_ptr<const WaterFoamLogicalState> localPrior;
			std::shared_ptr<const WaterInteractionFoamMarks> qualifiedMarks;
			if(row.interactionOnly){
				if(hasContact){const auto captured=PrepareWaterInteractionFoamMarks(interaction.contacts,previous,current,body,interaction.recipes);if(captured.reason==InteractionFoamReason::None)qualifiedMarks=captured.sources;}
				const auto incoming=qualifiedMarks?std::span<const WaterInteractionMark>{qualifiedMarks->marks}:std::span<const WaterInteractionMark>{};
				const auto used=std::uint64_t(result->reservedCells)+pendingAmbientCells;
				if(used>=settings.maximumTotalCells||activeBodies+pendingAmbientBodies>=settings.maximumBodies){row.gate=WaveEffectsBodyGate::NoDomain;row.interactionCapacityLimited=true;retire();result->bodies.push_back(std::move(row));continue;}
				const auto local=PrepareWaterFoamLocalDomain(previous,body,incoming,old&&old->interactionOnly?old->foam:nullptr,
					settings.finiteCellSpacingMetres,current->time.seconds-previous->time.seconds,std::uint32_t(settings.maximumTotalCells-used));
				if(local.reason==FoamOwnerReason::Disabled){row.gate=WaveEffectsBodyGate::Still;retire();result->bodies.push_back(std::move(row));continue;}
				if(local.reason==FoamOwnerReason::Capacity){row.gate=WaveEffectsBodyGate::NoDomain;row.interactionCapacityLimited=true;retire();result->bodies.push_back(std::move(row));continue;}
				if(local.reason!=FoamOwnerReason::None||!local.domain){out.reason=local.reason==FoamOwnerReason::Capacity?WaveEffectsReason::Capacity:WaveEffectsReason::PreparationFailed;out.offendingBody=body->identity.objectId;return out;}
				row.domain=local.domain;localPrior=local.prior;row.domainReused=local.reused;if(local.reused)++result->reusedDomains;else ++result->preparedDomains;
				const auto cells=row.domain->mask->wet.size();if(++activeBodies>settings.maximumBodies||cells>settings.maximumTotalCells-result->reservedCells){out.reason=WaveEffectsReason::Capacity;out.offendingBody=body->identity.objectId;return out;}result->reservedCells+=std::uint32_t(cells);
			}
			else{
				const auto grid=Grid(*body,settings);if(!grid){row.gate=WaveEffectsBodyGate::NoDomain;retire();result->bodies.push_back(std::move(row));continue;}
				const auto cells=std::uint64_t(grid->width)*grid->height;const auto probeBudget=std::min<std::uint64_t>(settings.foam.maximumCrestProbes,cells);
				if(++activeBodies>settings.maximumBodies||cells>settings.maximumTotalCells-result->reservedCells||probeBudget>settings.maximumTotalCrestProbes-result->reservedCrestProbes){out.reason=WaveEffectsReason::Capacity;out.offendingBody=body->identity.objectId;return out;}
				result->reservedCells+=std::uint32_t(cells);result->reservedCrestProbes+=std::uint32_t(probeBudget);row.probeBudget=std::uint32_t(probeBudget);
				if(old&&old->domain&&Reuse(*old->domain,*body,*current,*grid)){row.domain=old->domain;row.domainReused=true;++result->reusedDomains;}
				else
				{
					// The existing registered shore-depth asset may carry optional optical
					// weights. Sample exact cell centres once on this worker; no GPU or
					// live asset access occurs, and unmasked scenes allocate no weights.
					std::vector<double> optical;FoamDomainMaskInput masks;
					if(body->outdoor&&body->outdoor->shoreDepth&&!body->outdoor->shoreDepth->foamAttenuation.empty()){
						optical.resize(std::size_t(grid->width)*grid->height);
						for(std::uint32_t z=0;z<grid->height;++z)for(std::uint32_t x=0;x<grid->width;++x){
							const auto point=Scene::ApplyWorldDelta(grid->origin,{{},{(x+.5)*grid->spacingMetres,0,(z+.5)*grid->spacingMetres}});
							if(!point.Succeeded()){out.reason=WaveEffectsReason::PreparationFailed;out.offendingBody=body->identity.objectId;return out;}
							const auto sample=SampleWaterShoreDepth(body->outdoor->shoreDepth.get(),point.position,body->outdoor->uniformBottomDepthMetres);
							if(sample.reason!=WaterDepthReason::None){out.reason=WaveEffectsReason::PreparationFailed;out.offendingBody=body->identity.objectId;return out;}
							optical[std::size_t(z)*grid->width+x]=sample.foamAttenuation;
						}
						// This single authored optical coefficient is applied once on
						// presentation. Formation and transported density stay unchanged.
						masks.presentationAttenuation=optical;masks.resource=body->outdoor->shoreDepth->identity;
					}
					const auto prepared=PrepareWaterFoamDomain(current,body,*grid,masks);if(!prepared.value){out.reason=prepared.reason==FoamOwnerReason::Capacity?WaveEffectsReason::Capacity:WaveEffectsReason::PreparationFailed;out.offendingBody=body->identity.objectId;return out;}row.domain=prepared.value;++result->preparedDomains;
					// A changed recipient/depth/geometry mask is a reset, not permission
					// to advect old densities through newly dry cells under a new owner.
					if(old&&old->foam&&old->foam->current){row.gate=WaveEffectsBodyGate::SourceChanged;retire();result->bodies.push_back(std::move(row));continue;}
				}
			}
			if(std::none_of(row.domain->mask->wet.begin(),row.domain->mask->wet.end(),[](auto value){return value!=0;})){row.gate=WaveEffectsBodyGate::NoWetCoverage;retire();result->bodies.push_back(std::move(row));continue;}
			row.foamEnabled=settings.foamEnabled&&settings.foam.enabled&&body->quality.foamEnabled;row.spillsEnabled=settings.spillsEnabled&&!row.interactionOnly;
			auto crestSettings=settings.foam.crest;if(!row.foamEnabled)crestSettings.maximumCoverageRatePerSecond=0;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			auto stageBegin = begin ? ReadQpc() : 0;
#endif
			if(PrepareWaterFoamCrestSources(*row.domain,current,previous->time,row.probeBudget,crestSettings,row.crests)!=CrestFoamReason::None){out.reason=WaveEffectsReason::PreparationFailed;out.offendingBody=body->identity.objectId;return out;}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			if (stageBegin) crestTicks += ReadQpc() - stageBegin;
#endif
			if(row.foamEnabled)
			{
				auto foamSettings=settings.foam;foamSettings.maximumCrestProbes=row.probeBudget;
				const auto oldFoam=row.interactionOnly?localPrior:(old&&old->domain==row.domain?old->foam:nullptr);
				if(hasContact) {
					// A rejected optional source cannot block normal crest or foam decay.
					const auto source=row.interactionOnly?PrepareWaterInteractionFoamSources(qualifiedMarks,row.domain):PrepareWaterInteractionFoamSources(interaction.contacts,previous,current,row.domain,interaction.recipes);
					if(source.reason==InteractionFoamReason::None&&source.sources&&!source.sources->deposits.empty())row.interactionSources=source.sources;
				}
				const auto deposits=row.interactionSources?std::span<const FoamDeposit>{row.interactionSources->deposits}:std::span<const FoamDeposit>{};
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				stageBegin = begin ? ReadQpc() : 0;
#endif
				const auto advanced=AdvanceWaterFoamOwner(oldFoam,row.domain,current,previous->time,foamSettings,row.crests,deposits);if(!advanced.value||advanced.reason!=FoamOwnerReason::None){out.reason=WaveEffectsReason::PreparationFailed;out.offendingBody=body->identity.objectId;return out;}row.foam=advanced.value;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				if (stageBegin) foamTicks += ReadQpc() - stageBegin;
#endif
			}
			result->bodies.push_back(std::move(row));
		}
		if(prior)for(const auto& old:prior->bodies)if(old.body&&Live(old)&&std::none_of(current->bodies.begin(),current->bodies.end(),[&](const auto& b){return b->identity.objectId==old.body->identity.objectId;}))result->retiredBodies.push_back({old.body,old.foam?old.foam->current:nullptr,old.crests});
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if (begin)
		{
			const auto end = ReadQpc();
			TestSupport::WaterNativeTrace::Observe("water-performance-wave-prepared", [&] {
				return nlohmann::json{{"sceneGeneration", current->sceneGeneration},
					{"publicationRevision", current->publicationRevision}, {"epoch", current->time.epoch},
					{"tick", current->time.tick}, {"beginQpc", begin}, {"endQpc", end},
					{"crestQpcTicks", crestTicks}, {"foamQpcTicks", foamTicks},
					{"preparedDomains", result->preparedDomains}, {"reusedDomains", result->reusedDomains}};
			});
		}
#endif
		out.reason=WaveEffectsReason::None;out.candidate=result;return out;
	}
	bool MatchesWaveEffectsPublication(const WaveEffectsPublication& effects,const WaterPublication& publication) noexcept
	{
		return effects.currentWater&&effects.currentWater==publication.current;
	}
}
