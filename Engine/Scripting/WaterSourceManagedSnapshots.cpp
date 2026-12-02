// Separate immutable authoring publication. This does not touch the source
// physics/provider capture, timeline, emitted segments or Water epoch.
#include "WaterSourceManagedStore.h"
#include "Core/Object/ObjectManager.h"
#include <algorithm>
#include <atomic>
#include <nlohmann/json.hpp>
namespace TerraEngine::Water::ManagedSource
{
	namespace {
		std::atomic<std::uint64_t> nextLease{1};
		std::uint64_t Lease() noexcept {auto next=nextLease.load();while(next!=UINT64_MAX){if(nextLease.compare_exchange_weak(next,next+1))return next;}return 0;}
		bool Same(const SourceAuthoringSnapshot& a,const SourceAuthoringSnapshot& b) noexcept {
			const auto& x=a.baseline;const auto& y=b.baseline;return a.entity==b.entity&&x.objectId==y.objectId&&x.sceneGeneration==y.sceneGeneration&&x.objectGeneration==y.objectGeneration&&x.componentGeneration==y.componentGeneration&&x.playSessionGeneration==y.playSessionGeneration&&WaterSourceComponent::MatchesAuthoredValues(x.authored,y.authored);
		}
	}
	nlohmann::json EncodeSnapshot(const SourceAuthoringSnapshot& row)
	{
		const auto& b=row.baseline;
		return {{"entity",row.entity},{"objectId",ToHexString(b.objectId)},{"sceneGeneration",std::to_string(b.sceneGeneration)},{"objectGeneration",std::to_string(b.objectGeneration)},{"componentGeneration",std::to_string(b.componentGeneration)},{"playSessionGeneration",std::to_string(b.playSessionGeneration)},{"authoringLease",std::to_string(row.authoringLease)},{"snapshotFrameId",std::to_string(row.snapshotFrameId)},{"activeInHierarchy",row.activeInHierarchy},{"authored",WaterSourceComponent::SerializeAuthored(b.authored)}};
	}
	nlohmann::json EncodeReceipt(const StoredReceipt& receipt)
	{
		const char* state="Unavailable";switch(receipt.status){case Status::Pending:state="Pending";break;case Status::Committed:state="Committed";break;case Status::Rejected:state="Rejected";break;case Status::Cancelled:state="Cancelled";break;case Status::Expired:state="Expired";break;default:break;}
		return {{"schemaVersion",1},{"requestId",std::to_string(receipt.requestId)},{"status",state},{"detail",receipt.detail.data()},{"appliedWrites",receipt.appliedWrites}};
	}
	bool Store::PublishSnapshotsProtected(SourceAuthoringPublication candidate,std::string& reason)
	{
		if(!candidate.sceneGeneration||!candidate.frameId||candidate.sources.size()>kSourceRequestCapacity){reason="Invalid source authoring publication context/capacity.";return false;}
		for(std::size_t i=0;i<candidate.sources.size();++i){const auto& row=candidate.sources[i];const auto& b=row.baseline;
			if(row.entity==UINT32_MAX||b.objectId==EMPTY_UUID||b.sceneGeneration!=candidate.sceneGeneration||b.playSessionGeneration!=candidate.playSessionGeneration||!b.objectGeneration||!b.componentGeneration||!b.observations.objects.empty()||!b.observations.componentValues.empty()||!WaterSourceComponent::ValidateCompleteAuthored(b.authored,reason)){reason="Invalid complete copied source publication row.";return false;}
			for(std::size_t j=0;j<i;++j)if(candidate.sources[j].entity==row.entity||candidate.sources[j].baseline.objectId==b.objectId){reason="Duplicate source publication identity.";return false;}
		}
		std::sort(candidate.sources.begin(),candidate.sources.end(),[](const auto& a,const auto& b){return a.baseline.objectId<b.baseline.objectId;});
		std::scoped_lock lock(mutex);
		if(publication&&candidate.sceneGeneration==publication->sceneGeneration&&candidate.playSessionGeneration==publication->playSessionGeneration&&candidate.frameId<publication->frameId){reason="Stale source snapshot frame.";return false;}
		// Same-value/next-frame refresh keeps a source lease stable. A different
		// lifetime, authored value, scene/Play or disappearance gets a fresh lease.
		for(auto& row:candidate.sources){row.snapshotFrameId=candidate.frameId;row.authoringLease=0;if(publication)for(const auto& old:publication->sources)if(Same(row,old)){row.authoringLease=old.authoringLease;break;}if(!row.authoringLease)row.authoringLease=Lease();if(!row.authoringLease){reason="Source authoring lease exhausted.";return false;}}
		if(candidate.sources.empty())publication.reset();
		else publication=std::make_shared<const SourceAuthoringPublication>(std::move(candidate));reason.clear();return true;
	}
	bool Store::CaptureSnapshotsProtected(ObjectManager& objects,std::uint64_t play,std::uint64_t frame,std::string& reason)
	{
		SourceAuthoringPublication candidate;candidate.sceneGeneration=objects.GetSceneGeneration();candidate.playSessionGeneration=play;candidate.frameId=frame;
		const auto sourceCount=objects.getRegistry().view<WaterSourceComponent>().size();
		if(sourceCount>kSourceRequestCapacity){reason="Source authoring snapshot capacity exceeded; no truncated publication.";return false;}
		candidate.sources.reserve(sourceCount);bool overflow=false;
		// Include dormant/disabled sources so Start never silently activates a
		// component or ancestor, and Stop can be authored without a provider.
		objects.forEachObjectWithComponentsIncludingInactive<WaterSourceComponent>([&](const Object& object,WaterSourceComponent& source){
			if(candidate.sources.size()==kSourceRequestCapacity){overflow=true;return;}
			SourceAuthoringSnapshot row;row.entity=object.entityValue;row.activeInHierarchy=objects.isObjectActiveInHierarchy(object);row.baseline.objectId=objects.getUUID(object);row.baseline.sceneGeneration=candidate.sceneGeneration;row.baseline.playSessionGeneration=play;row.baseline.objectGeneration=objects.getObjectLifetimeGeneration(object);row.baseline.componentGeneration=objects.getObjectComponentGeneration(object);
			{auto lock=source.acquireReadLock();row.baseline.authored=source;}candidate.sources.push_back(std::move(row));
		});
		if(overflow){reason="Source authoring snapshot capacity exceeded; no truncated publication.";return false;}return PublishSnapshotsProtected(std::move(candidate),reason);
	}
	std::shared_ptr<const SourceAuthoringSnapshot> Store::ReadSnapshot(std::uint32_t entity) const
	{
		std::scoped_lock lock(mutex);if(publication)for(const auto& row:publication->sources)if(row.entity==entity)return {publication,&row};return {};
	}
	bool Store::MatchesPublicationLocked(const DecodedRequest& input) const noexcept
	{
		if(!publication||!input.authoringLease||!input.snapshotFrameId||input.snapshotFrameId>publication->frameId)return false;
		const auto& expected=input.request.baseline;
		for(const auto& row:publication->sources){const auto& actual=row.baseline;
			if(row.authoringLease==input.authoringLease&&row.entity==input.entity&&actual.objectId==expected.objectId&&actual.sceneGeneration==expected.sceneGeneration&&actual.objectGeneration==expected.objectGeneration&&actual.componentGeneration==expected.componentGeneration&&actual.playSessionGeneration==expected.playSessionGeneration&&WaterSourceComponent::MatchesAuthoredValues(actual.authored,expected.authored))return true;
		}return false;
	}
}
