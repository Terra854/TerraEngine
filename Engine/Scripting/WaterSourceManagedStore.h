// Copied ingress and a bounded producer-owned receipt store. Workers never
// access ObjectManager; only DispatchProtected prepares actual scene writes.
#pragma once
#include "Scripting/WaterSourceManagedRequests.h"
#include "Scene/SceneMutationQueue.h"
#include <array>
#include <mutex>
#include <string_view>
namespace TerraEngine::Water::ManagedSource
{
	inline constexpr std::size_t kSourceRequestCapacity=256,kSourceRequestByteLimit=65536;
	struct DecodedRequest {std::uint32_t entity=0;std::uint64_t authoringLease=0,snapshotFrameId=0;Request request;};
	struct SourceAuthoringSnapshot {std::uint32_t entity=0;std::uint64_t authoringLease=0,snapshotFrameId=0;bool activeInHierarchy=false;Snapshot baseline;};
	struct SourceAuthoringPublication {std::uint64_t sceneGeneration=0,playSessionGeneration=0,frameId=0;std::vector<SourceAuthoringSnapshot> sources;};
	TERRAENGINE_API bool DecodeRequest(std::string_view,DecodedRequest&,std::string& reason);
	nlohmann::json EncodeSnapshot(const SourceAuthoringSnapshot&);
	struct StoredReceipt {
		std::uint64_t requestId=0;Status status=Status::Unavailable;std::size_t appliedWrites=0;
		std::array<char,256> detail{};
	};
	nlohmann::json EncodeReceipt(const StoredReceipt&);
	class TERRAENGINE_API Store
	{
	public:
		Store()=default;Store(const Store&)=delete;Store& operator=(const Store&)=delete;
		// Entire decode, row allocation and receipt reservation precede admission.
		std::optional<StoredReceipt> Submit(std::string_view,std::string& reason);
		std::optional<StoredReceipt> Read(std::uint64_t) const;
		// A worker only retains a const alias to this protected-published copy.
		std::shared_ptr<const SourceAuthoringSnapshot> ReadSnapshot(std::uint32_t entity) const;
		bool CaptureSnapshotsProtected(ObjectManager&,std::uint64_t playSession,std::uint64_t frameId,std::string& reason);
		bool PublishSnapshotsProtected(SourceAuthoringPublication,std::string& reason);
		void InvalidateSnapshotsProtected() noexcept;

		// Called before existing protected flush under stable scene/Play authority.
		// No new phase/flush is introduced, and receiver completion uses its result.
		void DispatchProtected(ObjectManager&,Scene::SceneMutationQueue&,std::uint64_t currentPlaySession);
	private:
		struct Slot;
		mutable std::mutex mutex;
		std::array<std::shared_ptr<Slot>,kSourceRequestCapacity> rows{};
		std::shared_ptr<const SourceAuthoringPublication> publication;
		bool MatchesPublicationLocked(const DecodedRequest&) const noexcept;
	};
}
