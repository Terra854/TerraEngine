#include "WaterActorForceFactory.h"
#include "Water/WaterActorForceDomain.h"
#include "Components/WaterInteractionComponent.h"
#include <algorithm>
#include <cmath>
namespace TerraEngine::Water
{
	using namespace Physics;
	using namespace Physics::Backend;
	namespace
	{
		bool SameFrame(const PhysicsFrameDescriptor& a,const PhysicsFrameDescriptor& b) noexcept
		{ return a.frame==b.frame&&a.world==b.world&&a.canonicalOrigin==b.canonicalOrigin&&a.maximumLocalMagnitudeMetres==b.maximumLocalMagnitudeMetres; }
		bool SameParticipant(const PhysicsStepParticipant& a,const PhysicsStepParticipant& b) noexcept
		{ return a.body==b.body&&a.objectId==b.objectId&&a.objectGeneration==b.objectGeneration&&a.componentGeneration==b.componentGeneration; }
		bool Domain(const WaterSurfaceState& root) noexcept
		{
			if(!root.disturbances.empty())return false;
			std::size_t enabled=0;
			for(const auto& body:root.bodies)if(body&&body->enabled) {
				if(body->outdoor||!body->boundary||!body->resources.empty())return false;
				++enabled;
			}
			return enabled==1;
		}
		class AggregateObserver final : public WaterPhysicsBoundObserver
		{
		public:
			struct Slot
			{
				std::size_t participant=0;
				std::unique_ptr<WaterPhysicsBoundObserver> observer;
				std::vector<PhysicsStepForceAtPoint> scratch;
			};
			std::vector<Slot> slots;
			std::vector<PhysicsStepParticipant> expected;
			std::size_t maximumTerms=0;
			bool Bind(const WaterPhysicsDispatch& dispatch) noexcept override
			{
				for(auto& slot:slots)if(!slot.observer->Bind(dispatch))return false;
				return true;
			}
			PhysicsStepForcePreparation Prepare(const PhysicsBackendStepRequest& request,std::span<const PhysicsBackendBodyState> pre,
				std::span<PhysicsStepForceAtPoint> output,std::size_t& count) noexcept override
			{
				count=0;
				if(pre.size()!=expected.size())return PhysicsStepForcePreparation::Rejected;
				for(std::size_t i=0;i<pre.size();++i)
					if(pre[i].handle!=expected[i].body||pre[i].objectId!=expected[i].objectId||pre[i].objectGeneration!=expected[i].objectGeneration
						||pre[i].componentGeneration!=expected[i].componentGeneration)return PhysicsStepForcePreparation::Rejected;
				if(output.size()<maximumTerms)return PhysicsStepForcePreparation::Capacity;
				std::size_t staged=0;
				for(auto& slot:slots) {
					std::size_t terms=0;
					const auto result=slot.observer->Prepare(request,pre.subspan(slot.participant,1),slot.scratch,terms);
					if(result!=PhysicsStepForcePreparation::Ready)return result;
					if(terms>slot.scratch.size()||terms>output.size()-staged)return PhysicsStepForcePreparation::Capacity;
					for(const auto& term:std::span(slot.scratch).first(terms)) {
						if(term.participantIndex!=0)return PhysicsStepForcePreparation::Rejected;
						auto mapped=term;mapped.participantIndex=slot.participant;output[staged++]=mapped;
					}
				}
				// The native adapter sees one all-or-nothing frame batch only after
				// every independent actor produced valid copied force terms.
				count=staged;return PhysicsStepForcePreparation::Ready;
			}
		};
	}
	std::unique_ptr<WaterPhysicsBoundObserver> WaterActorForceFactory::Create(const PhysicsFrameDescriptor& frame,
		std::span<const PhysicsStepParticipant> participants) const
	{
		auto result=std::make_unique<AggregateObserver>();
		result->expected.assign(participants.begin(),participants.end());
		const auto expectedCount=std::count_if(actors.begin(),actors.end(),[&](const auto& actor){return actor.binding.frame==frame.frame;});
		if(participants.size()!=expectedCount)return {};
		for(std::size_t i=0;i<participants.size();++i) {
			const auto found=std::find_if(actors.begin(),actors.end(),[&](const auto& actor){return actor.binding.frame==frame.frame&&SameParticipant(actor.binding.participant,participants[i]);});
			if(found==actors.end()||!SameFrame(found->descriptor,frame))return {};
			if(!found->binding.forcesEnabled)continue;
			auto observer=PrepareWaterRigidActorObserver(found->binding,found->binding,found->settings);
			if(!observer.observer)return {};
			AggregateObserver::Slot slot;slot.participant=i;slot.observer=std::move(observer.observer);slot.scratch.resize(found->binding.localSamplePoints.size());
			result->maximumTerms+=slot.scratch.size();result->slots.push_back(std::move(slot));
		}
		return result;
	}
	std::vector<WaterRigidContactInput> WaterActorForceFactory::CopyPostInputs(const WaterPhysicsDispatch& dispatch,const WaterPhysicsStepCompletion& completed) const
	{
		std::vector<WaterRigidContactInput> result;
		for(const auto& actor:actors)if(actor.contactIntent&&actor.binding.frame==dispatch.token.frame) {
			const auto found=std::find_if(completed.participants.begin(),completed.participants.end(),[&](const auto& p){return SameParticipant(p,actor.binding.participant);});
			if(found==completed.participants.end()) {
				WaterRigidContactInput stale;stale.reason=WaterRigidContactInputReason::Stale;stale.actor=actor.binding;stale.water=dispatch.water;stale.token=dispatch.token;
				result.push_back(std::move(stale));continue;
			}
			const auto index=std::size_t(found-completed.participants.begin());
			if(index>=completed.pre.size()||index>=completed.post.size()) {
				WaterRigidContactInput invalid;invalid.actor=actor.binding;invalid.water=dispatch.water;invalid.token=dispatch.token;result.push_back(std::move(invalid));continue;
			}
			WaterPhysicsStepCompletion one;one.token=completed.token;one.participants={*found};one.pre={completed.pre[index]};one.post={completed.post[index]};
			result.push_back(CopyWaterRigidContactInput(actor.binding,actor.binding,dispatch,one));
		}
		return result;
	}
	WaterActorPreparedInputs PrepareWaterActorInputs(const WaterActorAuthoringCapture& capture,std::span<const WaterActorProviderRow> providers,
		const WaterSurfaceState& water,WaterPhysicsLimits limits,const WaterActorFluidPolicy& policy)
	{
		WaterActorPreparedInputs result;
		std::vector<WaterActorForceFactory::Actor> admitted;
		for(const auto& source:capture.rows) {
			WaterActorAdmissionRow row;row.identity=source.identity;row.reason=source.reason;
			if(capture.capacityExceeded)row.reason=WaterActorRowReason::Capacity;
			if(row.reason==WaterActorRowReason::Ready&&(!source.authored||!source.authored->active||!source.authored->ValidateAuthoredValues()
				||source.identity.sceneGeneration!=water.sceneGeneration||source.identity.requiresForces!=source.authored->physicsForcesEnabled))row.reason=WaterActorRowReason::InvalidAuthoring;
			if(row.reason==WaterActorRowReason::Ready) {
				const auto provider=std::find_if(providers.begin(),providers.end(),[&](const auto& p){return p.identity==source.identity;});
				if(provider==providers.end())row.reason=WaterActorRowReason::PendingProvider;
				else {row.providerCapture=*provider;row.reason=provider->reason;}
			}
			if(row.reason==WaterActorRowReason::Ready&&(!std::isfinite(policy.densityKilogramsPerCubicMetre)||policy.densityKilogramsPerCubicMetre<=0
				||!std::isfinite(policy.linearDragNewtonsPerMetrePerSecond)||policy.linearDragNewtonsPerMetrePerSecond<0
				||!std::isfinite(policy.maximumPointForceNewtons)||policy.maximumPointForceNewtons<=0))row.reason=WaterActorRowReason::InvalidAuthoring;
			if(row.reason==WaterActorRowReason::Ready) {
				const auto& proof=row.providerCapture;
				if(!proof.membership.IsValid()||!proof.descriptor.IsValid()||proof.descriptor.frame!=proof.membership.frame
					||proof.descriptor.world!=proof.membership.world||proof.body.objectId!=source.identity.objectId
					||proof.body.objectGeneration!=source.identity.objectGeneration||proof.body.componentGeneration!=source.identity.rigidComponentGeneration
					||proof.body.handle.worldId!=proof.membership.world.worldId||proof.body.handle.worldGeneration!=proof.membership.world.worldGeneration)
					row.reason=WaterActorRowReason::Stale;
				const auto* index=proof.authoringOwner?proof.authoringOwner->FindBodyDescriptorIndex(source.identity.objectId):nullptr;
				if(!proof.authoringOwner||proof.authoringOwner->Data().sceneGeneration!=source.identity.sceneGeneration
					||proof.authoringOwner->Data().snapshotGeneration!=proof.authoringSnapshotGeneration||!index
					||index->bodyVectorIndex>=proof.authoringOwner->Data().bodies.size())row.reason=WaterActorRowReason::Stale;
				else {
					const auto& descriptor=proof.authoringOwner->Data().bodies[index->bodyVectorIndex];
					if(descriptor.objectGeneration!=source.identity.objectGeneration||descriptor.componentGeneration!=source.identity.rigidComponentGeneration
						||descriptor.frameMembership.frame!=proof.membership.frame||descriptor.frameMembership.world!=proof.membership.world
						||descriptor.frameMembership.residencyGeneration!=proof.membership.residencyGeneration)row.reason=WaterActorRowReason::Stale;
				}
			}
			if(row.reason==WaterActorRowReason::Ready&&!Domain(water)
				&&!(source.authored->physicsForcesEnabled&&(SelectRiverForceBody(water)||SelectSampledForceBody(water)))
				&& !(!source.authored->physicsForcesEnabled&&source.authored->surfaceContactEnabled
					&&row.providerCapture.body.motionType==PhysicsMotionType::Kinematic&&IsDisplacedPoolContactDomain(water)))row.reason=WaterActorRowReason::UnsupportedWaterDomain;
			if(row.reason==WaterActorRowReason::Ready) {
				WaterActorForceFactory::Actor actor;
				const auto& provider=row.providerCapture;
				actor.binding.participant={provider.body.handle,provider.body.objectId,provider.body.objectGeneration,provider.body.componentGeneration};
				actor.binding.frame=provider.membership.frame;actor.binding.sceneGeneration=source.identity.sceneGeneration;
				actor.binding.interactionGeneration=source.identity.interactionGeneration;actor.binding.forcesEnabled=source.authored->physicsForcesEnabled;
				actor.binding.localSamplePoints.clear();
				for(const auto point:source.authored->samplePointsMetres)actor.binding.localSamplePoints.push_back(point*glm::dvec3(source.scale));
				actor.settings.densityKilogramsPerCubicMetre=policy.densityKilogramsPerCubicMetre;
				actor.settings.gravityMetresPerSecondSquared=-provider.gravity.y;
				actor.settings.linearDragNewtonsPerMetrePerSecond=policy.linearDragNewtonsPerMetrePerSecond;actor.settings.maximumPointForceNewtons=policy.maximumPointForceNewtons;
				actor.descriptor=provider.descriptor;actor.contactIntent=source.authored->surfaceContactEnabled;
				std::size_t actorsInFrame=0,terms=actor.binding.localSamplePoints.size();
				for(const auto& old:admitted)if(old.binding.frame==actor.binding.frame){++actorsInFrame;terms+=old.binding.localSamplePoints.size();}
				if(actorsInFrame>=limits.participants||terms>limits.forceTerms)row.reason=WaterActorRowReason::Capacity;
				else {
					row.forceIntent=actor.binding.forcesEnabled;row.contactIntent=actor.contactIntent;
					result.bodies.push_back({source.identity.objectId,source.identity.objectGeneration,source.identity.rigidComponentGeneration,
						source.identity.interactionGeneration,0,actor.binding.frame,actor.binding.forcesEnabled});
					admitted.push_back(std::move(actor));
				}
			}
			result.rows.push_back(std::move(row));
		}
		result.factory=std::make_shared<WaterActorForceFactory>(std::move(admitted));
		return result;
	}
}
