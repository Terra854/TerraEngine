#include "WaterBodyManagedRuntime.h"
#include "Core/Object/ObjectManager.h"
#include "ThreadPool/ThreadPool.h"
#include <algorithm>
#include <atomic>
#include <cstring>
namespace TerraEngine::Water::ManagedBody
{
	namespace {
		constexpr std::size_t capacity=64;
		std::atomic<std::uint64_t> nextId{1};
		std::uint64_t Id() noexcept {auto n=nextId.load();while(n!=UINT64_MAX)if(nextId.compare_exchange_weak(n,n+1))return n;return 0;}
		UUID ObjectId(const NativeWaterBodyIdentity& body) noexcept {UUID id{};std::memcpy(id.data(),&body.objectIdFirst,8);std::memcpy(id.data()+8,&body.objectIdSecond,8);return id;}
		bool SameStamp(const NativeWaterPublicationStamp& expected,const WaterSurfaceState& current) noexcept {return expected.sceneGeneration==current.sceneGeneration&&expected.publicationRevision==current.publicationRevision&&expected.epoch==current.time.epoch&&expected.tick==current.time.tick&&expected.seconds==current.time.seconds;}
		bool Fits(const WaterPoolPreparedResources& r,const WaterPreparedBody& b,const WaterBodyComponent& a) noexcept {return r.identity==b.identity&&r.componentGeneration==b.componentGeneration&&r.transformRevision==b.transformRevision&&r.grid&&r.grid->boundary==b.boundary&&r.controls&&r.controls->simulationEnabled==a.localDisturbancesEnabled&&r.controls->applySurfaceDisplacement==a.localDisplacementEnabled&&r.controls->meshSettings.maximumTriangles==a.quality.localDisturbanceTriangleBudget;}
	}
	struct RuntimeStore::State {
		struct Row {NativeWaterImpulseRequest packet;NativeWaterImpulseReceipt receipt;bool terminal=false;std::uint64_t generation=0;std::optional<WaterRuntimeImpulseRequest> prepared;};
		mutable std::mutex mutex;std::uint64_t authority=0;bool available=false;
		UUID producer{};std::array<std::shared_ptr<Row>,capacity> rows{};
		std::unique_ptr<WaterPoolResourcePreparation> prewarm;
		struct Cached {std::uint64_t epoch=0;std::shared_ptr<const WaterPoolPreparedResources> resources;};
		std::array<Cached,4> cache{};std::size_t cacheCursor=0;
		std::vector<WaterPoolResourceKey> scheduled;
	};
	RuntimeStore::RuntimeStore():state(std::make_unique<State>()){}RuntimeStore::~RuntimeStore()=default;
	void RuntimeStore::SetAuthorityProtected(std::uint64_t authority) noexcept {
		RevokeProtected();std::scoped_lock lock(state->mutex);state->authority=authority;
		// Reserved native producer domain plus monotonically changing authority.
		state->producer={0x77,0x61,0x74,0x65,0x72,0x69,0x6d,0x70};std::memcpy(state->producer.data()+8,&authority,8);
	}
	void RuntimeStore::RevokeProtected() noexcept {
		std::scoped_lock lock(state->mutex);state->available=false;
		for(const auto& row:state->rows)if(row&&!row->terminal){row->receipt.status=NativeWaterImpulseStatus::Cancelled;row->receipt.reason=static_cast<std::uint32_t>(ImpulseReason::StaleEpoch);row->terminal=true;row->prepared.reset();row->generation=0;}
		for(auto& entry:state->cache)entry={};state->scheduled.clear();
		// RetainOnly only revokes interest; actual outstanding executor storage
		// remains held until its future settles, including at lifecycle reset.
		if(state->prewarm)try{state->prewarm->RetainOnly({});}catch(...){}
	}
	NativeWaterImpulseReceipt RuntimeStore::Submit(const NativeWaterImpulseRequest& packet,BodyStore& bodies,std::shared_ptr<const WaterSurfaceState> current) {
		NativeWaterImpulseReceipt output;output.body=packet.body;output.targetTick=packet.targetTick;const auto shape=ValidateImpulseShape(packet);if(shape!=ImpulseReason::None){output.status=NativeWaterImpulseStatus::Rejected;output.reason=static_cast<std::uint32_t>(shape);return output;}
		const auto author=bodies.ReadSnapshot(ObjectId(packet.body));if(!author||author->authoringLease!=packet.authoringLease||author->playSessionGeneration!=packet.playSessionGeneration){output.status=NativeWaterImpulseStatus::Stale;output.reason=static_cast<std::uint32_t>(ImpulseReason::StaleBody);return output;}
		if(!current){output.reason=static_cast<std::uint32_t>(ImpulseReason::Unavailable);return output;}if(!SameStamp(packet.expected,*current)){output.status=NativeWaterImpulseStatus::Stale;output.reason=static_cast<std::uint32_t>(packet.expected.epoch!=current->time.epoch?ImpulseReason::StaleEpoch:ImpulseReason::StalePublication);return output;}
		auto row=std::make_shared<State::Row>();row->packet=packet;
		std::scoped_lock lock(state->mutex);if(!state->authority||state->authority!=packet.playSessionGeneration||!state->available){output.reason=static_cast<std::uint32_t>(ImpulseReason::Unavailable);return output;}
		std::size_t slot=capacity;std::uint64_t oldest=UINT64_MAX;for(std::size_t i=0;i<capacity;++i){if(!state->rows[i]){slot=i;break;}if(state->rows[i]->terminal&&state->rows[i]->receipt.requestId<oldest){oldest=state->rows[i]->receipt.requestId;slot=i;}}
		if(slot==capacity){output.status=NativeWaterImpulseStatus::Rejected;output.reason=static_cast<std::uint32_t>(ImpulseReason::ResourcePreparationFailed);return output;}const auto id=Id();if(!id)return output;
		output.requestId=id;output.status=NativeWaterImpulseStatus::Pending;row->receipt=output;state->rows[slot]=std::move(row);return output;
	}
	std::optional<NativeWaterImpulseReceipt> RuntimeStore::Read(std::uint64_t id) const {std::scoped_lock lock(state->mutex);for(const auto& row:state->rows)if(row&&row->receipt.requestId==id)return row->receipt;return {};}
	std::vector<WaterRuntimeImpulseRequest> RuntimeStore::CollectProtected(BodyStore& bodies,ObjectManager& objects,std::shared_ptr<const WaterSurfaceState> base,std::span<const std::shared_ptr<const WaterPoolPreparedResources>> sharedReady,std::uint64_t generation) {
		std::scoped_lock lock(state->mutex);state->available=state->authority&&bool(base)&&generation!=0;std::vector<WaterRuntimeImpulseRequest> output;if(!state->available)return output;
		std::array<std::shared_ptr<State::Row>,capacity> pending{};std::size_t count=0;for(const auto& row:state->rows)if(row&&!row->terminal&&!row->generation)pending[count++]=row;
		if(state->prewarm){state->prewarm->Poll();for(auto it=state->scheduled.begin();it!=state->scheduled.end();){
			const auto live=std::find_if(base->bodies.begin(),base->bodies.end(),[&](const auto& body){return body&&body->identity==it->body.identity&&body->componentGeneration==it->body.componentGeneration&&body->transformRevision==it->body.transformRevision&&body->boundary==it->body.boundary;});
			const auto observation=state->prewarm->Read(*it);if(it->epoch!=base->time.epoch||live==base->bodies.end()){it=state->scheduled.erase(it);continue;}
			if(observation.status==WaterPoolPreparationStatus::Ready){auto resources=state->prewarm->TakeReady(*it).resources;if(resources)state->cache[state->cacheCursor++%state->cache.size()]={base->time.epoch,std::move(resources)};it=state->scheduled.erase(it);continue;}
			if(observation.status==WaterPoolPreparationStatus::Failed||observation.status==WaterPoolPreparationStatus::Missing||observation.status==WaterPoolPreparationStatus::InvalidKey){it=state->scheduled.erase(it);continue;}++it;
		}}
		if(!count){if(state->prewarm)state->prewarm->RetainOnly(state->scheduled);return output;}
		std::sort(pending.begin(),pending.begin()+count,[](const auto& a,const auto& b){return a->receipt.requestId<b->receipt.requestId;});output.reserve(count);
		const auto terminal=[&](const auto& row,NativeWaterImpulseStatus status,ImpulseReason reason){row->receipt.status=status;row->receipt.reason=static_cast<std::uint32_t>(reason);row->terminal=true;};
		for(std::size_t index=0;index<count;++index){const auto& row=pending[index];const auto author=bodies.CurrentProtected(objects,ObjectId(row->packet.body),state->authority);if(!author){terminal(row,NativeWaterImpulseStatus::Stale,ImpulseReason::StaleBody);continue;}
			const auto body=std::find_if(base->bodies.begin(),base->bodies.end(),[&](const auto& b){return b&&b->identity.objectId==author->objectId;});if(body==base->bodies.end()){terminal(row,NativeWaterImpulseStatus::Stale,ImpulseReason::StaleBody);continue;}
			std::shared_ptr<const WaterPoolPreparedResources> resources;for(const auto& r:sharedReady)if(r&&Fits(*r,**body,author->authored)){resources=r;break;}for(const auto& prior:base->disturbances)if(!resources&&prior.preparedResources&&Fits(*prior.preparedResources,**body,author->authored))resources=prior.preparedResources;
			for(const auto& cached:state->cache)if(!resources&&cached.epoch==base->time.epoch&&cached.resources&&Fits(*cached.resources,**body,author->authored))resources=cached.resources;
			// Collect a completed exact prewarm even when the one-tick request has
			// become stale, so a fresh explicit retry can use its bounded cache.
			WaterPoolResourceKey key{**body,{},base->time.epoch};key.controls.applySurfaceDisplacement=author->authored.localDisplacementEnabled;key.controls.meshSettings.maximumTriangles=author->authored.quality.localDisturbanceTriangleBudget;
			if(!resources&&state->prewarm&&state->prewarm->Read(key).status==WaterPoolPreparationStatus::Ready){resources=state->prewarm->TakeReady(key).resources;if(resources){auto slot=std::find_if(state->cache.begin(),state->cache.end(),[](const auto& item){return !item.resources;});if(slot==state->cache.end())slot=state->cache.begin();*slot={base->time.epoch,resources};}}
			ImpulseContext context;context.runtimePhysicsAdmitted=true;context.authoring=author.get();context.currentAuthoredValueMutationRevision=objects.GetComponentValueMutationRevision(WaterBodyComponent::kComponentName);context.publication.current=base;context.resources=resources;WaterRuntimeImpulseRequest prepared;
			const auto reason=PrepareImpulse(row->packet,context,row->receipt.requestId,state->producer,row->receipt.requestId,prepared);
			if(reason==ImpulseReason::PendingResources){if(!state->prewarm)state->prewarm=std::make_unique<WaterPoolResourcePreparation>(ThreadPool::instance());const auto observation=state->prewarm->Request(key);if(observation.status==WaterPoolPreparationStatus::Failed||observation.status==WaterPoolPreparationStatus::InvalidKey||observation.status==WaterPoolPreparationStatus::ExecutorUnavailable){terminal(row,NativeWaterImpulseStatus::Rejected,ImpulseReason::ResourcePreparationFailed);continue;}if(observation.status!=WaterPoolPreparationStatus::Capacity&&std::none_of(state->scheduled.begin(),state->scheduled.end(),[&](const auto& item){return item.epoch==key.epoch&&item.body.identity==key.body.identity&&item.body.componentGeneration==key.body.componentGeneration&&item.body.transformRevision==key.body.transformRevision&&item.body.boundary==key.body.boundary&&item.controls==key.controls;}))state->scheduled.push_back(std::move(key));row->receipt.status=NativeWaterImpulseStatus::PendingResources;row->receipt.reason=static_cast<std::uint32_t>(reason);continue;}
			if(reason!=ImpulseReason::None){terminal(row,reason==ImpulseReason::Dry?NativeWaterImpulseStatus::Dry:reason==ImpulseReason::StaleBody||reason==ImpulseReason::StaleEpoch||reason==ImpulseReason::StaleScene||reason==ImpulseReason::StalePublication?NativeWaterImpulseStatus::Stale:NativeWaterImpulseStatus::Rejected,reason);continue;}
			row->prepared=prepared;row->generation=generation;row->receipt.status=NativeWaterImpulseStatus::Pending;row->receipt.reason=0;output.push_back(std::move(prepared));
		}
		if(state->prewarm)state->prewarm->RetainOnly(state->scheduled);return output;
	}
	void RuntimeStore::FailProtected(std::uint64_t generation,bool retry) noexcept {std::scoped_lock lock(state->mutex);for(const auto& row:state->rows)if(row&&!row->terminal&&row->generation==generation){row->generation=0;row->prepared.reset();row->receipt.status=retry?NativeWaterImpulseStatus::Pending:NativeWaterImpulseStatus::Stale;row->receipt.reason=static_cast<std::uint32_t>(ImpulseReason::StalePublication);row->terminal=!retry;}}
	void RuntimeStore::FinishProtected(std::uint64_t generation,const WaterRuntimeOwnerAdoption& adoption,const WaterPublication& committed) noexcept {
		std::scoped_lock lock(state->mutex);for(const auto& row:state->rows)if(row&&!row->terminal&&row->generation==generation){
			if(adoption.reason==WaterRuntimeOwnerReason::Frozen||adoption.reason==WaterRuntimeOwnerReason::PendingPhysics||(adoption.reason==WaterRuntimeOwnerReason::None&&committed.current&&committed.current->time.epoch==row->packet.expected.epoch&&committed.current->time.tick<row->packet.targetTick)){row->generation=0;row->prepared.reset();row->receipt.status=NativeWaterImpulseStatus::Pending;continue;}
			NativeWaterImpulseReceipt receipt;if(row->prepared&&ObserveRuntimeCompletion(*row->prepared,adoption,committed,receipt))row->receipt=receipt;else{row->receipt.status=NativeWaterImpulseStatus::Stale;row->receipt.reason=static_cast<std::uint32_t>(ImpulseReason::StalePublication);}row->terminal=true;row->generation=0;row->prepared.reset();
		}
	}
}
