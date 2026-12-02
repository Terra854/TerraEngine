#include "WaterContactImpulse.h"
#include "Water/WaterContactSubcellIngress.h"
#include "Water/WaterFrozenPoolContact.h"
#include "Water/WaterNativeContactPublication.h"
#include <algorithm>
namespace TerraEngine::Water
{
	namespace {
		bool SameTime(WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
		bool Ready(const WaterPreparedBody& body,const std::shared_ptr<const WaterPoolPreparedResources>& resource) {
			return resource&&resource->identity==body.identity&&resource->componentGeneration==body.componentGeneration
				&&resource->transformRevision==body.transformRevision&&resource->controls&&resource->controls->simulationEnabled
				&&resource->grid&&resource->grid->identity==body.identity&&resource->grid->boundary==body.boundary
				&&resource->grid->settings==resource->controls->settings
				&&(!resource->controls->applySurfaceDisplacement||HasWaterPoolMeshPreparation(*resource));
		}
	}
	bool HasPendingWaterContactConsumption(const std::shared_ptr<const WaterNativeContactPublication>& prior,
		std::span<const WaterNativeContactRecipe> recipes,const std::shared_ptr<const WaterSurfaceState>& base,Physics::PhysicsFrameHandle frame) {
		if(!prior||prior->surface!=base||!base||base->time.tick==UINT64_MAX)return false;
		for(const auto& row:prior->rows)if(row.status==WaterNativeContactStatus::Observed&&row.recipe.frame==frame
			&&std::find(recipes.begin(),recipes.end(),row.recipe)!=recipes.end())
			for(const auto& impulse:row.preparedImpulses)if(impulse.epoch==base->time.epoch&&impulse.targetTick==base->time.tick+1)return true;
		return false;
	}
	WaterContactImpulseSelection SelectWaterContactImpulses(const std::shared_ptr<const WaterNativeContactPublication>& prior,
		std::span<const WaterNativeContactRecipe> recipes,const std::shared_ptr<const WaterSurfaceState>& previous,WaterTime target,
		const WaterPreparedBody& body,const std::shared_ptr<const WaterPoolPreparedResources>& resources,
		const WaterBodyDisturbanceState* field,std::size_t capacity) {
		WaterContactImpulseSelection out;if(!prior)return out;
		const bool exact=previous&&prior->surface==previous&&previous->time.tick!=UINT64_MAX
			&&target.epoch==previous->time.epoch&&target.tick==previous->time.tick+1&&target.seconds>previous->time.seconds;
		for(const auto& row:prior->rows) {
			std::vector<const WaterRippleImpulse*> pending;
			for(const auto& impulse:row.preparedImpulses)if(impulse.body.objectId==body.identity.objectId)pending.push_back(&impulse);
			WaterContactImpulseReceipt diagnostic;diagnostic.source=row.recipe.source;diagnostic.body=body.identity;diagnostic.sourceTime=prior->surface?prior->surface->time:WaterTime{};diagnostic.targetTime=target;diagnostic.rejectedCount=pending.size();
			diagnostic.providerTick=WaterNativeContactProviderTick(row);
			if(row.trajectory){diagnostic.commandId=row.trajectory->commandId;diagnostic.nativeAuthoritySerial=row.trajectory->nativeAuthoritySerial;}
			else if(row.dynamicTrajectory)diagnostic.nativeAuthoritySerial=row.dynamicTrajectory->nativeAuthoritySerial;
			const auto reject=[&](WaterContactImpulseStatus status){diagnostic.status=status;if(out.receipts.size()<kMaximumWaterContactImpulseReceipts)out.receipts.push_back(diagnostic);else out.truncated=true;};
			if(pending.empty()) {
				if(exact&&row.status==WaterNativeContactStatus::Observed&&std::find(recipes.begin(),recipes.end(),row.recipe)!=recipes.end()) {
					const bool dry=!row.pointStates.empty()&&std::all_of(row.pointStates.begin(),row.pointStates.end(),[](const auto& state){return state&&state->current
						&&state->current->contact.events.empty()&&std::none_of(state->current->contact.observations.begin(),state->current->contact.observations.end(),[](const auto& sample){return sample.wet;});});
					reject(dry?WaterContactImpulseStatus::Dry:WaterContactImpulseStatus::NoTouch);
				}
				continue;
			}
			if(!exact){reject(WaterContactImpulseStatus::StaleWater);continue;}
			const auto expired=std::count_if(pending.begin(),pending.end(),[&](const auto* impulse){return impulse->epoch!=target.epoch||impulse->targetTick!=target.tick;});
			if(expired){const auto total=diagnostic.rejectedCount;diagnostic.rejectedCount=expired;reject(WaterContactImpulseStatus::StaleWater);diagnostic.rejectedCount=total-expired;
				std::erase_if(pending,[&](const auto* impulse){return impulse->epoch!=target.epoch||impulse->targetTick!=target.tick;});if(pending.empty())continue;}

			if(std::find(recipes.begin(),recipes.end(),row.recipe)==recipes.end()){reject(WaterContactImpulseStatus::StaleSource);continue;}
			if(row.status!=WaterNativeContactStatus::Observed||!HasWaterNativeContactAuthority(row)||!body.boundary||body.outdoor||!body.resources.empty())
			{reject(WaterContactImpulseStatus::Unsupported);continue;}
			if(!previous->disturbances.empty()&&!MatchesFrozenPoolContactResources(previous,body,field,resources))
			{reject(WaterContactImpulseStatus::Unsupported);continue;}
			std::vector<WaterRippleImpulse> selected;WaterContactImpulseStatus failure=WaterContactImpulseStatus::Prepared;
			for(const auto* impulse:pending) {
				if(impulse->body!=body.identity||impulse->epoch!=target.epoch||impulse->targetTick!=target.tick){failure=WaterContactImpulseStatus::StaleWater;break;}
				const auto mark=std::find_if(row.observedMarks.begin(),row.observedMarks.end(),[&](const auto& mark){return mark.body==impulse->body
					&&mark.source==row.recipe.source&&mark.sequence==impulse->sequence&&mark.position==impulse->position
					&&mark.radiusMetres==impulse->radiusMetres&&SameTime(mark.time,previous->time)
					&&mark.providerTick==WaterNativeContactProviderTick(row)&&mark.componentGeneration==body.componentGeneration&&mark.transformRevision==body.transformRevision;});
				if(mark==row.observedMarks.end()||impulse->sourceId!=row.recipe.source.objectId||!impulse->sequence){failure=WaterContactImpulseStatus::Unsupported;break;}
				const bool completed=std::any_of(prior->completed.begin(),prior->completed.end(),[&](const auto& done){return done&&SameTime(done->token.waterTime,previous->time)
					&&done->token.frame==row.recipe.frame&&done->token.request.tick==mark->providerTick
					&&MatchesWaterNativeContactCompletion(row,*done);});
				if(!completed){failure=WaterContactImpulseStatus::Unsupported;break;}
				const auto wet=ClassifyWaterFootprint(*body.boundary,impulse->position);
				if(!wet.Succeeded()||!wet.wet){failure=WaterContactImpulseStatus::Dry;break;}
				if(std::any_of(selected.begin(),selected.end(),[&](const auto& old){return old.sourceId==impulse->sourceId&&old.sequence==impulse->sequence;})) {failure=WaterContactImpulseStatus::Duplicate;break;}
				if(field&&field->frame&&std::any_of(field->frame->sourceWatermarks.begin(),field->frame->sourceWatermarks.end(),[&](const auto& stamp){return stamp.domain==WaterRippleIngressDomain::Contact&&stamp.sourceId==impulse->sourceId&&stamp.sequence>=impulse->sequence;})) {failure=WaterContactImpulseStatus::Duplicate;break;}
				selected.push_back(*impulse);
			}
			if(failure!=WaterContactImpulseStatus::Prepared){reject(failure);continue;}
			if(!Ready(body,resources)){reject(WaterContactImpulseStatus::NoResources);continue;}
			if(out.impulses.size()+out.subcell.size()>capacity||selected.size()>capacity-out.impulses.size()-out.subcell.size()){reject(WaterContactImpulseStatus::Capacity);continue;}
			if(out.receipts.size()+selected.size()>kMaximumWaterContactImpulseReceipts){reject(WaterContactImpulseStatus::Capacity);out.truncated=true;continue;}
			// Keep each actor row atomic: a dry/ambiguous subcell footprint cannot
			// partially dispatch its valid prefix. Legacy-size kernels stay radial.
			std::vector<WaterRippleImpulse> radial;
			std::vector<std::shared_ptr<const WaterContactSubcellScatter>> scattered;
			for(const auto& impulse:selected) {
				if(impulse.radiusMetres>std::min(resources->grid->cellSizeMetres.x,resources->grid->cellSizeMetres.y)){radial.push_back(impulse);continue;}
				const auto at=std::find_if(row.preparedImpulses.begin(),row.preparedImpulses.end(),[&](const auto& value){return value.sourceId==impulse.sourceId&&value.sequence==impulse.sequence;});
				if(at==row.preparedImpulses.end()){failure=WaterContactImpulseStatus::Unsupported;break;}
				const auto prepared=PrepareWaterContactSubcellScatter(resources->grid,prior,static_cast<std::size_t>(&row-prior->rows.data()),static_cast<std::size_t>(at-row.preparedImpulses.begin()),target);
				if(prepared.reason!=WaterContactScatterReason::Ready||!prepared.scatter){failure=WaterContactImpulseStatus::Unsupported;break;}
				scattered.push_back(prepared.scatter);
			}
			if(failure!=WaterContactImpulseStatus::Prepared){reject(failure);continue;}
			for(const auto& impulse:selected){auto receipt=diagnostic;receipt.sequence=impulse.sequence;receipt.rejectedCount=0;receipt.status=WaterContactImpulseStatus::Prepared;out.receipts.push_back(receipt);}
			out.impulses.insert(out.impulses.end(),radial.begin(),radial.end());
			out.subcell.insert(out.subcell.end(),scattered.begin(),scattered.end());
		}
		return out;
	}
}
