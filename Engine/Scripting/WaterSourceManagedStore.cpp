#include "WaterSourceManagedStore.h"
#include "Core/Object/ObjectManager.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
namespace TerraEngine::Water::ManagedSource
{
	namespace {
		std::atomic<std::uint64_t> nextProcessRequest{1};
		std::uint64_t AllocateId() noexcept {auto next=nextProcessRequest.load();while(next!=UINT64_MAX){if(nextProcessRequest.compare_exchange_weak(next,next+1))return next;}return 0;}
		void Detail(StoredReceipt& receipt,std::string_view text) noexcept {
			auto n=std::min(text.size(),receipt.detail.size()-1);if(n<text.size())while(n&&(static_cast<unsigned char>(text[n])&0xc0)==0x80)--n;
			std::memcpy(receipt.detail.data(),text.data(),n);receipt.detail[n]=0;
		}
	}
	struct Store::Slot final:Scene::ManagedTransactionResultReceiver
	{
		enum class Stage {Queued,Preparing,InFlight,Terminal};
		mutable std::mutex mutex;
		DecodedRequest input;StoredReceipt receipt;Stage stage=Stage::Queued;
		std::array<char,80> transactionId{};
		void Finish(Status status,std::string_view detail,std::size_t writes=0) noexcept {
			std::scoped_lock lock(mutex);if(stage==Stage::Terminal)return;receipt.status=status;receipt.appliedWrites=writes;Detail(receipt,detail);stage=Stage::Terminal;
		}
		void Observe(const Scene::TransactionResult& actual) noexcept override {
			std::scoped_lock lock(mutex);if(stage!=Stage::InFlight||actual.transactionId!=transactionId.data()||actual.status==Scene::TransactionStatus::Pending)return;
			using T=Scene::TransactionStatus;receipt.status=actual.status==T::Committed?Status::Committed:actual.status==T::Canceled?Status::Cancelled:actual.status==T::Expired?Status::Expired:actual.status==T::Rejected||actual.status==T::Conflicted?Status::Rejected:Status::Unavailable;
			receipt.appliedWrites=actual.appliedWriteCount;Detail(receipt,actual.message);stage=Stage::Terminal;
		}
		void Cancel(std::string_view id) noexcept override {
			if(id==transactionId.data())Finish(Status::Cancelled,"Source authoring transaction cancelled by protected scene queue Clear.");
		}
		void Abandon(std::string_view id) noexcept override {
			if(id==transactionId.data())Finish(Status::Unavailable,"Scene restoration invariant failed; no ordinary source authoring outcome is available.");
		}
	};
	std::optional<StoredReceipt> Store::Submit(std::string_view bytes,std::string& reason)
	{
		DecodedRequest input;if(!DecodeRequest(bytes,input,reason))return {};
		// This is the only persistent allocation. Nothing is queued if it fails.
		auto row=std::make_shared<Slot>();row->input=std::move(input);
		std::scoped_lock lock(mutex);if(!MatchesPublicationLocked(row->input)){reason="Source snapshot lease is stale or unavailable.";return {};}std::size_t slot=rows.size();std::uint64_t oldest=UINT64_MAX;
		for(std::size_t i=0;i<rows.size();++i){if(!rows[i]){slot=i;break;}std::scoped_lock rowLock(rows[i]->mutex);if(rows[i]->stage==Slot::Stage::Terminal&&rows[i]->receipt.requestId<oldest){oldest=rows[i]->receipt.requestId;slot=i;}}
		if(slot==rows.size()){reason="Source authoring request capacity exhausted; no request was admitted.";return {};}
		const auto id=AllocateId();if(!id){reason="Process source request identity exhausted.";return {};}
		row->input.request.requestId=id;row->receipt.requestId=id;row->receipt.status=Status::Pending;Detail(row->receipt,"Copied request queued for protected source authoring preparation.");rows[slot]=row;reason.clear();return row->receipt;
	}
	std::optional<StoredReceipt> Store::Read(std::uint64_t id) const
	{
		std::scoped_lock lock(mutex);for(const auto& row:rows)if(row&&row->input.request.requestId==id){std::scoped_lock rowLock(row->mutex);return row->receipt;}return {};
	}
	void Store::InvalidateSnapshotsProtected() noexcept
	{
		std::scoped_lock lock(mutex);
		publication.reset();
		for (const auto& row : rows)
		{
			if (!row) continue;
			std::scoped_lock rowLock(row->mutex);
			if (row->stage != Slot::Stage::Queued) continue;
			row->receipt.status = Status::Cancelled;
			Detail(row->receipt, "WaterSource authoring authority retired before dispatch.");
			row->stage = Slot::Stage::Terminal;
		}
	}

	void Store::DispatchProtected(ObjectManager& objects,Scene::SceneMutationQueue& queue,std::uint64_t play)
	{
		// Fixed local owners avoid allocating after the first irreversible queue
		// admission. Lock order is store->slot; queue callbacks use slot only.
		std::array<std::shared_ptr<Slot>,kSourceRequestCapacity> pending{};std::size_t count=0;
		{std::scoped_lock lock(mutex);for(const auto& row:rows)if(row){std::scoped_lock rowLock(row->mutex);if(row->stage==Slot::Stage::Queued){row->stage=Slot::Stage::Preparing;pending[count++]=row;}}}
		// Slot reuse must not reorder older queued authored requests.
		std::sort(pending.begin(),pending.begin()+count,[](const auto& a,const auto& b){return a->input.request.requestId<b->input.request.requestId;});
		for(std::size_t i=0;i<count;++i){auto& row=pending[i];try {
			{std::scoped_lock lock(mutex);if(!MatchesPublicationLocked(row->input)){row->Finish(Status::Rejected,"Source authoring snapshot lease changed or was revoked.");continue;}}
			auto request=row->input.request;const auto& expected=request.baseline;
			const auto object=objects.getObject(expected.objectId);
			if(expected.playSessionGeneration!=play||expected.sceneGeneration!=objects.GetSceneGeneration()||!object||object->entityValue!=row->input.entity||objects.getObjectLifetimeGeneration(*object)!=expected.objectGeneration||objects.getObjectComponentGeneration(*object)!=expected.componentGeneration){row->Finish(Status::Rejected,"Stale source scene, Play, object or component lifetime.");continue;}
			auto* source=objects.GetComponent<WaterSourceComponent>(*object);if(!source){row->Finish(Status::Rejected,"WaterSource component unavailable.");continue;}
			{auto lock=source->acquireReadLock();if(!WaterSourceComponent::MatchesAuthoredValues(*source,expected.authored)){row->Finish(Status::Rejected,"Source authored values changed after the copied baseline.");continue;}}
			{std::scoped_lock lock(ComponentAccessRegistryMutex());const auto found=ComponentAccessRegistry().find(std::string(WaterSourceComponent::kComponentName));if(found==ComponentAccessRegistry().end()||!found->second.matchesPrepared){row->Finish(Status::Unavailable,"Source exact authored precondition is not registered.");continue;}}
			// Capture fresh queue read observations only after matching all caller
			// lifetime and authored bytes. Never silently replace its expected value.
			Scene::TransactionalMutationBuilder capture("source-observation",Scene::TransactionOrigin::ManagedCallback);capture.ObserveScene(objects).ObserveObject(objects,expected.objectId);request.baseline.observations=capture.Build().readSet;
			std::string reason;auto prepared=Prepare(request,play,reason);if(!prepared){row->Finish(Status::Rejected,reason);continue;}
			if(prepared->transaction.id.size()>=row->transactionId.size()){row->Finish(Status::Unavailable,"Source transaction identity exceeds bound.");continue;}
			{std::scoped_lock lock(row->mutex);std::memcpy(row->transactionId.data(),prepared->transaction.id.data(),prepared->transaction.id.size());row->transactionId[prepared->transaction.id.size()]=0;row->stage=Slot::Stage::InFlight;}
			// Same protected boundary must flush before any scene/Play swap. No
			// store/slot lock is held while acquiring the scene queue mutex.
			if(!queue.EnqueueManagedTransaction(std::move(prepared->transaction),row))row->Finish(Status::Rejected,"Scene managed receiver capacity/admission rejected.");
		}catch(const std::exception& error){row->Finish(Status::Rejected,error.what());}}
	}
}
