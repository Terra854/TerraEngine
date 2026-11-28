#include "GameViewTemporalReplayPose.h"
#include "Animation/AnimationSystem.h"
#include "Components/AnimatorComponent.h"
#include "Components/CameraComponent.h"
#include "Components/MeshRenderComponent.h"
#include "Core/Object/ObjectManager.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
namespace TerraEngine::TestSupport {
	namespace {
		constexpr std::uint32_t kProducer=0x47565250u;
		void Need(bool value,const char* why){if(!value)throw std::runtime_error(why);}
		void Failure(std::string& out,const char* why) noexcept {try{out=why;}catch(...){out.clear();}}
		bool SamePose(const Scene::WorldPose& a,const Scene::WorldPose& b){
			return a.position.cell==b.position.cell && a.position.offsetMetres==b.position.offsetMetres && a.rotation==b.rotation && a.scale==b.scale;
		}
		const GameViewReplayGeometry& Reference(const GameViewTemporalReplayPoseRequest& r,const std::string& name){
			const auto found=std::find_if(r.referenceGeometry.begin(),r.referenceGeometry.end(),[&](const auto& g){return g.name==name || (name=="replacement-ribbon"&&g.name=="deforming-ribbon");});
			Need(found!=r.referenceGeometry.end(),"Missing immutable imported reference geometry.");return *found;
		}
		std::optional<Object> AnimatorOwner(Object object,ObjectManager& objects){
			for(std::size_t depth=0;depth<1024u;++depth){if(objects.HasComponent<AnimatorComponent>(object))return object;const auto parent=objects.getParent(object);if(!parent)return {};object=*parent;}return {};
		}
		void AddWorld(Scene::Transaction& tx,Scene::TransactionObjectRef target,const Scene::WorldPose& pose){
			Scene::TransactionWriteOperation op;op.kind=Scene::TransactionWriteKind::SetWorldTransform;op.target=target;op.worldPose=pose;tx.writeSet.operations.push_back(std::move(op));
		}
	}
	bool BeginGameViewTemporalReplayPose(const GameViewTemporalReplayPoseRequest& request,GameViewTemporalReplayPoseReceipt& output,std::string& reason) noexcept {
		try {
			Need(request.permit.permitId&&request.producerSequence&&request.producerSequence<=UINT64_MAX/2u&&!request.transactionId.empty()&&request.poseSha256.size()==64u,"Replay pose lacks stable admission identity.");
			auto& objects=ObjectManager::instance();auto& animation=Animation::AnimationSystem::Instance();
			Need(request.permit.lifecycle.projectGeneration!=0&&objects.GetSceneGeneration()==request.permit.camera.sceneGeneration,"Replay scene/camera lifetime changed.");
			const auto camera=objects.getObject(request.permit.camera.cameraId);Need(camera&&objects.HasComponent<CameraComponent>(*camera),"Replay camera is not a live authored camera.");
			Need(objects.getObjectLifetimeGeneration(*camera)==request.permit.camera.objectLifetimeGeneration&&objects.getObjectComponentGeneration(*camera)==request.permit.camera.componentGeneration&&objects.getObjectBindingGeneration(*camera)==request.permit.camera.bindingGeneration,"Replay camera owner changed.");
			std::map<std::string,Object> meshes;for(const auto object:objects.getObjectsWithComponents<MeshRenderComponent>())Need(meshes.emplace(objects.getObjectName(object),object).second,"Ambiguous replay mesh name.");
			GameViewTemporalReplayPoseReceipt candidate;candidate.permitId=request.permit.permitId;
			Scene::TransactionalMutationBuilder builder(request.transactionId,Scene::TransactionOrigin::Test,"GameViewTemporalReplay");builder.ObserveScene(objects).ObserveObject(objects,request.permit.camera.cameraId);
			auto cameraPose=objects.GetCanonicalWorldPose(*camera);Need(cameraPose.has_value(),"Replay camera has no canonical pose.");// Canonical camera motion is the real cut producer. Do not toggle AA,
			// clear history, or synthesize a cut generation for a validation step.
			builder.SetWorldTransform(objects,request.permit.camera.cameraId,request.permit.cameraPose);
			candidate.objects.push_back({"camera",request.permit.camera.cameraId,objects.getObjectLifetimeGeneration(*camera),request.permit.cameraPose});
			std::optional<Object> animator;UUID replacementParent=EMPTY_UUID;
			struct Pending {std::string name;Scene::TransactionObjectRef target;Scene::WorldPose pose;};std::vector<Pending> poses;
			for(const auto& geometry:request.geometry){
				Need(geometry.name=="slanted-panel"||geometry.name=="thin-rigid-foreground"||geometry.name=="deforming-ribbon"||geometry.name=="replacement-ribbon"||geometry.name=="occluder","Unknown replay geometry.");
				auto found=meshes.find(geometry.name);if(found==meshes.end()&&request.replaceRibbon&&geometry.name=="replacement-ribbon")found=meshes.find("deforming-ribbon");Need(found!=meshes.end(),"Real imported replay mesh is missing.");
				const auto object=found->second;const auto id=objects.getUUID(object);const auto* binding=objects.GetComponent<MeshRenderComponent>(object);Need(binding&&binding->spatialObjectId==EMPTY_UUID,"Replay requires ordinary exact object spatial identity.");
				builder.ObserveObject(objects,id);auto pose=objects.GetCanonicalWorldPose(object);Need(pose.has_value()&&pose->rotation==glm::quat(1,0,0,0)&&pose->scale==glm::vec3(1),"Frozen replay requires imported identity orientation/scale.");
				Scene::WorldPose expected=*pose;expected.position={};
				const auto& reference=Reference(request,geometry.name);Need(reference.depth==geometry.depth,"Replay depth rank changed.");
				if(geometry.name=="thin-rigid-foreground"||geometry.name=="occluder"){
					const auto dx=geometry.verticesTicks[0][0]-reference.verticesTicks[0][0],dy=geometry.verticesTicks[0][1]-reference.verticesTicks[0][1];
					for(std::size_t v=0;v<4u;++v)Need(geometry.verticesTicks[v][0]-reference.verticesTicks[v][0]==dx&&geometry.verticesTicks[v][1]-reference.verticesTicks[v][1]==dy,"Rigid replay polygon changed shape.");
					expected.position.offsetMetres={dx/4096.0,-dy/4096.0,0};
				}
				if(geometry.name=="slanted-panel")Need(geometry.verticesTicks==reference.verticesTicks,"Frozen panel vertices changed.");
				Scene::TransactionObjectRef target=Scene::ExistingObject(id);
				if(geometry.name=="deforming-ribbon"||geometry.name=="replacement-ribbon"){
					animator=AnimatorOwner(object,objects);Need(animator.has_value(),"Replay ribbon has no real animator ancestor.");
					if(request.replaceRibbon){
						Need(request.simulationTick==32&&geometry.name=="replacement-ribbon"&&objects.getChildren(object).empty(),"Replacement must retire only the initial ribbon leaf at sample32.");
						const auto parent=objects.getParent(object);Need(parent.has_value(),"Replacement ribbon parent is missing.");builder.ObserveObject(objects,objects.getUUID(*parent));
						replacementParent=objects.getUUID(*parent);
						// A new canonical pose is legal while the local object is a root.
						// Attach it only after the typed world-pose write in this same batch.
						builder.CreateObject(1,"replacement-ribbon").AddComponent(Scene::LocalObject(1),"MeshRenderComponent")
							.UpdateComponentProperty(Scene::LocalObject(1),"MeshRenderComponent","meshId",binding->meshId).UpdateComponentProperty(Scene::LocalObject(1),"MeshRenderComponent","materialId",binding->materialId)
							.DeleteObject(id);target=Scene::LocalObject(1);candidate.retiredObjectId=id;
					}
				}
				poses.push_back({geometry.name,target,expected});
			}
			Need(animator.has_value(),"Replay must retain its actual imported animator.");candidate.animatorObjectId=objects.getUUID(*animator);
			const auto handle=animation.ResolveAnimatorForObject(candidate.animatorObjectId);Need(animation.IsAnimatorInstanceAlive(handle),"Imported animator binding is not ready.");
			auto transaction=builder.Build();for(const auto& pose:poses)AddWorld(transaction,pose.target,pose.pose);
			if(replacementParent!=EMPTY_UUID){Scene::TransactionWriteOperation op;op.kind=Scene::TransactionWriteKind::ReparentObject;op.target=Scene::LocalObject(1);op.parent=Scene::ExistingObject(replacementParent);op.keepWorldOnReparent=true;transaction.writeSet.operations.push_back(std::move(op));}
			candidate.scene=Scene::CommitTransaction(objects,transaction);if(candidate.scene.status!=Scene::TransactionStatus::Committed){output=std::move(candidate);reason=output.scene.message;if(!output.scene.conflicts.empty())reason+=" "+output.scene.conflicts.front().humanMessage;return false;}
			if(request.replaceRibbon){const auto created=candidate.scene.createdObjects.find(1);Need(created!=candidate.scene.createdObjects.end()&&created->second!=candidate.retiredObjectId,"Replacement did not create a real new UUID.");candidate.replacementObjectId=created->second;Need(!objects.getObject(candidate.retiredObjectId),"Retired ribbon is still live.");}
			for(const auto& pose:poses){const auto id=pose.target.localObjectId?candidate.replacementObjectId:pose.target.objectId;const auto object=objects.getObject(id);Need(object.has_value(),"Committed replay object missing.");candidate.objects.push_back({pose.name,id,objects.getObjectLifetimeGeneration(*object),pose.pose});}
			// Pause only a playing owner: the production Pause command correctly
			// rejects an already paused/stopped animator. Seek itself does not run time.
			std::vector<Animation::AnimationCommand> commands;
			const auto before=animation.LoadAnimatorPlaybackState(handle);
			if(before.runState==Animation::AnimatorPlaybackRunState::Playing){Animation::AnimationCommand pause;pause.kind=Animation::AnimationCommandKind::Pause;commands.push_back(pause);}
			Animation::AnimationCommand seek;seek.kind=Animation::AnimationCommandKind::Seek;seek.playbackTick=request.simulationTick;commands.push_back(seek);
			for(std::size_t i=0;i<commands.size();++i){auto& c=commands[i];c.target=handle;c.producerId=kProducer;c.producerSequence=request.producerSequence*2u+i;c.correlationId=request.permit.permitId;}
			candidate.animation=animation.SubmitCommandBatch(commands);if(candidate.animation.status!=Animation::AnimationStatus::Queued){output=std::move(candidate);Failure(reason,"Real replay Pause/Seek batch rejected.");return false;}
			output=std::move(candidate);reason.clear();return true;
		}catch(const std::exception& e){Failure(reason,e.what());return false;}catch(...){Failure(reason,"Replay pose preparation failed.");return false;}
	}
	bool ObserveGameViewTemporalReplayPose(const GameViewTemporalReplayPoseRequest& request,const GameViewTemporalReplayPoseReceipt& receipt,GameViewTemporalReplayPoseObservation& output,std::string& reason) noexcept {
		try{
			Need(receipt.permitId==request.permit.permitId&&receipt.scene.status==Scene::TransactionStatus::Committed,"Replay pose receipt identity differs.");auto& objects=ObjectManager::instance();auto& animation=Animation::AnimationSystem::Instance();
			GameViewTemporalReplayPoseObservation result;result.permitId=receipt.permitId;result.animatorObjectId=receipt.animatorObjectId;result.replacementObjectId=receipt.replacementObjectId;
			for(const auto& proof:receipt.objects){const auto object=objects.getObject(proof.objectId);Need(object&&objects.getObjectLifetimeGeneration(*object)==proof.lifetimeGeneration,"Committed replay object retired.");const auto pose=objects.GetCanonicalWorldPose(*object);Need(pose&&SamePose(*pose,proof.expectedPose),"Actual replay transform differs from committed pose.");}
			if(receipt.retiredObjectId!=EMPTY_UUID)Need(!objects.getObject(receipt.retiredObjectId),"Replacement old owner became live again.");
			for(const auto& command:receipt.animation.commands){const auto r=animation.ReadCommandReceipt(command.producerId,command.producerSequence,command.correlationId);if(r.status==Animation::AnimationStatus::Queued||r.status==Animation::AnimationStatus::NotReady){output=std::move(result);reason.clear();return true;}Need(r.status==Animation::AnimationStatus::Ok,"Replay animation command failed.");}
			const auto handle=animation.ResolveAnimatorForObject(receipt.animatorObjectId);Need(animation.IsAnimatorInstanceAlive(handle),"Replay animator retired.");const auto playback=animation.LoadAnimatorPlaybackState(handle);const auto snapshot=animation.LoadAnimatorSnapshot(handle);
			if(playback.resolvedTick!=request.simulationTick||!snapshot||!snapshot->pose||!snapshot->pose->IsSealed()){output=std::move(result);reason.clear();return true;}
			Need(snapshot->pose->LocalTransforms().size()==2u,"Replay imported skeleton is not the frozen two-joint source.");Need(playback.runState!=Animation::AnimatorPlaybackRunState::Playing,"Replay animator unexpectedly resumed time.");result.poseGeneration=snapshot->pose->Generation().poseGeneration;Need(result.poseGeneration!=0,"Replay pose lacks actual sealed generation.");result.resolvedTick=playback.resolvedTick;result.ready=true;result.detail="Actual transaction and sealed imported animator phase observed; native geometry/readback proof remains required.";output=std::move(result);reason.clear();return true;
		}catch(const std::exception& e){Failure(reason,e.what());return false;}catch(...){Failure(reason,"Replay pose observation failed.");return false;}
	}
}
