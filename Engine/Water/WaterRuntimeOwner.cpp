#include "Water/WaterNativeContactPublication.h"
#include "WaterRuntimeOwner.h"
#include "Water/WaterSourceSubcellIngress.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace TerraEngine::Water
{
	namespace
	{
		bool SameTime(WaterTime a,WaterTime b) noexcept
		{ return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds; }
		bool SameDisturbance(const WaterBodyDisturbanceState& a,const WaterBodyDisturbanceState& b) noexcept
		{
			return a.identity==b.identity&&a.componentGeneration==b.componentGeneration&&a.transformRevision==b.transformRevision
				&&a.simulationEnabled==b.simulationEnabled&&a.applySurfaceDisplacement==b.applySurfaceDisplacement
				&&a.frame==b.frame&&a.mesh==b.mesh&&a.controls==b.controls&&a.preparedResources==b.preparedResources
				&&a.adaptiveMesh==b.adaptiveMesh;
		}
	}
	std::shared_ptr<const WaterSurfaceState> SelectWaterRuntimeBase(std::shared_ptr<const WaterSurfaceState> prepared,const WaterPublication& captured) noexcept
	{
		const auto& old=captured.current;
		if(prepared&&old&&prepared->sceneGeneration==old->sceneGeneration&&SameTime(prepared->time,old->time)
			&&prepared->bodies==old->bodies&&prepared->authoredValueMutationRevision==old->authoredValueMutationRevision
			&&prepared->disturbances.size()==old->disturbances.size()
			&&std::equal(prepared->disturbances.begin(),prepared->disturbances.end(),old->disturbances.begin(),SameDisturbance))return old;
		return prepared;
	}
	WaterRuntimeKernel::WaterRuntimeKernel(std::vector<WaterRuntimeImpulseRequest> copied, std::size_t ticks,
		WaterRuntimeSourcePreparation sourcePreparation, std::shared_ptr<const WaterPhysicsObserverFactory> factory, WaterRuntimeContactPreparation contactPreparation, WaterPhysicsGuard contactGuard, std::uint64_t contactInputGeneration, double contactWaterDeltaSeconds)
		: observers(std::move(factory)), requests(std::move(copied)), sources(std::move(sourcePreparation)), contacts(std::move(contactPreparation)), contactGuard(contactGuard), contactInputGeneration(contactInputGeneration), contactWaterDeltaSeconds(contactWaterDeltaSeconds), maximumTicks(ticks)
	{
		prepared.reserve(maximumTicks);
		receipts.reserve(requests.size());
		if(contacts.prior)contactReceipts.reserve(kMaximumWaterContactImpulseReceipts);
	}
	std::unique_ptr<WaterPhysicsBoundObserver> WaterRuntimeKernel::CreateObserver(const Physics::PhysicsFrameDescriptor& frame,
		std::span<const Physics::Backend::PhysicsStepParticipant> participants) const
	{
		// Factory reads only captured actor settings and exact participants that
		// Physics resolved after its real command boundary, never live ECS.
		return observers?observers->Create(frame,participants):nullptr;
	}
	bool WaterRuntimeKernel::Owns(const std::shared_ptr<const WaterSurfaceState>& root) const noexcept
	{ return root&&std::find(prepared.begin(),prepared.end(),root)!=prepared.end(); }
	std::shared_ptr<const WaterSurfaceState> WaterRuntimeKernel::PreparedRoot(WaterTime time) const noexcept
	{
		const auto root=std::find_if(prepared.begin(),prepared.end(),[&](const auto& value){return value&&SameTime(value->time,time);});
		return root==prepared.end()?nullptr:*root;
	}
	std::shared_ptr<const WaterSurfaceState> WaterRuntimeKernel::PrepareTick(std::shared_ptr<const WaterSurfaceState> previous,WaterTime target,
		std::span<const std::shared_ptr<const WaterPhysicsStepCompletion>> preceding) const
	{
		if(!previous||prepared.size()>=maximumTicks||previous->publicationRevision==std::numeric_limits<std::uint64_t>::max()
			||target.epoch!=previous->time.epoch||previous->time.tick==std::numeric_limits<std::uint64_t>::max()
			||target.tick!=previous->time.tick+1||!std::isfinite(target.seconds)||target.seconds<=previous->time.seconds)return {};
		// A single accepted input owns one monotonic chain. A duplicate or
		// fork cannot replay a native contact or managed request on an old root.
		if(!prepared.empty()&&previous!=prepared.back())return {};
		// Preceding rows are actual coordinator outputs. This adapter does not
		// turn endpoint poses into a fabricated continuous-contact proof.
		for(const auto& completion:preceding)
			if(!completion||!SameTime(completion->token.waterTime,previous->time))return {};
		// Each later slot receives the actual completed immediately preceding
		// group from the coordinator. Reduce it before preparing its next tick,
		// never from copied endpoints or from a merely scheduled future slot.
		// The first completed group still follows the previous frame's exact
		// contact owner. Preparing its Water root alone must not reset the
		// actor-wide sequence before that group has actually been reduced.
		auto contactPrior=preparedContacts?preparedContacts:(prepared.size()<=1?contacts.prior:nullptr);
		const bool alreadyReduced=preparedContacts&&preparedContacts->surface==previous&&preparedContacts->completed.size()>=preceding.size()
			&&std::equal(preceding.begin(),preceding.end(),preparedContacts->completed.end()-preceding.size());
		if(!preceding.empty()&&!alreadyReduced&&contacts.recipes&&!contacts.recipes->empty()&&contactInputGeneration) {
			try {
				auto output=std::make_shared<WaterPhysicsRuntimeOutput>();output->guard=contactGuard;output->inputGeneration=contactInputGeneration;
				output->status=WaterPhysicsRuntimeStatus::Completed;output->decision=WaterPhysicsDecision::Accepted;output->publication.current=previous;
				auto schedule=std::make_shared<WaterPhysicsSchedule>();schedule->guard=contactGuard;schedule->waterDeltaSeconds=contactWaterDeltaSeconds>0?contactWaterDeltaSeconds:target.seconds-previous->time.seconds;
				const bool samePrefix=preparedContacts&&preparedContacts->guard==contactGuard&&preparedContacts->inputGeneration==contactInputGeneration;
				if(samePrefix){output->completed=preparedContacts->completed;schedule->slots=preparedContacts->schedule->slots;}
				WaterPhysicsLogicalSlot slot;slot.time=previous->time;
				for(const auto& done:preceding){output->completed.push_back(done);slot.consumers.push_back(done->token);}
				schedule->slots.push_back(std::move(slot));output->schedule=schedule;
				// This private prefix has exact completed tokens, but does not invent
				// the full coordinator base. Final tail restores its actual schedule.
				std::vector<std::shared_ptr<const WaterSurfaceState>> roots(prepared.begin(),prepared.end());
				preparedContacts=PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,output,contactGuard,roots,contactPrior);
				contactPrior=preparedContacts;
			} catch(...) {
				// Contacts are optional. A failed detached reduction cannot roll
				// back an actual provider update or reuse an old hysteresis owner.
				preparedContacts.reset();contactPrior.reset();
			}
		}
		auto next=std::make_shared<WaterSurfaceState>(*previous);
		next->time=target;
		++next->publicationRevision;
		next->disturbances.clear();
		std::vector<WaterRuntimeImpulseCompletion> tickReceipts;
		std::vector<WaterContactImpulseReceipt> tickContacts;
		if(contactPrior&&contactPrior->surface!=previous)
			for(const auto& row:contactPrior->rows)if(!row.preparedImpulses.empty()) {
				WaterContactImpulseReceipt stale;stale.source=row.recipe.source;stale.body=row.preparedImpulses.front().body;
				stale.rejectedCount=row.preparedImpulses.size();stale.status=WaterContactImpulseStatus::StaleWater;
				stale.sourceTime=contactPrior->surface?contactPrior->surface->time:WaterTime{};stale.targetTime=target;
				stale.providerTick=WaterNativeContactProviderTick(row);
				if(row.trajectory){stale.commandId=row.trajectory->commandId;stale.nativeAuthoritySerial=row.trajectory->nativeAuthoritySerial;}
				else if(row.dynamicTrajectory)stale.nativeAuthoritySerial=row.dynamicTrajectory->nativeAuthoritySerial;
				if(tickContacts.size()<kMaximumWaterContactImpulseReceipts)tickContacts.push_back(stale);
			}
		// Fixed logical ticks are ordered by completed provider ownership. This
		// bounded first adapter runs inside the scheduler's Physics worker and
		// avoids nested waits on its own task pool; body/grid prewarm remains in
		// the existing independent Water preparation jobs before this callback.
		for(const auto& body:previous->bodies)
		{
			if(!body)return {};
			const auto found=std::lower_bound(previous->disturbances.begin(),previous->disturbances.end(),body->identity.objectId,
				[](const auto& row,const UUID& id){return row.identity.objectId<id;});
			const auto* prior=found!=previous->disturbances.end()&&found->identity==body->identity?&*found:nullptr;
			std::vector<WaterRippleImpulse> impulses;
			std::shared_ptr<const WaterPoolPreparedResources> resources=prior?prior->preparedResources:nullptr;
			for(const auto& request:requests)if(request.impulse.body==body->identity&&request.impulse.targetTick==target.tick)
			{
				if(resources&&resources!=request.resources)return {};
				resources=request.resources;
				impulses.push_back(request.impulse);
			}
			const auto mandatoryImpulses = impulses.size();
			std::vector<std::shared_ptr<const WaterSourceSubcellScatter>> sourcePlans;
			// A source report belongs to the previous completed owner. Join
			// exact target/receiver first, then use only a prewarmed Pool grid.
			if (sources.batch)
			{
				if (!resources)
				{
					const auto foundResource = std::find_if(sources.resources.begin(), sources.resources.end(),
						[&](const auto& resource) { return resource && resource->identity == body->identity
							&& resource->componentGeneration == body->componentGeneration
							&& resource->transformRevision == body->transformRevision
							&& resource->grid && resource->grid->boundary == body->boundary; });
					if (foundResource != sources.resources.end()) resources = *foundResource;
				}
				if (resources && resources->controls && resources->controls->simulationEnabled)
					for (const auto& source : sources.batch->ReadRows())
					{
						if (source.status != WaterSourceRuntimeReason::None) continue;
					std::shared_ptr<const WaterSourceStepRow> frozenSource;
					for (std::size_t index = 0; index < source.impacts.size(); ++index)
						{
						const auto& impact = source.impacts[index];
							if (impact.impulse.body != body->identity || impact.bodyComponentGeneration != body->componentGeneration
								|| impact.publicationRevision != previous->publicationRevision || !SameTime(impact.surface.time, previous->time)
								|| impact.impulse.targetTick != target.tick || impact.impulse.epoch != target.epoch
								|| impact.impulse.velocityImpulseMetresPerSecond == 0.0)
								continue;
							// Optional effects share the existing ripple cap and
							// cannot reject an already accepted Physics tick.
						if (impulses.size() + sourcePlans.size() == kMaximumWaterRippleImpulses) break;
						const auto& grid = resources->grid;
						if (grid && impact.impulse.radiusMetres <= 0.5 * std::min(grid->cellSizeMetres.x, grid->cellSizeMetres.y))
						{
							// The live provider batch can advance again. Freeze an exact
							// row before the detached child takes ownership of its impact.
							if (!frozenSource) frozenSource = std::make_shared<const WaterSourceStepRow>(source);
							const auto plan = PrepareWaterSourceSubcellScatter(grid, frozenSource, previous, index, target);
							if (plan.reason == WaterSourceScatterReason::Ready)
							{
								sourcePlans.push_back(plan.scatter);
								continue;
							}
							if (plan.reason != WaterSourceScatterReason::UnsupportedBoundary &&
								plan.reason != WaterSourceScatterReason::UnsupportedScale)
								continue;
						}
						impulses.push_back(impact.impulse);
						}
					}
			}
			WaterContactImpulseSelection contactSelection;
			if(contactPrior&&contactPrior->surface==previous&&contacts.recipes) {
				if(!resources) {
					const auto ready=std::find_if(contacts.resources.begin(),contacts.resources.end(),[&](const auto& resource){return resource&&resource->identity==body->identity
						&&resource->componentGeneration==body->componentGeneration&&resource->transformRevision==body->transformRevision&&resource->grid&&resource->grid->boundary==body->boundary;});
					if(ready!=contacts.resources.end())resources=*ready;
				}
				const auto used = impulses.size() + sourcePlans.size();
				const auto available = used >= kMaximumWaterRippleImpulses ? 0 : kMaximumWaterRippleImpulses - used;
				contactSelection=SelectWaterContactImpulses(contactPrior,*contacts.recipes,previous,target,*body,resources,prior,available);
			}
			const auto hasContactIngress = !contactSelection.impulses.empty() || !contactSelection.subcell.empty();
			if(!prior&&impulses.empty()&&!hasContactIngress&&sourcePlans.empty()) {
				tickContacts.insert(tickContacts.end(),contactSelection.receipts.begin(),contactSelection.receipts.end());continue;
			}

			const auto controls=prior?prior->controls:resources?resources->controls:nullptr;
			auto result = PrepareWaterPoolBodyDisturbanceWithSources(*body, prior, previous->time, {&target,1},
				controls, impulses, resources, contactSelection.impulses, sourcePlans, contactSelection.subcell);
			if (result.reason != WaterRippleReason::None && !sourcePlans.empty())
			{
				// A failed optional Source stencil cannot reject the real provider
				// step or mask an independently valid contact or managed impulse.
				result = PrepareWaterPoolBodyDisturbanceWithSources(*body, prior, previous->time, {&target,1},
					controls, impulses, resources, contactSelection.impulses, {}, contactSelection.subcell);
			}
			if(result.reason!=WaterRippleReason::None&&hasContactIngress) {
				for(auto& receipt:contactSelection.receipts)if(receipt.status==WaterContactImpulseStatus::Prepared){receipt.status=WaterContactImpulseStatus::SolverRejected;receipt.solverReason=result.reason;}
				// Optional native effects never reject or relabel managed ingress.
				result=PrepareWaterPoolBodyDisturbance(*body,prior,previous->time,{&target,1},controls,impulses,resources);
			}
			if (result.reason != WaterRippleReason::None && impulses.size() != mandatoryImpulses)
			{
				impulses.resize(mandatoryImpulses);
				if (!prior && impulses.empty()) {tickContacts.insert(tickContacts.end(),contactSelection.receipts.begin(),contactSelection.receipts.end());continue;}
				result=PrepareWaterPoolBodyDisturbance(*body,prior,previous->time,{&target,1},controls,impulses,resources);
			}
			if(result.reason!=WaterRippleReason::None)return {};
			tickContacts.insert(tickContacts.end(),contactSelection.receipts.begin(),contactSelection.receipts.end());
			if(result.state.frame&&!result.state.frame->tiles.empty())next->disturbances.push_back(result.state);
			for(const auto& request:requests)if(request.impulse.body==body->identity&&request.impulse.targetTick==target.tick)
			{
				const auto wet=ClassifyWaterFootprint(*body->boundary,request.impulse.position);
				if(!wet.Succeeded())return {};
				tickReceipts.push_back({request.requestId,wet.wet&&controls->simulationEnabled?WaterRuntimeImpulseStatus::Applied:WaterRuntimeImpulseStatus::Dry,target});
			}
		}
		// Publish only private preparation data here. Receipts remain uncommitted
		// until adoption joins this exact root to actual completed provider rows.
		if(contactReceipts.size()+tickContacts.size()>kMaximumWaterContactImpulseReceipts)return {};
		for(auto& receipt:tickContacts)if(receipt.status==WaterContactImpulseStatus::Prepared)receipt.preparedTarget=next;
		contactReceipts.insert(contactReceipts.end(),tickContacts.begin(),tickContacts.end());
		receipts.insert(receipts.end(),tickReceipts.begin(),tickReceipts.end());
		prepared.push_back(next);
		return next;
	}
	WaterRuntimeOwnerStage PrepareWaterRuntimeOwner(std::shared_ptr<const WaterSurfaceState> prepared,const WaterPublication& captured,WaterPhysicsGuard guard,
		std::span<const WaterPhysicsFrameBinding> clocks,std::span<const WaterPhysicsBodyIntent> actors,
		std::span<const WaterRuntimeImpulseRequest> requests,std::shared_ptr<const WaterPhysicsInputValidity> validity,
		std::uint64_t generation, WaterPhysicsLimits limits, WaterRuntimeSourcePreparation sources,
		std::shared_ptr<const WaterPhysicsObserverFactory> observers, WaterRuntimeContactPreparation contacts)
	{
		WaterRuntimeOwnerStage stage;
		stage.capturedPublication=captured;stage.guard=guard;
		stage.authoringBase=SelectWaterRuntimeBase(std::move(prepared),captured);
		const auto& base=stage.authoringBase;
		if(!base||!generation||!validity||!guard.sceneGeneration||guard.sceneGeneration!=base->sceneGeneration
			||guard.waterEpoch!=base->time.epoch||!guard.authoredRevision||!guard.physicsScheduleGeneration
			||!limits.logicalTicks||!limits.consumers||!limits.participants||!limits.forceTerms||requests.size()>128)return stage;
		if(base->bodies.empty()&&!sources.batch)
		{
			stage.reason=WaterRuntimeOwnerReason::Dry; // no Water => no provider observers/forces, even if actors opted in
			return stage;
		}
		if(clocks.empty()) { stage.reason=WaterRuntimeOwnerReason::Frozen;return stage; }
		if(!observers&&std::any_of(actors.begin(),actors.end(),[](const auto& actor){return actor.requiresForces;}))
		{ stage.reason=WaterRuntimeOwnerReason::UnsupportedProducer;return stage; }
		for(std::size_t i=0;i<requests.size();++i)
		{
			const auto& request=requests[i];
			const auto body=std::find_if(base->bodies.begin(),base->bodies.end(),[&](const auto& b){return b&&b->identity==request.impulse.body;});
			if(!request.requestId||body==base->bodies.end()||request.componentGeneration!=(*body)->componentGeneration
				||request.transformRevision!=(*body)->transformRevision||!request.resources||!request.resources->grid||!request.resources->controls||request.resources->identity!=(*body)->identity
				||request.resources->componentGeneration!=request.componentGeneration||request.resources->transformRevision!=request.transformRevision
				||request.resources->grid->boundary!=(*body)->boundary||request.impulse.epoch!=base->time.epoch
				||base->time.tick==std::numeric_limits<std::uint64_t>::max()||request.impulse.targetTick!=base->time.tick+1)return stage;
			for(std::size_t j=0;j<i;++j)if(requests[j].requestId==request.requestId
				||(requests[j].impulse.sourceId==request.impulse.sourceId&&requests[j].impulse.sequence==request.impulse.sequence))return stage;
		}
		auto sourceBatch = sources.batch;
		auto kernel=std::make_shared<WaterRuntimeKernel>(std::vector<WaterRuntimeImpulseRequest>(requests.begin(),requests.end()),
			limits.logicalTicks,std::move(sources),std::move(observers),contacts,guard,generation,clocks.front().waterDeltaSeconds);
		auto input=std::make_shared<WaterPhysicsRuntimeInput>();
		input->inputGeneration=generation;input->base=base;input->guard=guard;input->limits=limits;
		input->clocks.assign(clocks.begin(),clocks.end());input->bodies.assign(actors.begin(),actors.end());
		input->kernel=kernel;input->validity=std::move(validity);input->sources=std::move(sourceBatch);
		input->contactRecipes=std::move(contacts.recipes);input->priorContacts=std::move(contacts.prior);
		stage.input=std::move(input);stage.kernel=std::move(kernel);stage.reason=WaterRuntimeOwnerReason::None;
		return stage;
	}
	WaterRuntimeOwnerAdoption PrepareWaterRuntimeAdoption(const WaterRuntimeOwnerStage& stage,
		const std::shared_ptr<const WaterPhysicsRuntimeOutput>& output,WaterPhysicsGuard current)
	{
		WaterRuntimeOwnerAdoption result;
		result.publication=stage.capturedPublication;
		if(!stage.authoringBase)return result;
		if(current!=stage.guard){result.reason=WaterRuntimeOwnerReason::Stale;
			result.requiresNewEpoch=output&&stage.input&&output->inputGeneration==stage.input->inputGeneration&&output->actualProviderSteps!=0;return result;}
		if(stage.reason==WaterRuntimeOwnerReason::Dry||stage.reason==WaterRuntimeOwnerReason::Frozen)
		{
			// Retire authoring or retain a frozen surface; neither branch claims a
			// provider tick, an effect dispatch or a queued request acknowledgement.
			result.reason=stage.reason;
			result.publication={stage.authoringBase,stage.capturedPublication.current&&stage.capturedPublication.current->time.epoch==stage.authoringBase->time.epoch
				&&stage.capturedPublication.current->sceneGeneration==stage.authoringBase->sceneGeneration?stage.capturedPublication.current:nullptr};
			return result;
		}
		if(!stage.input||!stage.kernel||current!=stage.input->guard) { result.reason=WaterRuntimeOwnerReason::Stale;return result; }
		if(!output) {
			// Paused/omitted Physics still permits ordinary authored geometry edits
			// at the same WaterTime. It never acknowledges a tick or an impulse.
			result.reason=WaterRuntimeOwnerReason::PendingPhysics;
			if (stage.authoringBase == stage.capturedPublication.current)
			{
				// A display frame shorter than one provider step must not reset parcels,
				// their ages or their sequence. Rebuild eligibility from this frame's
				// copied source membership so a removed owner cannot survive the hold.
				if (stage.input->sources)
					result.publication.sources = stage.input->sources->PreparePublication(
						stage.authoringBase, stage.capturedPublication.sources);
				else
					result.publication.sources.reset();
				return result;
			}
			result.publication={stage.authoringBase,stage.capturedPublication.current&&stage.capturedPublication.current->sceneGeneration==stage.authoringBase->sceneGeneration
				&&stage.capturedPublication.current->time.epoch==stage.authoringBase->time.epoch?stage.capturedPublication.current:nullptr};
			return result;
		}
		if(output->inputGeneration!=stage.input->inputGeneration||output->guard!=stage.input->guard)
		{ result.reason=WaterRuntimeOwnerReason::Stale;return result; }
		if(output->status!=WaterPhysicsRuntimeStatus::Completed||output->decision!=WaterPhysicsDecision::Accepted)
		{
			result.reason=output->status==WaterPhysicsRuntimeStatus::Failed?WaterRuntimeOwnerReason::ProviderFailed:WaterRuntimeOwnerReason::Stale;
			result.requiresNewEpoch=output->status==WaterPhysicsRuntimeStatus::Failed;
			return result;
		}
		if(!output->schedule||output->schedule->base!=stage.input->base||output->schedule->guard!=stage.input->guard
			||output->completedLogicalTicks!=output->schedule->slots.size()
			||output->actualProviderSteps!=output->completed.size()) { result.reason=WaterRuntimeOwnerReason::Stale;return result; }
		std::size_t row=0,actualTerms=0;
		for(const auto& slot:output->schedule->slots)for(const auto& token:slot.consumers)
		{
			if(row>=output->completed.size()||!output->completed[row]) { result.reason=WaterRuntimeOwnerReason::Stale;return result; }
			const auto& completion=*output->completed[row++];
			const auto& actual=completion.token;
			const auto expectedActors=std::count_if(stage.input->bodies.begin(),stage.input->bodies.end(),[&](const auto& body){return body.expectedFrame==token.frame;});
			if(completion.participants.size()!=expectedActors||completion.pre.size()!=completion.participants.size()
				||completion.post.size()!=completion.participants.size()){result.reason=WaterRuntimeOwnerReason::Stale;return result;}
			for(const auto& actor:completion.participants) {
				const auto expected=std::find_if(stage.input->bodies.begin(),stage.input->bodies.end(),[&](const auto& intent){return intent.objectId==actor.objectId&&intent.expectedFrame==token.frame;});
				if(expected==stage.input->bodies.end()||expected->objectGeneration!=actor.objectGeneration||expected->rigidComponentGeneration!=actor.componentGeneration
					||actor.body.worldId!=token.request.world.worldId||actor.body.worldGeneration!=token.request.world.worldGeneration)
				{result.reason=WaterRuntimeOwnerReason::Stale;return result;}
			}
			for(const auto& term:completion.forces) {
				if(term.participantIndex>=completion.participants.size()||!term.newtons.IsFinite()||!term.localFramePoint.IsFinite()) {result.reason=WaterRuntimeOwnerReason::Stale;return result;}
				const auto& actor=completion.participants[term.participantIndex];
				const auto intent=std::find_if(stage.input->bodies.begin(),stage.input->bodies.end(),[&](const auto& value){return value.objectId==actor.objectId&&value.expectedFrame==token.frame;});
				if(intent==stage.input->bodies.end()||!intent->requiresForces){result.reason=WaterRuntimeOwnerReason::Stale;return result;}
				++actualTerms;
			}
			if(actual.scheduleId!=token.scheduleId||actual.ordinal!=token.ordinal||actual.frame!=token.frame||actual.request.world!=token.request.world
				||actual.request.tick!=token.request.tick||actual.request.deltaTime!=token.request.deltaTime||actual.request.substepIndex!=token.request.substepIndex
				||actual.request.explicitPausedStep!=token.request.explicitPausedStep||!SameTime(actual.waterTime,token.waterTime)
				||actual.canonicalOrigin!=token.canonicalOrigin||actual.maximumLocalMagnitudeMetres!=token.maximumLocalMagnitudeMetres)
			{ result.reason=WaterRuntimeOwnerReason::Stale;return result; }
		}
		const auto& accepted=output->publication.current;
		if(actualTerms!=output->actualWaterForceTerms||row!=output->completed.size()||!accepted||accepted->sceneGeneration!=stage.input->base->sceneGeneration
			||accepted->bodies!=stage.input->base->bodies||accepted->authoredValueMutationRevision!=stage.input->base->authoredValueMutationRevision
			||(!output->schedule->slots.empty()&&(!stage.kernel->Owns(accepted)||!SameTime(accepted->time,output->schedule->slots.back().time)))
			||(output->schedule->slots.empty()&&accepted!=stage.input->base))
		{ result.reason=WaterRuntimeOwnerReason::Stale;result.requiresNewEpoch=true;return result; }
		if(!output->schedule->slots.empty()) {
			const auto& prior=output->publication.previous;
			const auto count=output->schedule->slots.size();
			if((count==1&&prior!=stage.input->base)||(count>1&&(!stage.kernel->Owns(prior)||!SameTime(prior->time,output->schedule->slots[count-2].time))))
			{result.reason=WaterRuntimeOwnerReason::Stale;result.requiresNewEpoch=true;return result;}
		}
		result.publication=output->publication;
		if (stage.input->sources)
			result.publication.sources = stage.input->sources->PreparePublication(accepted, stage.capturedPublication.sources);
		// Exact protected copies are fully prepared before the caller swaps both
		// surface/effect owners. A rejected adoption leaves every prior owner intact.
		for(const auto& receipt:stage.kernel->PreparedReceipts())if(receipt.time.tick<=accepted->time.tick)result.receipts.push_back(receipt);
		for(auto receipt:stage.kernel->PreparedContactReceipts()) {
			if(receipt.targetTime.tick>accepted->time.tick)continue; // No real slot => no acknowledgement.
			if(receipt.status==WaterContactImpulseStatus::Prepared) {
				const auto slot=std::find_if(output->schedule->slots.begin(),output->schedule->slots.end(),[&](const auto& row){return SameTime(row.time,receipt.targetTime);});
				const auto root=std::find(output->contactRoots.begin(),output->contactRoots.end(),receipt.preparedTarget);
				const bool actual=slot!=output->schedule->slots.end()&&root!=output->contactRoots.end()
					&&stage.kernel->Owns(receipt.preparedTarget)&&SameTime(receipt.preparedTarget->time,receipt.targetTime);
				if(!actual){receipt.status=WaterContactImpulseStatus::StaleWater;receipt.preparedTarget.reset();}
				else receipt.status=WaterContactImpulseStatus::Applied;
			}
			result.contactReceipts.push_back(std::move(receipt));
		}
		result.reason=WaterRuntimeOwnerReason::None;
		return result;
	}
}
