#include "WaterActorInput.h"
#include "Components/WaterInteractionComponent.h"
#include "Components/Physics/RigidBodyComponent.h"
#include "Core/Object/ObjectManager.h"
#include <algorithm>
#include <cmath>
namespace TerraEngine::Water
{
	WaterActorAuthoringCapture CaptureWaterActorAuthoring(ObjectManager& objects,std::size_t maximumActors)
	{
		WaterActorAuthoringCapture capture;
		capture.sceneGeneration=objects.GetSceneGeneration();
		capture.membershipRevision=objects.GetRuntimeActiveMembershipRevision();
		capture.componentRevision=objects.GetComponentMutationRevision();
		capture.interactionValueRevision=objects.GetComponentValueMutationRevision(WaterInteractionComponent::kComponentName);
		capture.rigidValueRevision=objects.GetComponentValueMutationRevision(RigidBodyComponent::kComponentName);
		objects.forEachObjectWithComponentsIncludingInactive<WaterInteractionComponent>([&](Object object,const WaterInteractionComponent& component) {
			if(capture.rows.size()>=maximumActors){capture.capacityExceeded=true;return;}
			CapturedWaterActor row;
			row.identity={objects.getUUID(object),capture.sceneGeneration,objects.getObjectLifetimeGeneration(object),0,objects.getObjectComponentGeneration(object)};
			row.authored=std::make_shared<const WaterInteractionComponent>(component);row.identity.requiresForces=component.physicsForcesEnabled;
			if(component.active&&objects.isObjectActiveInHierarchy(object)&&(component.physicsForcesEnabled||component.surfaceContactEnabled)) {
				const auto* rigid=objects.getRegistry().try_get<RigidBodyComponent>(object.EntityId());
				const auto pose=objects.GetResolvedWorldPose(object);
				if(!component.ValidateAuthoredValues()||!pose)row.reason=WaterActorRowReason::InvalidAuthoring;
				else if(!rigid||!rigid->active||!rigid->enabled)row.reason=WaterActorRowReason::PendingProvider;
				else if(rigid->motionType!=Physics::PhysicsMotionType::Dynamic
					&&(rigid->motionType!=Physics::PhysicsMotionType::Kinematic||component.physicsForcesEnabled))row.reason=WaterActorRowReason::UnsupportedMotion;
				else {
					row.identity.rigidComponentGeneration=objects.getObjectComponentGeneration(object);
					row.scale=pose->scale;row.transformRevision=objects.GetObjectTransformRevision(object);row.reason=WaterActorRowReason::Ready;
					for(const auto point:component.samplePointsMetres) {
						const auto baked=point*glm::dvec3(row.scale);
						for(int axis=0;axis<3;++axis)if(!std::isfinite(row.scale[axis])||row.scale[axis]==0||!std::isfinite(baked[axis]))row.reason=WaterActorRowReason::InvalidAuthoring;
						if(row.reason==WaterActorRowReason::Ready&&glm::length(baked)>8192)row.reason=WaterActorRowReason::UnsupportedSamplingRange;
					}
				}
			}
			capture.rows.push_back(std::move(row));
		});
		std::sort(capture.rows.begin(),capture.rows.end(),[](const auto& a,const auto& b){return a.identity.objectId<b.identity.objectId;});
		return capture;
	}
	bool IsWaterActorAuthoringCurrent(const WaterActorAuthoringCapture& capture,ObjectManager& objects) noexcept
	{
		try {
			if(capture.capacityExceeded||objects.GetSceneGeneration()!=capture.sceneGeneration
				||objects.GetRuntimeActiveMembershipRevision()!=capture.membershipRevision||objects.GetComponentMutationRevision()!=capture.componentRevision
				||objects.GetComponentValueMutationRevision(WaterInteractionComponent::kComponentName)!=capture.interactionValueRevision
				||objects.GetComponentValueMutationRevision(RigidBodyComponent::kComponentName)!=capture.rigidValueRevision)return false;
			for(const auto& row:capture.rows) {
				const auto object=objects.getObject(row.identity.objectId);
				if(!object||objects.getObjectLifetimeGeneration(*object)!=row.identity.objectGeneration
					||objects.getObjectComponentGeneration(*object)!=row.identity.interactionGeneration)return false;
				const auto* current=objects.getRegistry().try_get<WaterInteractionComponent>(object->EntityId());
				if(!current||!row.authored||!WaterInteractionComponent::MatchesAuthoredValues(*current,*row.authored))return false;
				if(row.reason==WaterActorRowReason::Ready) {
					const auto pose=objects.GetResolvedWorldPose(*object);
					if(!pose||pose->scale!=row.scale)return false;
				}
			}
			// Physics-owned position/rotation changes are expected. Only durable
			// settings/scale/lifetimes authorize sample offsets, never old poses.
			return true;
		} catch(...) {return false;}
	}
}
