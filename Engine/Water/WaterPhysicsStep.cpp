// No live Scene/Physics/WaterSystem access. Private allocation precedes every
// adoption; rejected work never advances Water publication or consumer state.
#include "WaterPhysicsStep.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include "Water/WaterDisturbance.h"
namespace TerraEngine::Water
{
	using namespace Physics;using namespace Physics::Backend;
	namespace
	{
		bool Same(const PhysicsFixedStepRequest& a,const PhysicsFixedStepRequest& b) noexcept
		{return a.world==b.world&&a.tick==b.tick&&a.deltaTime==b.deltaTime&&a.substepIndex==b.substepIndex&&a.explicitPausedStep==b.explicitPausedStep;}
		bool Same(const WaterPhysicsStepToken& a,const WaterPhysicsStepToken& b) noexcept
		{return a.scheduleId==b.scheduleId&&a.ordinal==b.ordinal&&a.frame==b.frame&&Same(a.request,b.request)
			&&a.canonicalOrigin==b.canonicalOrigin&&a.maximumLocalMagnitudeMetres==b.maximumLocalMagnitudeMetres
			&&a.waterTime.epoch==b.waterTime.epoch&&a.waterTime.tick==b.waterTime.tick&&a.waterTime.seconds==b.waterTime.seconds;}
		bool Frame(const WaterPhysicsStepToken& token,const PhysicsFrameDescriptor& descriptor) noexcept
		{return descriptor.frame==token.frame&&descriptor.world==token.request.world&&descriptor.canonicalOrigin==token.canonicalOrigin
			&&descriptor.maximumLocalMagnitudeMetres==token.maximumLocalMagnitudeMetres;}
		bool State(const PhysicsBackendBodyState& value,const PhysicsStepParticipant& participant) noexcept
		{
			constexpr auto fields=PhysicsBodyStateFieldMask::Pose|PhysicsBodyStateFieldMask::LinearVelocity|PhysicsBodyStateFieldMask::AngularVelocity|PhysicsBodyStateFieldMask::Mass;
			return value.handle==participant.body&&value.objectId==participant.objectId&&value.objectGeneration==participant.objectGeneration
				&&value.componentGeneration==participant.componentGeneration&&HasPhysicsBodyStateFields(value.fields,fields)
				&&value.pose.IsFinite()&&value.linearVelocity.IsFinite()&&value.angularVelocity.IsFinite()&&std::isfinite(value.mass)&&value.mass>=0;
		}
	}
	bool WaterPhysicsStepCoordinator::Current(WaterPhysicsGuard guard) const noexcept {return schedule&&schedule->guard==guard;}
	std::optional<std::size_t> WaterPhysicsStepCoordinator::Consumer(const WaterPhysicsStepToken& token) const noexcept
	{
		if(!schedule||activeSlot>=schedule->slots.size())return {};
		const auto& list=schedule->slots[activeSlot].consumers;
		for(std::size_t i=0;i<list.size();++i)if(Same(token,list[i]))return i;
		return {};
	}
	WaterPhysicsDecision WaterPhysicsStepCoordinator::Prepare(std::shared_ptr<const WaterSurfaceState> base,WaterPhysicsGuard guard,std::span<const WaterPhysicsFramePlan> plans)
	{
		const bool replacement=schedule&&base&&(guard.sceneGeneration!=schedule->guard.sceneGeneration||guard.waterEpoch!=schedule->guard.waterEpoch);
		if(schedule&&failed&&!replacement)return WaterPhysicsDecision::Stale;
		if(schedule&&!replacement&&(!failed&&(activeSlot<slots.size()||publishedSlots<slots.size())))return WaterPhysicsDecision::NotReady;
		if(schedule&&publication.current&&base&&guard.sceneGeneration==publication.current->sceneGeneration&&guard.waterEpoch==publication.current->time.epoch)
		{
			if(base->time.tick!=publication.current->time.tick||base->time.seconds!=publication.current->time.seconds
				||guard.authoredRevision<schedule->guard.authoredRevision||guard.physicsScheduleGeneration<schedule->guard.physicsScheduleGeneration
				||(guard.authoredRevision==schedule->guard.authoredRevision&&base!=publication.current))return WaterPhysicsDecision::Stale;
		}
		if(!base||!base->sceneGeneration||!base->publicationRevision||!base->time.epoch||!std::isfinite(base->time.seconds)||base->time.seconds<0
			||guard.sceneGeneration!=base->sceneGeneration||guard.waterEpoch!=base->time.epoch||!guard.authoredRevision||!guard.physicsScheduleGeneration
			||!limits.logicalTicks||!limits.consumers||!limits.participants||!limits.forceTerms||nextSchedule==0)return WaterPhysicsDecision::Invalid;
		try
		{
			auto next=std::make_shared<WaterPhysicsSchedule>();next->guard=guard;next->base=base;
			std::vector<WaterPhysicsStepToken> flat;float delta=0;double waterDelta=0;
			for(std::size_t f=0;f<plans.size();++f)
			{
				const auto& frame=plans[f];const auto& binding=frame.binding;
				if(!frame.actualPlan||!binding.frame.IsValid()||!binding.world.IsValid()||!std::isfinite(binding.fixedDeltaSeconds)||binding.fixedDeltaSeconds<=0)return WaterPhysicsDecision::Invalid;
				if(frame.dynamicReceiptRows>limits.participants)return WaterPhysicsDecision::Capacity;
				for(std::size_t j=0;j<f;++j)if(plans[j].binding.frame==binding.frame||plans[j].binding.world==binding.world)return WaterPhysicsDecision::Duplicate;
				if(!std::isfinite(binding.maximumLocalMagnitudeMetres)||binding.maximumLocalMagnitudeMetres<=0||binding.maximumLocalMagnitudeMetres>8192.0)return WaterPhysicsDecision::Invalid;
				for(int axis=0;axis<3;++axis)if(!std::isfinite(binding.canonicalOrigin.offsetMetres[axis])||binding.canonicalOrigin.offsetMetres[axis]<-Scene::kWorldCellHalfEdgeMetres||binding.canonicalOrigin.offsetMetres[axis]>=Scene::kWorldCellHalfEdgeMetres)return WaterPhysicsDecision::Invalid;
				if(!std::isfinite(binding.waterDeltaSeconds)||binding.waterDeltaSeconds<=0||static_cast<float>(binding.waterDeltaSeconds)!=binding.fixedDeltaSeconds
					||(waterDelta&&waterDelta!=binding.waterDeltaSeconds))return WaterPhysicsDecision::Invalid;
				if(delta&&delta!=binding.fixedDeltaSeconds)return WaterPhysicsDecision::Invalid;delta=binding.fixedDeltaSeconds;waterDelta=binding.waterDeltaSeconds;next->waterDeltaSeconds=waterDelta;
				std::uint64_t previous=0;
				for(const auto& request:frame.actualPlan->requests)
				{
					if(!request.IsValid()||!std::isfinite(request.deltaTime)||request.world!=binding.world||request.deltaTime!=delta||request.tick<=binding.providerTickOrigin
						||(previous&&request.tick!=previous+1))return WaterPhysicsDecision::Stale;
					previous=request.tick;const auto elapsed=request.tick-binding.providerTickOrigin;
					if(elapsed>std::numeric_limits<std::uint64_t>::max()-binding.waterTickOrigin)return WaterPhysicsDecision::Invalid;
					const auto tick=binding.waterTickOrigin+elapsed;
					if(tick<=base->time.tick||tick-base->time.tick>limits.logicalTicks)return WaterPhysicsDecision::Stale;
					if(flat.size()>=limits.consumers)return WaterPhysicsDecision::Capacity;
					flat.push_back({nextSchedule,0,binding.frame,request,{base->time.epoch,tick,0},binding.canonicalOrigin,binding.maximumLocalMagnitudeMetres});
				}
			}
			std::sort(flat.begin(),flat.end(),[](const auto& a,const auto& b){return a.waterTime.tick!=b.waterTime.tick?a.waterTime.tick<b.waterTime.tick:a.frame<b.frame;});
			std::uint64_t ordinal=0;
			for(auto token:flat)
			{
				if(next->slots.empty()||next->slots.back().time.tick!=token.waterTime.tick)
				{
					if(token.waterTime.tick!=base->time.tick+next->slots.size()+1)return WaterPhysicsDecision::Stale;
					const double seconds=base->time.seconds+double(token.waterTime.tick-base->time.tick)*waterDelta;
					if(!std::isfinite(seconds))return WaterPhysicsDecision::Invalid;
					next->slots.push_back({{base->time.epoch,token.waterTime.tick,seconds},{}});
				}
				token.ordinal=++ordinal;token.waterTime=next->slots.back().time;next->slots.back().consumers.push_back(token);
			}
			std::vector<SlotState> states(next->slots.size());
			for(std::size_t i=0;i<states.size();++i)
			{
				const auto count=next->slots[i].consumers.size();states[i].completed.resize(count);states[i].reserved.reserve(count);
				for(std::size_t j=0;j<count;++j)
				{
					auto copied=std::make_shared<WaterPhysicsStepCompletion>();copied->token=next->slots[i].consumers[j];
					copied->participants.reserve(limits.participants);copied->pre.reserve(limits.participants);copied->post.reserve(limits.participants);copied->forces.reserve(limits.forceTerms);copied->kinematic.reserve(limits.participants);
					const auto frame=std::find_if(plans.begin(),plans.end(),[&](const auto& plan){return plan.binding.frame==copied->token.frame;});
					if(frame!=plans.end())copied->dynamic.reserve(frame->dynamicReceiptRows);
					states[i].reserved.push_back(std::move(copied));
				}
			}
			// Every copy/allocation succeeded before changing any live owner.
			schedule=std::move(next);slots=std::move(states);activeSlot=publishedSlots=0;failed=false;
			if(publication.current!=base)publication={base,{}};++nextSchedule;return WaterPhysicsDecision::Accepted;
		}
		catch(const std::bad_alloc&){return WaterPhysicsDecision::Capacity;}
	}
	WaterPhysicsDecision WaterPhysicsStepCoordinator::StageNext(std::shared_ptr<const WaterSurfaceState> root,WaterPhysicsGuard guard)
	{
		if(!Current(guard))return WaterPhysicsDecision::Stale;
		if(failed||activeSlot>=slots.size())return WaterPhysicsDecision::NotReady;
		if(slots[activeSlot].water)return WaterPhysicsDecision::Duplicate;
		const auto& expected=schedule->slots[activeSlot].time;
		const auto& previous=activeSlot?slots[activeSlot-1].water:schedule->base;
		if(!root||root->sceneGeneration!=guard.sceneGeneration||root->time.epoch!=expected.epoch||root->time.tick!=expected.tick||root->time.seconds!=expected.seconds
			||root->publicationRevision<=previous->publicationRevision||root->bodies!=schedule->base->bodies
			||root->authoredValueMutationRevision!=schedule->base->authoredValueMutationRevision)return WaterPhysicsDecision::Stale;
		for(std::size_t rowIndex=0;rowIndex<root->disturbances.size();++rowIndex)
		{
			const auto& row=root->disturbances[rowIndex];
			if(rowIndex&&root->disturbances[rowIndex-1].identity.objectId>=row.identity.objectId)return WaterPhysicsDecision::Stale;
			const auto body=std::find_if(root->bodies.begin(),root->bodies.end(),[&](const auto& b){return b&&b->identity==row.identity;});
			if(body==root->bodies.end()||(*body)->componentGeneration!=row.componentGeneration||(*body)->transformRevision!=row.transformRevision)return WaterPhysicsDecision::Stale;
			if(row.frame&&(!row.frame->grid||row.frame->grid->identity!=row.identity||row.frame->grid->boundary!=(*body)->boundary
				||row.frame->time.epoch!=expected.epoch||row.frame->time.tick!=expected.tick||row.frame->time.seconds!=expected.seconds
				||(row.applySurfaceDisplacement&&!row.frame->tiles.empty()&&(!row.mesh||row.mesh->grid!=row.frame->grid))))return WaterPhysicsDecision::Stale;
		}
		// Parent prepared this root through the actual solver. Clock equality
		// alone is not proof; this API cannot manufacture dynamic field readiness.
		slots[activeSlot].water=std::move(root);return WaterPhysicsDecision::Accepted;
	}
	std::span<const WaterPhysicsStepToken> WaterPhysicsStepCoordinator::NextConsumers() const noexcept
	{return !schedule||failed||activeSlot>=slots.size()?std::span<const WaterPhysicsStepToken>{}:schedule->slots[activeSlot].consumers;}
	std::optional<WaterPhysicsDispatch> WaterPhysicsStepCoordinator::Acquire(const WaterPhysicsStepToken& token,const PhysicsFrameDescriptor& frame,WaterPhysicsGuard guard) const noexcept
	{
		if(!Current(guard)||failed||!Frame(token,frame))return {};
		const auto i=Consumer(token);if(!i||!slots[activeSlot].water||slots[activeSlot].completed[*i])return {};
		return WaterPhysicsDispatch{token,slots[activeSlot].water};
	}
	WaterPhysicsDecision WaterPhysicsStepCoordinator::Complete(const WaterPhysicsStepToken& token,const PhysicsBackendStepRequest& request,
		const PhysicsBackendResult& result,const PhysicsStepExternalForces& packet,const PhysicsFrameDescriptor& frame,WaterPhysicsGuard guard)
	{
		if(!Current(guard)||failed||!Frame(token,frame))return WaterPhysicsDecision::Stale;
		const auto i=Consumer(token);if(!i)return WaterPhysicsDecision::Stale;
		if(slots[activeSlot].completed[*i])return WaterPhysicsDecision::Duplicate;
		if(!slots[activeSlot].water)return WaterPhysicsDecision::NotReady;
		if(!result.Succeeded()||!packet.completed||(packet.participants.empty()?(packet.forcesAccepted||packet.observer||packet.forceCount):!packet.forcesAccepted))return WaterPhysicsDecision::ProviderFailed;
		if(request.world!=token.request.world||request.tick!=token.request.tick||request.deltaTime!=token.request.deltaTime||request.collisionSteps!=1
			||packet.frame!=token.frame||packet.completedTick!=token.request.tick)return WaterPhysicsDecision::Stale;
		if(packet.participants.size()>limits.participants||packet.pre.size()<packet.participants.size()
			||packet.post.size()<packet.participants.size()||packet.forceCount>packet.forces.size()||packet.forceCount>limits.forceTerms)return WaterPhysicsDecision::Invalid;
		for(std::size_t p=0;p<packet.participants.size();++p)
		{
			const auto& owner=packet.participants[p];
			if(!owner.body.IsValid()||owner.body.worldId!=request.world.worldId||owner.body.worldGeneration!=request.world.worldGeneration
				||owner.objectId==EMPTY_UUID||!owner.objectGeneration||!owner.componentGeneration||!State(packet.pre[p],owner)||!State(packet.post[p],owner))return WaterPhysicsDecision::Stale;
			for(std::size_t prior=0;prior<p;++prior)if(packet.participants[prior].body==owner.body)return WaterPhysicsDecision::Duplicate;
		}
		for(const auto& f:packet.forces.first(packet.forceCount))if(f.participantIndex>=packet.participants.size()||!f.newtons.IsFinite()||!f.localFramePoint.IsFinite())return WaterPhysicsDecision::Invalid;
		if(packet.kinematicResults.size()>packet.participants.size())return WaterPhysicsDecision::Invalid;
		for(std::size_t p=0;p<packet.kinematicResults.size();++p) {
			const auto& proof=packet.kinematicResults[p];if(!proof.completed)continue;
			const auto& participant=packet.participants[p];
			if(!proof.targetAccepted||proof.status!=Physics::Backend::PhysicsKinematicTrajectoryStatus::Completed||!proof.commandId||!proof.nativeAuthoritySerial
				||proof.frame!=token.frame||proof.request.world!=request.world||proof.request.tick!=request.tick||proof.request.deltaTime!=request.deltaTime
				||proof.participant.body!=participant.body||proof.participant.objectId!=participant.objectId||proof.participant.objectGeneration!=participant.objectGeneration
				||proof.participant.componentGeneration!=participant.componentGeneration||proof.pre.pose.position!=packet.pre[p].pose.position||proof.post.pose.position!=packet.post[p].pose.position)
				return WaterPhysicsDecision::Stale;
		}
		if(packet.dynamicResults.size()!=packet.dynamicRequests.size()
			||(!packet.dynamicResults.empty()&&packet.dynamicResults.size()!=packet.participants.size())
			||packet.dynamicResults.size()>slots[activeSlot].reserved[*i]->dynamic.capacity())return WaterPhysicsDecision::Invalid;
		for(std::size_t p=0;p<packet.dynamicResults.size();++p) {
			const auto& proof=packet.dynamicResults[p];
			if(!proof.completed)continue;
			const auto& owner=packet.participants[p];
			if(packet.dynamicRequests[p]!=1||proof.status!=PhysicsDynamicTrajectoryStatus::Completed||!proof.nativeAuthoritySerial
				||proof.frame!=token.frame||proof.request.world!=request.world||proof.request.tick!=request.tick
				||proof.request.deltaTime!=request.deltaTime||proof.request.collisionSteps!=1
				||proof.participant.body!=owner.body||proof.participant.objectId!=owner.objectId||proof.participant.objectGeneration!=owner.objectGeneration
				||proof.participant.componentGeneration!=owner.componentGeneration||!State(proof.pre,owner)||!State(proof.post,owner)
				||proof.pre.motionType!=PhysicsMotionType::Dynamic||proof.post.motionType!=PhysicsMotionType::Dynamic
				||proof.pre.pose!=packet.pre[p].pose||proof.post.pose!=packet.post[p].pose
				||!proof.sweepStart.IsFinite()||!proof.sweepEnd.IsFinite()||proof.sweepStart.rotation!=proof.sweepEnd.rotation
				||!proof.worldHalfExtents.IsFinite()||!proof.sweepLinearVelocity.IsFinite()||!std::isfinite(proof.sweepEndFraction)
				||proof.sweepEndFraction<0||proof.sweepEndFraction>1
				||proof.discontinuityBefore!=(proof.pre.pose!=proof.sweepStart)||proof.discontinuityAfter!=(proof.post.pose!=proof.sweepEnd))
				return WaterPhysicsDecision::Stale;
		}
		try
		{
			auto copied=slots[activeSlot].reserved[*i];
			copied->participants.assign(packet.participants.begin(),packet.participants.end());
			copied->pre.assign(packet.pre.begin(),packet.pre.begin()+packet.participants.size());copied->post.assign(packet.post.begin(),packet.post.begin()+packet.participants.size());
			copied->forces.assign(packet.forces.begin(),packet.forces.begin()+packet.forceCount);
			copied->kinematic.assign(packet.kinematicResults.begin(),packet.kinematicResults.end());
			copied->dynamic.assign(packet.dynamicResults.begin(),packet.dynamicResults.end());
			slots[activeSlot].completed[*i]=std::move(copied);slots[activeSlot].reserved[*i].reset();
			if(std::all_of(slots[activeSlot].completed.begin(),slots[activeSlot].completed.end(),[](const auto& value){return bool(value);}))++activeSlot;
			return WaterPhysicsDecision::Accepted;
		}
		catch(const std::bad_alloc&){return WaterPhysicsDecision::Capacity;}
	}
	WaterPhysicsDecision WaterPhysicsStepCoordinator::Fail(const WaterPhysicsStepToken& token,WaterPhysicsGuard guard) noexcept
	{if(!Current(guard)||!Consumer(token))return WaterPhysicsDecision::Stale;failed=true;return WaterPhysicsDecision::ProviderFailed;}
	WaterPhysicsDecision WaterPhysicsStepCoordinator::PublishCompleted(WaterPhysicsGuard guard) noexcept
	{
		if(!Current(guard))return WaterPhysicsDecision::Stale;
		if(activeSlot==publishedSlots)return WaterPhysicsDecision::NotReady;
		const auto last=activeSlot-1;publication.current=slots[last].water;
		publication.previous=last?slots[last-1].water:schedule->base;publishedSlots=activeSlot;return WaterPhysicsDecision::Accepted;
	}
	std::span<const std::shared_ptr<const WaterPhysicsStepCompletion>> WaterPhysicsStepCoordinator::Completed(std::uint64_t tick) const noexcept
	{
		if(!schedule)return {};
		for(std::size_t i=0;i<activeSlot;++i)if(schedule->slots[i].time.tick==tick)return slots[i].completed;
		return {};
	}
}
