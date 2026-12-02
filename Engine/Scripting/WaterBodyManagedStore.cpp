#include "WaterBodyManagedStore.h"
#include "Core/Object/ObjectManager.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
namespace TerraEngine::Water::ManagedBody
{
	namespace {
		std::atomic<std::uint64_t> nextProcessRequest{1};
		std::uint64_t AllocateId() noexcept {auto next=nextProcessRequest.load();while(next!=UINT64_MAX){if(nextProcessRequest.compare_exchange_weak(next,next+1))return next;}return 0;}
		void Detail(BodyReceipt& receipt,std::string_view text) noexcept {
			auto n=std::min(text.size(),receipt.detail.size()-1);if(n<text.size())while(n&&(static_cast<unsigned char>(text[n])&0xc0)==0x80)--n;
			std::memcpy(receipt.detail.data(),text.data(),n);receipt.detail[n]=0;
		}
	}
	struct BodyStore::Slot final:Scene::ManagedTransactionResultReceiver
	{
		enum class Stage {Queued,Preparing,InFlight,Terminal};
		mutable std::mutex mutex;
		EditRequest input;BodyReceipt receipt;Stage stage=Stage::Queued;
		std::array<char,80> transactionId{};
		void Finish(NativeWaterBodyRequestStatus status,std::string_view detail,std::size_t writes=0) noexcept {
			std::scoped_lock lock(mutex);if(stage==Stage::Terminal)return;receipt.status=status;receipt.appliedWrites=writes;Detail(receipt,detail);stage=Stage::Terminal;
		}
		void Observe(const Scene::TransactionResult& actual) noexcept override {
			std::scoped_lock lock(mutex);if(stage!=Stage::InFlight||actual.transactionId!=transactionId.data()||actual.status==Scene::TransactionStatus::Pending)return;
			using T=Scene::TransactionStatus;receipt.status=actual.status==T::Committed?NativeWaterBodyRequestStatus::Committed:actual.status==T::Canceled?NativeWaterBodyRequestStatus::Cancelled:actual.status==T::Expired?NativeWaterBodyRequestStatus::Expired:actual.status==T::Rejected||actual.status==T::Conflicted?NativeWaterBodyRequestStatus::Rejected:NativeWaterBodyRequestStatus::Unavailable;
			receipt.appliedWrites=actual.appliedWriteCount;Detail(receipt,actual.message);stage=Stage::Terminal;
		}
		void Cancel(std::string_view id) noexcept override {
			if(id==transactionId.data())Finish(NativeWaterBodyRequestStatus::Cancelled,"Body authoring transaction cancelled by protected scene queue Clear.");
		}
		void Abandon(std::string_view id) noexcept override {
			if(id==transactionId.data())Finish(NativeWaterBodyRequestStatus::Unavailable,"Scene restoration invariant failed; no ordinary body authoring outcome is available.");
		}
	};
	std::optional<BodyReceipt> BodyStore::Submit(std::string_view bytes,std::string& reason)
	{
		EditRequest input;if(!DecodeEdit(bytes,input,reason))return {};
		// This is the only persistent allocation. Nothing is queued if it fails.
		auto row=std::make_shared<Slot>();row->input=std::move(input);
		std::scoped_lock lock(mutex);if(!activeAuthority||!MatchesLocked(row->input.expected)){reason="Body snapshot lease is stale or unavailable.";return {};}std::size_t slot=rows.size();std::uint64_t oldest=UINT64_MAX;
		for(std::size_t i=0;i<rows.size();++i){if(!rows[i]){slot=i;break;}std::scoped_lock rowLock(rows[i]->mutex);if(rows[i]->stage==Slot::Stage::Terminal&&rows[i]->receipt.requestId<oldest){oldest=rows[i]->receipt.requestId;slot=i;}}
		if(slot==rows.size()){reason="Body authoring request capacity exhausted; no request was admitted.";return {};}
		const auto id=AllocateId();if(!id){reason="Process body request identity exhausted.";return {};}
		row->receipt.requestId=id;row->receipt.status=NativeWaterBodyRequestStatus::Pending;Detail(row->receipt,"Copied request queued for protected body authoring preparation.");rows[slot]=row;reason.clear();return row->receipt;
	}
	std::optional<BodyReceipt> BodyStore::Read(std::uint64_t id) const
	{
		std::scoped_lock lock(mutex);for(const auto& row:rows)if(row&&row->receipt.requestId==id){std::scoped_lock rowLock(row->mutex);return row->receipt;}return {};
	}
	void BodyStore::InvalidateProtected() noexcept
	{
		std::scoped_lock lock(mutex);
		publication.reset();
		for (const auto& row : rows)
		{
			if (!row) continue;
			std::scoped_lock rowLock(row->mutex);
			if (row->stage != Slot::Stage::Queued) continue;
			row->receipt.status = NativeWaterBodyRequestStatus::Cancelled;
			Detail(row->receipt, "WaterBody authoring authority retired before dispatch.");
			row->stage = Slot::Stage::Terminal;
		}
	}

	void BodyStore::ActivateProtected(std::uint64_t authority) noexcept {InvalidateProtected();std::scoped_lock lock(mutex);activeAuthority=authority;}
	void BodyStore::DispatchProtected(ObjectManager& objects,Scene::SceneMutationQueue& queue,std::uint64_t authority)
	{
		std::array<std::shared_ptr<Slot>,kBodyRequestCapacity> pending{};std::size_t count=0;
		{std::scoped_lock lock(mutex);for(const auto& row:rows)if(row){std::scoped_lock rowLock(row->mutex);if(row->stage==Slot::Stage::Queued){row->stage=Slot::Stage::Preparing;pending[count++]=row;}}}
		std::sort(pending.begin(),pending.begin()+count,[](const auto& a,const auto& b){return a->receipt.requestId<b->receipt.requestId;});
		for(std::size_t i=0;i<count;++i){auto& row=pending[i];try {
			{std::scoped_lock lock(mutex);if(!activeAuthority||!MatchesLocked(row->input.expected)){row->Finish(NativeWaterBodyRequestStatus::Rejected,"Body authoring lease retired or changed.");continue;}}
			const auto live=CurrentProtected(objects,row->input.expected.objectId,authority);if(!live){row->Finish(NativeWaterBodyRequestStatus::Rejected,"Body scene, object, attachment, pose, Play or values changed.");continue;}
			auto current=*live;Scene::TransactionalMutationBuilder capture("body-observation",Scene::TransactionOrigin::ManagedCallback);capture.ObserveScene(objects).ObserveObject(objects,current.objectId);current.observations=capture.Build().readSet;
			std::string reason;auto transaction=PrepareEdit(row->input,current,row->receipt.requestId,reason);if(!transaction){row->Finish(NativeWaterBodyRequestStatus::Rejected,reason);continue;}
			if(transaction->id.size()>=row->transactionId.size()){row->Finish(NativeWaterBodyRequestStatus::Unavailable,"Body transaction identity exceeds bound.");continue;}
			{std::scoped_lock lock(row->mutex);std::memcpy(row->transactionId.data(),transaction->id.data(),transaction->id.size());row->transactionId[transaction->id.size()]=0;row->stage=Slot::Stage::InFlight;}
			if(!queue.EnqueueManagedTransaction(std::move(*transaction),row))row->Finish(NativeWaterBodyRequestStatus::Rejected,"Body managed queue receiver admission rejected.");
		}catch(const std::exception& error){row->Finish(NativeWaterBodyRequestStatus::Rejected,error.what());}catch(...){row->Finish(NativeWaterBodyRequestStatus::Unavailable,"Body preparation failed before scene admission.");}}
	}
	nlohmann::json EncodeBodyReceipt(const BodyReceipt& receipt)
	{
		const char* state="Unavailable";switch(receipt.status){case NativeWaterBodyRequestStatus::Pending:state="Pending";break;case NativeWaterBodyRequestStatus::Committed:state="Committed";break;case NativeWaterBodyRequestStatus::Rejected:state="Rejected";break;case NativeWaterBodyRequestStatus::Cancelled:state="Cancelled";break;case NativeWaterBodyRequestStatus::Expired:state="Expired";break;default:break;}
		return {{"schemaVersion",1},{"requestId",std::to_string(receipt.requestId)},{"status",state},{"detail",receipt.detail.data()},{"appliedWrites",receipt.appliedWrites}};
	}
}
