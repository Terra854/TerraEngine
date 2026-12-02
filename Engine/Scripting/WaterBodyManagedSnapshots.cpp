// Body settings readers retain immutable copies, never live component pointers.
#include "WaterBodyManagedStore.h"
#include "Core/Object/ObjectManager.h"
#include <algorithm>
#include <atomic>
namespace TerraEngine::Water::ManagedBody
{
	namespace {
		std::atomic<std::uint64_t> nextBodyLease{1};
		std::uint64_t Lease() noexcept {auto id=nextBodyLease.load();while(id!=UINT64_MAX){if(nextBodyLease.compare_exchange_weak(id,id+1))return id;}return 0;}
		bool Identity(const AuthoringSnapshot& a,const AuthoringSnapshot& b) noexcept {return a.entity==b.entity&&a.objectId==b.objectId&&a.sceneGeneration==b.sceneGeneration&&a.objectGeneration==b.objectGeneration&&a.componentGeneration==b.componentGeneration&&a.transformRevision==b.transformRevision&&a.playSessionGeneration==b.playSessionGeneration;}
	}
	bool BodyStore::CaptureProtected(ObjectManager& objects,std::uint64_t authority,std::uint64_t frame,std::string& reason)
	{
		if(!authority||!frame){reason="Unavailable body authority/frame.";return false;}
		std::shared_ptr<const BodyPublication> old;{std::scoped_lock lock(mutex);if(activeAuthority!=authority)return false;old=publication;}
		const auto count=objects.getRegistry().view<WaterBodyComponent>().size();if(count>kBodyRequestCapacity){reason="Body authoring snapshot capacity exceeded.";return false;}
		if(!count){std::scoped_lock lock(mutex);if(activeAuthority!=authority)return false;publication.reset();reason.clear();return true;}
		auto candidate=std::make_shared<BodyPublication>();candidate->scene=objects.GetSceneGeneration();candidate->play=authority;candidate->frame=frame;candidate->bodies.reserve(count);bool valid=true;
		objects.forEachObjectWithComponentsIncludingInactive<WaterBodyComponent>([&](const Object& object,WaterBodyComponent& body){
			if(!valid)return;const auto pose=objects.GetCanonicalWorldPose(object);const auto transformRevision=objects.GetObjectTransformRevision(object);if(!pose||!transformRevision){valid=false;reason="Body canonical pose is unavailable.";return;}
			const auto id=objects.getUUID(object);const auto previous=old?std::find_if(old->bodies.begin(),old->bodies.end(),[&](const auto& row){return row->objectId==id;}):std::vector<std::shared_ptr<const AuthoringSnapshot>>::const_iterator{};
			const auto objectGeneration=objects.getObjectLifetimeGeneration(object),componentGeneration=objects.getObjectComponentGeneration(object);const bool inherited=objects.isObjectActiveInHierarchy(object);
			{auto lock=body.acquireReadLock();if(old&&previous!=old->bodies.end()){const auto& row=**previous;if(row.entity==object.entityValue&&row.sceneGeneration==candidate->scene&&row.playSessionGeneration==authority&&row.objectGeneration==objectGeneration&&row.componentGeneration==componentGeneration&&row.transformRevision==transformRevision&&row.activeInHierarchy==inherited&&WaterBodyComponent::MatchesAuthoredValues(row.authored,body)){candidate->bodies.push_back(*previous);return;}}}
			auto row=std::make_shared<AuthoringSnapshot>();row->entity=object.entityValue;row->objectId=id;row->sceneGeneration=candidate->scene;row->objectGeneration=objectGeneration;row->componentGeneration=componentGeneration;row->transformRevision=transformRevision;row->playSessionGeneration=authority;row->activeInHierarchy=inherited;row->snapshotFrameId=frame;
			{auto lock=body.acquireReadLock();row->authored=body;}if(!WaterBodyComponent::ValidateCompleteAuthored(row->authored,reason)){valid=false;return;}
			row->authoringLease=Lease();if(!row->authoringLease){valid=false;reason="Body authoring lease exhausted.";return;}candidate->bodies.push_back(std::move(row));
		});
		if(!valid)return false;std::sort(candidate->bodies.begin(),candidate->bodies.end(),[](const auto& a,const auto& b){return a->objectId<b->objectId;});
		std::scoped_lock lock(mutex);if(activeAuthority!=authority||(publication&&publication->scene==candidate->scene&&publication->play==authority&&publication->frame>frame)){reason="Stale body publication context.";return false;}if(candidate->bodies.empty())publication.reset();else publication=std::move(candidate);reason.clear();return true;
	}
	std::shared_ptr<const AuthoringSnapshot> BodyStore::ReadSnapshot(std::uint32_t entity) const {std::scoped_lock lock(mutex);if(publication)for(const auto& row:publication->bodies)if(row->entity==entity)return row;return {};}
	std::shared_ptr<const AuthoringSnapshot> BodyStore::ReadSnapshot(UUID id) const {std::scoped_lock lock(mutex);if(publication)for(const auto& row:publication->bodies)if(row->objectId==id)return row;return {};}
	bool BodyStore::MatchesLocked(const AuthoringSnapshot& input) const noexcept {
		if(!activeAuthority||!publication||input.playSessionGeneration!=activeAuthority||!input.authoringLease||!input.snapshotFrameId||input.snapshotFrameId>publication->frame)return false;
		for(const auto& row:publication->bodies)if(row->authoringLease==input.authoringLease&&Identity(input,*row)&&input.activeInHierarchy==row->activeInHierarchy&&input.snapshotFrameId==row->snapshotFrameId&&WaterBodyComponent::MatchesAuthoredValues(input.authored,row->authored))return true;return false;
	}
	std::shared_ptr<const AuthoringSnapshot> BodyStore::CurrentProtected(ObjectManager& objects,UUID id,std::uint64_t authority) const {
		const auto row=ReadSnapshot(id);if(!row||row->playSessionGeneration!=authority||row->sceneGeneration!=objects.GetSceneGeneration())return {};
		const auto object=objects.getObject(id);if(!object||object->entityValue!=row->entity||objects.getObjectLifetimeGeneration(*object)!=row->objectGeneration||objects.getObjectComponentGeneration(*object)!=row->componentGeneration||objects.isObjectActiveInHierarchy(*object)!=row->activeInHierarchy)return {};
		const auto pose=objects.GetCanonicalWorldPose(*object);if(!pose||objects.GetObjectTransformRevision(*object)!=row->transformRevision)return {};const auto* body=objects.GetComponent<WaterBodyComponent>(*object);if(!body)return {};auto lock=body->acquireReadLock();return WaterBodyComponent::MatchesAuthoredValues(*body,row->authored)?row:nullptr;
	}
}
