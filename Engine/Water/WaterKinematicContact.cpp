#include "WaterKinematicContact.h"
#include "Water/WaterFrozenPoolContact.h"
#include "Water/WaterPiecewiseContact.h"
#include "Water/WaterDisturbance.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <glm/gtc/quaternion.hpp>
namespace TerraEngine::Water
{
	namespace
	{
		bool CertifyPoolYaw(const WaterSurfaceState& water,const WaterPreparedBody& pool,
			const Scene::WorldPosition& initialSample,double radius,double halfThickness,double hysteresis)
		{
			// Yaw preserves the sample Y while Jolt rotates around its centered
			// origin. Certify all possible heights under its horizontal arc.
			const auto& boundary=*pool.boundary;
			if(!ContainsWaterFootprintDisk(boundary,initialSample,radius))return false;
			const auto local=Scene::LocalizeWorldPosition(initialSample,boundary.waterlineOrigin,kMaximumWaterBoundaryCoordinateMetres);
			if(!local.Succeeded())return false;
			std::array<double,2> heights{0,0};
			const auto field=std::find_if(water.disturbances.begin(),water.disturbances.end(),[&](const auto& row){return row.identity==pool.identity;});
			if(field!=water.disturbances.end()&&field->applySurfaceDisplacement&&field->frame&&!field->frame->tiles.empty()){
				if(!field->frame->grid||field->frame->grid->boundary!=pool.boundary)return false;
				const auto bounds=BoundWaterRippleHeightsInDisk(*field->frame,initialSample,radius);
				if(!bounds)return false;
				heights=*bounds;
			}
			// An ambiguous crossing during rotation cannot be reconstructed as a
			// linear crossing. Leave that slot unsupported instead of inventing it.
			const double bottom=local.offsetMetres.y-halfThickness;
			return bottom<heights[0]-hysteresis||bottom>heights[1]+hysteresis;
		}
	}

	WaterKinematicContactResult PrepareWaterKinematicContact(
		const Physics::Backend::PhysicsKinematicTranslation& motion,std::shared_ptr<const WaterSurfaceState> water,
		const ContactDraft::SourceKey& source,const ContactDraft::SourceKey& current,
		const ContactDraft::History& prior,const Scene::WorldPosition& origin,glm::dvec3 localPoint,double halfThickness,double hysteresis,
		const Physics::Backend::PhysicsKinematicTranslation* previous)
	{
		using namespace Physics;using namespace Physics::Backend;
		WaterKinematicContactResult result;
		if(!motion.completed||!motion.targetAccepted||!motion.request.tick||!motion.request.world.IsValid()
			||motion.request.collisionSteps!=1||!std::isfinite(motion.request.deltaTime)||motion.request.deltaTime<=0
			||!std::isfinite(halfThickness)||halfThickness<=0||!std::isfinite(hysteresis)||hysteresis<0)return result;
		if(source!=current||!water||water->sceneGeneration!=source.scene||motion.participant.objectId!=source.objectId
			||motion.participant.objectGeneration!=source.objectGeneration){result.reason=WaterKinematicContactReason::Stale;return result;}
		const auto& a=motion.pre;const auto& b=motion.post;
		if(a.handle!=motion.participant.body||b.handle!=a.handle||a.objectId!=source.objectId||b.objectId!=source.objectId
			||a.objectGeneration!=source.objectGeneration||b.objectGeneration!=source.objectGeneration
			||a.componentGeneration!=motion.participant.componentGeneration||b.componentGeneration!=a.componentGeneration)
		{result.reason=WaterKinematicContactReason::Stale;return result;}
		const auto& omega=a.angularVelocity;
		const bool rotating=omega.y!=0&&omega.x==0&&omega.z==0&&a.pose.rotation.x==0&&a.pose.rotation.z==0
			&&b.pose.rotation.x==0&&b.pose.rotation.z==0&&a.waterCenterOfMassPosition==a.pose.position&&b.waterCenterOfMassPosition==b.pose.position;
		const bool fixed=omega==PhysicsVector3{}&&a.pose.rotation==b.pose.rotation;
		if(a.motionType!=PhysicsMotionType::Kinematic||b.motionType!=PhysicsMotionType::Kinematic
			||(!fixed&&!rotating)||a.angularVelocity!=b.angularVelocity||a.linearVelocity!=b.linearVelocity)
		{result.reason=WaterKinematicContactReason::Unsupported;return result;}
		if(prior.source.objectId!=EMPTY_UUID) {
			// Across ticks, an accepted old receipt must physically end exactly
			// where this native target begins. Teleports and gaps cannot
			// silently reuse the old hysteresis/contact owner.
			if(!previous||!previous->completed||!previous->targetAccepted
				||previous->request.world!=motion.request.world||previous->frame!=motion.frame
				||previous->request.tick==UINT64_MAX||previous->request.tick+1!=motion.request.tick
				||previous->participant.body!=motion.participant.body||previous->participant.objectId!=motion.participant.objectId
				||previous->participant.objectGeneration!=motion.participant.objectGeneration
				||previous->participant.componentGeneration!=motion.participant.componentGeneration
				||previous->post.pose.position!=a.pose.position||previous->post.pose.rotation!=a.pose.rotation)
			{result.reason=WaterKinematicContactReason::Stale;return result;}
		}
		std::shared_ptr<const WaterPreparedBody> pool;bool calmOutdoor=false;
		for(const auto& body:water->bodies)if(body&&body->enabled){
			if(pool){result.reason=WaterKinematicContactReason::Unsupported;return result;}
			if(body->outdoor){if(!IsCalmFiniteWaterContactBody(*body)){result.reason=WaterKinematicContactReason::Unsupported;return result;}calmOutdoor=true;}
			else if(!body->boundary||!body->resources.empty()){result.reason=WaterKinematicContactReason::Unsupported;return result;}
			pool=body;
		}
		if(!pool)return result;
		// The provider integrates yaw before translating. Use the actual rotated
		// point for the existing exact linear Pool sweep below.
		const auto& q=b.pose.rotation;const glm::dvec3 offset=glm::dquat(q.w,q.x,q.y,q.z)*localPoint;
		const glm::dvec3 fromLocal{a.pose.position.x,a.pose.position.y,a.pose.position.z},toLocal{b.pose.position.x,b.pose.position.y,b.pose.position.z};
		for(int i=0;i<3;++i)if(!std::isfinite(offset[i])||std::abs(fromLocal[i])>8192||std::abs(toLocal[i])>8192)return result;
		if(rotating){
			const auto& start=a.pose.rotation;
			const auto startOffset=glm::dquat(start.w,start.x,start.y,start.z)*localPoint;
			const auto sample=Scene::ApplyWorldDelta(origin,{{},fromLocal+startOffset});
			const double horizontalRadius=std::hypot(localPoint.x,localPoint.z);
			const double radians=std::abs(double(omega.y)*motion.request.deltaTime);
			const double guard=16*std::numeric_limits<float>::epsilon()*std::max(1.0,horizontalRadius);
			const double radius=horizontalRadius*std::min(radians,2.0)+guard;
			if(calmOutdoor||!sample.Succeeded()||!std::isfinite(radians)||!CertifyPoolYaw(*water,*pool,sample.position,radius,halfThickness,hysteresis))
			{result.reason=WaterKinematicContactReason::Unsupported;return result;}
		}
		const auto from=Scene::ApplyWorldDelta(origin,{{},fromLocal+offset}),to=Scene::ApplyWorldDelta(origin,{{},toLocal+offset});
		if(!from.Succeeded()||!to.Succeeded())return result;
		if(calmOutdoor){
			// Reuse the completed fixed-rotation native target, not an invented
			// endpoint sweep. The exact finite Lake/River kernel owns top/bottom
			// and triangle partitions. Active waves/resource-depth remain rejected.
			if(hysteresis!=.01||motion.status!=PhysicsKinematicTrajectoryStatus::Completed||!motion.commandId||!motion.nativeAuthoritySerial)
				{result.reason=WaterKinematicContactReason::Unsupported;return result;}
			const WaterContactLinearPiece piece{from.position,to.position,0,1};
			const ContactDraft::StepKey step{motion.request.world,motion.frame,motion.request.tick,water->time.epoch,water->time.tick};
			const auto contact=PrepareWaterPiecewiseContact(water,source,current,step,prior,{&piece,1},motion.request.deltaTime,halfThickness);
			result.reason=contact.reason;result.contact=contact.contact;
			if(result.contact)result.trajectory=std::make_shared<const PhysicsKinematicTranslation>(motion);
			// result.sweep is intentionally the old Pool-only diagnostic. Outdoor
			// authority is the checked contact frame, never a renamed Pool volume.
			return result;
		}
		result.sweep=SweepWaterStillPoolLinearPath(*pool->boundary,{from.position,to.position,halfThickness,128});
		if(result.sweep.reason!=WaterPoolSweepReason::Complete){result.reason=result.sweep.reason==WaterPoolSweepReason::UnsupportedSkimming?WaterKinematicContactReason::Skimming:WaterKinematicContactReason::Unsupported;return result;}
		std::vector<double> partitions{0,1};
		const auto delta=toLocal-fromLocal;
		if(!water->disturbances.empty()) {
			// The surface is frozen at this genuine completed provider slot.
			// Bilinear-cell and signed-height roots make spatial coverage exact;
			// this deliberately does not claim a moving-Water-time trajectory.
			const auto frozen=PrepareFrozenPoolContactPartition(water,*pool,from.position,to.position,halfThickness,hysteresis,result.sweep);
			if(frozen.reason!=WaterPoolSweepReason::Complete){result.reason=frozen.reason==WaterPoolSweepReason::Capacity?WaterKinematicContactReason::Capacity:
				frozen.reason==WaterPoolSweepReason::UnsupportedSkimming?WaterKinematicContactReason::Skimming:WaterKinematicContactReason::Unsupported;return result;}
			partitions=frozen.cuts;
		} else {
			// Preserve the existing undisturbed ring/cutout path exactly.
			for(const auto& interval:result.sweep.intervals){partitions.push_back(interval.begin);partitions.push_back(interval.end);}
			const auto y=Scene::LocalizeWorldPosition(from.position,pool->boundary->waterlineOrigin,1e6);
			if(!y.Succeeded())return result;
			if(delta.y!=0)for(double plane:{halfThickness-hysteresis,halfThickness+hysteresis}){
				const auto t=(plane-y.offsetMetres.y)/delta.y;if(t>0&&t<1)partitions.push_back(t);}
		}
		std::sort(partitions.begin(),partitions.end());partitions.erase(std::unique(partitions.begin(),partitions.end()),partitions.end());
		if(partitions.size()*2>256){result.reason=WaterKinematicContactReason::Capacity;return result;}
		std::vector<double> samples{0};for(std::size_t i=1;i<partitions.size();++i)samples.push_back((partitions[i-1]+partitions[i])*.5);samples.push_back(1);
		std::vector<ContactDraft::Probe> probes;probes.reserve(samples.size());
		// The actual hull point includes its tangential yaw speed. A vertical
		// axis leaves the exact signed-height crossing derivative unchanged.
		const glm::dvec3 velocity=glm::dvec3(a.linearVelocity.x,a.linearVelocity.y,a.linearVelocity.z)
			+glm::cross(glm::dvec3(omega.x,omega.y,omega.z),offset);
		for(std::size_t sample=0;sample<samples.size();++sample)
		{
			const double t=samples[sample];const auto point=Scene::ApplyWorldDelta(from.position,{{},delta*t});if(!point.Succeeded())return result;
			ContactDraft::Probe probe{point.position,velocity,t,halfThickness};
			if(sample)
			{
				// The midpoint establishes the post-cut sign. Its preceding exact
				// partition cut supplies checked top/hysteresis event coordinates.
				const double cut=sample+1==samples.size()?1.0:partitions[sample-1];
				const auto boundary=Scene::ApplyWorldDelta(from.position,{{},delta*cut});if(!boundary.Succeeded())return result;
				probe.transitionBoundary=ContactDraft::TransitionBoundary{cut,boundary.position};
			}
			probes.push_back(std::move(probe));
		}
		if(!water->disturbances.empty()) {
			WaterPoolSweepResult displaced;displaced.reason=WaterPoolSweepReason::Complete;
			const auto observe=[&](double t,ContactDraft::Observation& value){
				const auto point=Scene::ApplyWorldDelta(from.position,{{},delta*t});
				return point.Succeeded()&&ContactDraft::Observe(*water,{point.position,velocity,t,halfThickness},value)==ContactDraft::Reason::Complete;};
			ContactDraft::Observation first,last;
			if(!observe(0,first)||!observe(1,last))return result;
			displaced.startsWet=first.wet&&first.submergedFraction>0;displaced.endsWet=last.wet&&last.submergedFraction>0;
			for(std::size_t i=1;i<partitions.size();++i){
				ContactDraft::Observation value;if(!observe((partitions[i-1]+partitions[i])*.5,value))return result;
				const bool wet=value.wet&&value.submergedFraction>0;
				if(!displaced.intervals.empty()&&displaced.intervals.back().wet!=wet){
					const auto point=Scene::ApplyWorldDelta(from.position,{{},delta*partitions[i-1]});if(!point.Succeeded())return result;
					displaced.crossings.push_back({partitions[i-1],wet,point.position});}
				displaced.intervals.push_back({partitions[i-1],partitions[i],wet,value.submergedFraction});
			}
			result.sweep=std::move(displaced);
		}
		auto initial=prior;
		if(initial.source.objectId==EMPTY_UUID) {
			// Seed a fresh owner from the actual start sample. Already-submerged
			// starts are not newly crossed surfaces and emit no fake Entry at t=0.
			ContactDraft::Observation start;if(ContactDraft::Observe(*water,probes.front(),start)!=ContactDraft::Reason::Complete)return result;
			initial.source=source;
			if(start.wet&&start.signedBottomDistance < -hysteresis) {
				initial.contacting=true;initial.body=start.surface.identity;
				for(const auto& body:water->bodies)if(body&&body->identity==initial.body)initial.bodyComponentGeneration=body->componentGeneration;
			}
		}
		const ContactDraft::StepKey step{motion.request.world,motion.frame,motion.request.tick,water->time.epoch,water->time.tick};
		// Coverage comes from the locked native translation lane plus exhaustive
		// mathematical ring/slab partition, not from two observed endpoint poses.
		const auto verified=ContactDraft::Evaluate(water,source,current,step,initial,probes,true,hysteresis);
		if(verified.reason!=ContactDraft::Reason::Complete)return result;
		// Reducer currently fixes hysteresis .01. Reject alternate configuration
		// rather than hand it a classifier result it would recompute differently.
		if(hysteresis!=.01){result.reason=WaterKinematicContactReason::Unsupported;return result;}
		result.contact=PrepareWaterInteractionContact(water,source,current,step,initial,probes,true);
		if(result.contact){result.trajectory=std::make_shared<const PhysicsKinematicTranslation>(motion);result.reason=WaterKinematicContactReason::Ready;}return result;
	}
}
