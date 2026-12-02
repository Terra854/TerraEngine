#include "WaterInteractionFoam.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
namespace TerraEngine::Water
{
	namespace
	{
		bool Time(WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
		// Completion rows are retained provider receipts, not a configured tick.
		// Match each old catch-up mark to its own receipt, never the newest row.
		bool Completed(const WaterNativeContactPublication& publication,const WaterNativeContactRow& row,
			const WaterInteractionContactFrame& context,const WaterInteractionMark& mark)
		{
			std::size_t matches=0;
			for(const auto& done:publication.completed)if(done&&done->token.frame==context.step.frame&&
				done->token.request.world==context.step.world&&done->token.request.tick==mark.providerTick&&Time(done->token.waterTime,mark.time))
			{
				const auto common=[&](const auto& proof){return proof.completed&&proof.nativeAuthoritySerial&&
					proof.participant.objectId==mark.source.objectId&&proof.participant.objectGeneration==mark.source.objectGeneration&&
					proof.participant.componentGeneration==row.recipe.rigidComponentGeneration&&proof.frame==done->token.frame&&
					proof.request.world==done->token.request.world&&proof.request.tick==done->token.request.tick&&proof.request.deltaTime==done->token.request.deltaTime;};
				for(const auto& proof:done->kinematic)if(common(proof)&&proof.targetAccepted&&proof.commandId&&
					proof.status==Physics::Backend::PhysicsKinematicTrajectoryStatus::Completed)++matches;
				for(const auto& proof:done->dynamic)if(common(proof)&&proof.status==Physics::Backend::PhysicsDynamicTrajectoryStatus::Completed&&
					std::isfinite(proof.sweepEndFraction)&&proof.sweepEndFraction>=0&&proof.sweepEndFraction<=1&&proof.sweepStart.rotation==proof.sweepEnd.rotation)++matches;
			}
			return matches==1;
		}
	}
	WaterInteractionFoamMarksResult PrepareWaterInteractionFoamMarks(std::shared_ptr<const WaterNativeContactPublication> contacts,
		std::shared_ptr<const WaterSurfaceState> source,std::shared_ptr<const WaterSurfaceState> target,
		std::shared_ptr<const WaterPreparedBody> body,std::span<const WaterNativeContactRecipe> current)
	{
		WaterInteractionFoamMarksResult out;
		if(!source||!target||!body||!body->outdoor)return out;
		if(!source->sceneGeneration||source->sceneGeneration!=target->sceneGeneration||source->time.epoch!=target->time.epoch||
			!source->time.epoch||source->time.tick==UINT64_MAX||source->time.tick+1!=target->time.tick||
			!std::isfinite(source->time.seconds)||!std::isfinite(target->time.seconds)||source->time.seconds<0||
			target->time.seconds<=source->time.seconds||target->time.seconds-source->time.seconds>.25||
			source->bodies!=target->bodies||
			std::find(source->bodies.begin(),source->bodies.end(),body)==source->bodies.end())return {InteractionFoamReason::Stale,{}};
		auto packet=std::make_shared<WaterInteractionFoamMarks>();packet->contacts=contacts;packet->source=source;packet->target=target;packet->body=body;
		if(!contacts){out.reason=InteractionFoamReason::None;out.sources=packet;return out;}
		if(!contacts->surface||contacts->surface->sceneGeneration!=source->sceneGeneration||contacts->surface->time.epoch!=source->time.epoch||
			contacts->surface->time.tick<source->time.tick||contacts->guard.sceneGeneration!=source->sceneGeneration||contacts->guard.waterEpoch!=source->time.epoch||
			!contacts->inputGeneration||!contacts->schedule||contacts->schedule->guard!=contacts->guard||contacts->rows.size()!=current.size())return {InteractionFoamReason::Stale,{}};
		if(contacts->rows.size()>256)return {InteractionFoamReason::Capacity,{}};
		std::vector<WaterInteractionMark> marks;
		std::size_t retainedMarks=0,retainedContexts=0;
		for(std::size_t i=0;i<contacts->rows.size();++i)
		{
			const auto& row=contacts->rows[i];if(row.recipe!=current[i])return {InteractionFoamReason::Stale,{}};
			// Match the native publication's global retained-effect budget, so
			// unrelated historical prefixes cannot multiply work per recipient.
			if(row.observedMarks.size()>2048-retainedMarks||row.observedContexts.size()>2048-retainedContexts)return {InteractionFoamReason::Capacity,{}};
			retainedMarks+=row.observedMarks.size();retainedContexts+=row.observedContexts.size();
			for(const auto& mark:row.observedMarks)
			{
				// Historical prefix marks belong only to their own next-step input.
				if(!Time(mark.time,source->time)||mark.body!=body->identity)continue;
				if(mark.componentGeneration!=body->componentGeneration||mark.transformRevision!=body->transformRevision||
					mark.source!=row.recipe.source||!mark.sequence)return {InteractionFoamReason::Stale,{}};
				// Use the same emitting point as the visible effect, at its original Water root.
				const auto context=FindWaterNativeContactMarkContext(row,mark);
				if(!context||context->water!=source||!Completed(*contacts,row,*context,mark))return {InteractionFoamReason::Stale,{}};
				const auto sample=SampleWaterSurfaceBody(*source,body->identity,mark.position);
				if(!sample.Succeeded()||!sample.sample||sample.sample->surfacePosition!=mark.position)return {InteractionFoamReason::Stale,{}};
				if(marks.size()==kMaximumFoamDeposits)return {InteractionFoamReason::Capacity,{}};marks.push_back(mark);
			}
		}
		// Source UUID/lifetime and sequence order produce deterministic local
		// deposit IDs. Retained prefix replay cannot deposit a mark twice.
		const auto key=[](const WaterInteractionMark& m){return std::tie(m.source.objectId,m.source.scene,m.source.objectGeneration,m.source.componentGeneration,m.providerTick,m.sequence);};
		std::sort(marks.begin(),marks.end(),[&](const auto& a,const auto& b){return key(a)<key(b);});
		for(std::size_t i=1;i<marks.size();++i)if(key(marks[i-1])==key(marks[i]))return {InteractionFoamReason::Stale,{}};
		packet->marks=std::move(marks);
		out.reason=InteractionFoamReason::None;out.sources=std::move(packet);return out;
	}
	WaterInteractionFoamResult PrepareWaterInteractionFoamSources(std::shared_ptr<const WaterNativeContactPublication> contacts,
		std::shared_ptr<const WaterSurfaceState> source,std::shared_ptr<const WaterSurfaceState> target,
		std::shared_ptr<const WaterFoamDomain> domain,std::span<const WaterNativeContactRecipe> current)
	{
		if(!domain||!domain->body||!domain->mask||!source||!target||domain->bodyOwners!=source->bodies||
			domain->bodyOwners!=target->bodies||domain->mask->body!=domain->body->identity)return {InteractionFoamReason::Stale,{}};
		const auto marks=PrepareWaterInteractionFoamMarks(contacts,source,target,domain->body,current);
		if(marks.reason!=InteractionFoamReason::None||!marks.sources)return {marks.reason,{}};
		return PrepareWaterInteractionFoamSources(marks.sources,std::move(domain));
	}
	WaterInteractionFoamResult PrepareWaterInteractionFoamSources(std::shared_ptr<const WaterInteractionFoamMarks> marks,std::shared_ptr<const WaterFoamDomain> domain)
	{
		if(!marks||!marks->source||!marks->target||!marks->body||!domain||!domain->body||!domain->mask||domain->body!=marks->body||domain->mask->body!=marks->body->identity||domain->bodyOwners!=marks->source->bodies||domain->bodyOwners!=marks->target->bodies)return {InteractionFoamReason::Stale,{}};
		auto packet=std::make_shared<WaterInteractionFoamSources>();packet->contacts=marks->contacts;packet->source=marks->source;packet->target=marks->target;packet->domain=std::move(domain);
		// Original mark time N is the transport's previous tick; do not relabel it.
		const auto prepared=PrepareWaterInteractionFoam(marks->marks,*packet->domain->mask,packet->source->time,1,packet->deposits);
		if(prepared!=InteractionReason::None)return {prepared==InteractionReason::Limit?InteractionFoamReason::Capacity:InteractionFoamReason::Stale,{}};
		return {InteractionFoamReason::None,std::move(packet)};
	}
}
