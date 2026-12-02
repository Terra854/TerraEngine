#include "WaterDynamicContact.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <limits>
#include <glm/gtc/quaternion.hpp>
namespace TerraEngine::Water
{
	WaterDynamicContactResult PrepareWaterDynamicContact(const Physics::Backend::PhysicsDynamicTranslation& motion,
		std::shared_ptr<const WaterSurfaceState> water,const ContactDraft::SourceKey& source,const ContactDraft::SourceKey& current,
		const ContactDraft::History& history,const Scene::WorldPosition& origin,glm::dvec3 localPoint,double half,
		const Physics::Backend::PhysicsDynamicTranslation* previous,const WaterSurfaceState* previousWater)
	{
		using namespace Physics;using namespace Physics::Backend;
		WaterDynamicContactResult out;
		if(!motion.completed||motion.status!=PhysicsDynamicTrajectoryStatus::Completed||!motion.nativeAuthoritySerial
			||!motion.request.world.IsValid()||!motion.request.tick||motion.request.collisionSteps!=1||!motion.frame.IsValid()
			||!std::isfinite(motion.request.deltaTime)||motion.request.deltaTime<=0||!std::isfinite(motion.sweepEndFraction)
			||motion.sweepEndFraction<0||motion.sweepEndFraction>1)return out;
		if(source!=current||!water||water->sceneGeneration!=source.scene||motion.participant.objectId!=source.objectId
			||motion.participant.objectGeneration!=source.objectGeneration){out.reason=WaterKinematicContactReason::Stale;return out;}
		const auto matches=[&](const PhysicsBackendBodyState& state){return state.handle==motion.participant.body&&state.objectId==source.objectId
			&&state.objectGeneration==source.objectGeneration&&state.componentGeneration==motion.participant.componentGeneration;};
		if(!matches(motion.pre)||!matches(motion.post)){out.reason=WaterKinematicContactReason::Stale;return out;}
		if(motion.pre.motionType!=PhysicsMotionType::Dynamic||motion.post.motionType!=PhysicsMotionType::Dynamic
			||motion.sweepStart.rotation!=motion.sweepEnd.rotation){out.reason=WaterKinematicContactReason::Unsupported;return out;}
		const bool changedBefore=motion.pre.pose.position!=motion.sweepStart.position||motion.pre.pose.rotation!=motion.sweepStart.rotation;
		const bool changedAfter=motion.post.pose.position!=motion.sweepEnd.position||motion.post.pose.rotation!=motion.sweepEnd.rotation;
		if((changedBefore&&!motion.discontinuityBefore)||(changedAfter&&!motion.discontinuityAfter))return out;
		// Discontinuities initially reset. A narrow actual-owner requalification
		// below can preserve wet hysteresis through a tiny pure rotation only.
		out.historyReset=motion.discontinuityBefore||(previous&&previous->discontinuityAfter);
		const bool predecessor=previous&&previous->completed&&previous->nativeAuthoritySerial
			&&previous->status==PhysicsDynamicTrajectoryStatus::Completed
			&&previous->request.world==motion.request.world&&previous->frame==motion.frame
			&&previous->request.tick!=UINT64_MAX&&previous->request.tick+1==motion.request.tick
			&&previous->participant.body==motion.participant.body&&previous->participant.objectId==motion.participant.objectId
			&&previous->participant.objectGeneration==motion.participant.objectGeneration&&previous->participant.componentGeneration==motion.participant.componentGeneration
			&&previous->post.pose.position==motion.pre.pose.position&&previous->post.pose.rotation==motion.pre.pose.rotation;
		if(history.source.objectId!=EMPTY_UUID&&!out.historyReset&&!predecessor)
			{out.reason=WaterKinematicContactReason::Stale;return out;}
		const auto& q=motion.sweepStart.rotation;
		const glm::dquat orientation(q.w,q.x,q.y,q.z);
		if(!std::isfinite(glm::dot(orientation,orientation))||std::abs(glm::dot(orientation,orientation)-1)>32*std::numeric_limits<float>::epsilon())return out;
		const auto offset=orientation*localPoint;
		const glm::dvec3 a{motion.sweepStart.position.x,motion.sweepStart.position.y,motion.sweepStart.position.z};
		const glm::dvec3 b{motion.sweepEnd.position.x,motion.sweepEnd.position.y,motion.sweepEnd.position.z};
		const glm::dvec3 velocity{motion.sweepLinearVelocity.x,motion.sweepLinearVelocity.y,motion.sweepLinearVelocity.z};
		for(int axis=0;axis<3;++axis){
			if(!std::isfinite(offset[axis])||!std::isfinite(a[axis])||!std::isfinite(b[axis])||!std::isfinite(velocity[axis])
				||std::abs(a[axis]+offset[axis])>8192||std::abs(b[axis]+offset[axis])>8192)return out;
			// The provider supplies float body positions. This scale-derived float
			// roundoff check validates its declared line without widening wetness.
			const double expected=velocity[axis]*motion.request.deltaTime*motion.sweepEndFraction;
			const double guard=32*std::numeric_limits<float>::epsilon()*std::max({1.0,std::abs(a[axis]),std::abs(b[axis]),std::abs(expected)});
			if(std::abs((b-a)[axis]-expected)>guard)return out;
		}
		if(motion.sweepEndFraction==0&&a!=b)return out;
		const auto from=Scene::ApplyWorldDelta(origin,{{},a+offset}),to=Scene::ApplyWorldDelta(origin,{{},b+offset});
		if(!from.Succeeded()||!to.Succeeded())return out;
		if(out.historyReset&&history.contacting&&history.source==source&&predecessor&&previousWater
			&&!previous->discontinuityAfter&&previous->sweepEnd.position==motion.pre.pose.position
			&&previous->sweepEnd.rotation==motion.pre.pose.rotation&&motion.pre.pose.position==motion.sweepStart.position
			&&previousWater->sceneGeneration==water->sceneGeneration&&previousWater->time.epoch==water->time.epoch
			&&previousWater->time.tick<=water->time.tick&&water->time.tick-previousWater->time.tick<=1
			&&previousWater->time.seconds<=water->time.seconds)
		{
			std::shared_ptr<const WaterPreparedBody> oldBody,newBody;std::size_t oldCount=0,newCount=0;
			for(const auto& body:previousWater->bodies)if(body&&body->enabled){++oldCount;if(body->identity==history.body)oldBody=body;}
			for(const auto& body:water->bodies)if(body&&body->enabled){++newCount;if(body->identity==history.body)newBody=body;}
			if(oldCount==1&&newCount==1&&oldBody&&newBody&&oldBody==newBody&&newBody->boundary&&!newBody->outdoor&&newBody->resources.empty()
				&&newBody->componentGeneration==history.bodyComponentGeneration&&oldBody->componentGeneration==newBody->componentGeneration
				&&oldBody->transformRevision==newBody->transformRevision)
			{
				const auto& oldRotation=previous->sweepEnd.rotation;const glm::dquat oldQ(oldRotation.w,oldRotation.x,oldRotation.y,oldRotation.z);
				const glm::dvec3 oldOrigin{previous->sweepEnd.position.x,previous->sweepEnd.position.y,previous->sweepEnd.position.z};
				const auto oldPoint=Scene::ApplyWorldDelta(origin,{{},oldOrigin+oldQ*localPoint});
				const auto center=Scene::ApplyWorldDelta(origin,{{},a});
				const auto shift=oldPoint.Succeeded()?Scene::LocalizeWorldPosition(from.position,oldPoint.position,1):Scene::WorldLocalizationResult{};
				ContactDraft::Observation oldSample,newSample;
				// .01m is the existing physical exit hysteresis width, not a scene
				// epsilon. Larger changes remain real discontinuities and reset.
				if(oldPoint.Succeeded()&&center.Succeeded()&&shift.Succeeded()&&glm::length(shift.offsetMetres)<=.01
					&&std::isfinite(glm::dot(oldQ,oldQ))&&std::abs(glm::dot(oldQ,oldQ)-1)<=32*std::numeric_limits<float>::epsilon()
					// Bound every possible orientation around the unchanged native body origin.
					&&ContainsWaterFootprintDisk(*newBody->boundary,center.position,glm::length(localPoint))
					&&std::isfinite(previous->worldHalfExtents.y)&&previous->worldHalfExtents.y>0
					&&ContactDraft::Observe(*previousWater,{oldPoint.position,{},1,previous->worldHalfExtents.y},oldSample)==ContactDraft::Reason::Complete
					&&ContactDraft::Observe(*water,{from.position,{},0,half},newSample)==ContactDraft::Reason::Complete
					&&oldSample.wet&&newSample.wet&&oldSample.surface.identity==history.body&&newSample.surface.identity==history.body
					&&oldSample.signedBottomDistance<.01&&newSample.signedBottomDistance<.01)
					out.historyReset=false;
			}
		}
		std::array<WaterContactLinearPiece,2> pieces;std::size_t count=0;
		if(motion.sweepEndFraction>0)pieces[count++]={from.position,to.position,0,motion.sweepEndFraction};
		if(motion.sweepEndFraction<1)pieces[count++]={to.position,to.position,motion.sweepEndFraction,1};
		const ContactDraft::StepKey step{motion.request.world,motion.frame,motion.request.tick,water->time.epoch,water->time.tick};
		const auto prepared=PrepareWaterPiecewiseContact(water,source,current,step,out.historyReset?ContactDraft::History{}:history,
			std::span<const WaterContactLinearPiece>(pieces.data(),count),motion.request.deltaTime,half);
		out.reason=prepared.reason;out.contact=prepared.contact;return out;
	}
}
