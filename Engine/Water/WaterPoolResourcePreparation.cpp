#include "Water/WaterPoolResourcePreparation.h"
#include "ThreadPool/ThreadPool.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <limits>
#include <stdexcept>
namespace TerraEngine::Water
{
	namespace
	{
		constexpr std::size_t kGlobalWorkLimit=4;
		std::atomic<std::size_t> globalHeldWork{0};
		struct Permit
		{
			std::atomic<bool> released{false};
			void Release() noexcept { if(!released.exchange(true,std::memory_order_acq_rel)) globalHeldWork.fetch_sub(1,std::memory_order_acq_rel); }
			~Permit() { Release(); }
		};
		std::shared_ptr<Permit> AcquirePermit()
		{
			auto count=globalHeldWork.load(std::memory_order_acquire);
			while(count<kGlobalWorkLimit)
				if(globalHeldWork.compare_exchange_weak(count,count+1,std::memory_order_acq_rel))
				{
					try { return std::make_shared<Permit>(); }
					catch(...) { globalHeldWork.fetch_sub(1,std::memory_order_acq_rel);throw; }
				}
			return {};
		}
		bool Same(const WaterPoolResourceKey& a,const WaterPoolResourceKey& b)
		{
			return a.epoch==b.epoch&&a.body.identity==b.body.identity&&a.body.componentGeneration==b.body.componentGeneration
				&&a.body.transformRevision==b.body.transformRevision&&a.body.boundary==b.body.boundary&&a.body.resources==b.body.resources
				&&a.body.priority==b.body.priority&&a.body.enabled==b.body.enabled&&a.body.appearance==b.body.appearance&&a.controls==b.controls;
		}
		bool Valid(const WaterPoolResourceKey& key)
		{
			return key.epoch&&key.body.enabled&&key.body.boundary&&key.body.identity.objectId!=EMPTY_UUID&&key.body.identity.sceneGeneration
				&&key.body.identity.objectGeneration&&key.body.identity.authoredRevision&&key.body.componentGeneration&&key.controls.simulationEnabled
				&&key.controls==key.controls&&key.body.resources.size()<=64;
		}
		bool Matches(const WaterPoolPreparedResources& resources,const WaterPoolResourceKey& key)
		{
			return resources.identity==key.body.identity&&resources.componentGeneration==key.body.componentGeneration&&resources.transformRevision==key.body.transformRevision
				&&resources.controls&&*resources.controls==key.controls&&resources.grid&&resources.grid->identity==key.body.identity
				&&resources.grid->boundary==key.body.boundary&&resources.grid->settings==key.controls.settings
				&&(!key.controls.applySurfaceDisplacement||HasWaterPoolMeshPreparation(resources));
		}
	}
	struct WaterPoolResourcePreparation::State
	{
		struct Pending
		{
			WaterPoolResourceKey key;
			std::uint64_t requestId=0;
			bool stale=false;
			std::future<WaterPoolResourcesResult> future;
			std::shared_ptr<ITask> task;
			std::shared_ptr<Permit> permit;
		};
		struct Ready
		{
			WaterPoolResourceKey key;
			WaterPoolPreparationObservation observation;
			std::shared_ptr<const WaterPoolPreparedResources> resources;
		};
		ThreadPool& executor;
		WaterPoolPreparationLimits limits;
		std::uint64_t nextRequest=1;
		std::vector<Pending> pending;
		std::vector<Ready> ready;
		State(ThreadPool& pool,WaterPoolPreparationLimits capacity):executor(pool),limits(capacity)
		{
			if(!limits.maximumPending||limits.maximumPending>kGlobalWorkLimit||!limits.maximumReady||limits.maximumReady>8) throw std::invalid_argument("Invalid bounded Water preparation capacity");
			pending.reserve(limits.maximumPending);ready.reserve(limits.maximumReady);
		}
	};
	WaterPoolResourcePreparation::WaterPoolResourcePreparation(ThreadPool& executor,WaterPoolPreparationLimits limits):state(std::make_unique<State>(executor,limits)) {}
	WaterPoolResourcePreparation::~WaterPoolResourcePreparation()=default;
	std::size_t WaterPoolResourcePreparation::PendingCount() const noexcept { return state->pending.size(); }
	std::size_t WaterPoolResourcePreparation::ReadyCount() const noexcept { return state->ready.size(); }
	std::size_t WaterPoolResourcePreparation::GlobalHeldWorkCount() noexcept { return globalHeldWork.load(std::memory_order_acquire); }
	WaterPoolPreparationObservation WaterPoolResourcePreparation::Read(const WaterPoolResourceKey& key) const
	{
		for(const auto& entry:state->pending) if(Same(entry.key,key)) return {entry.stale ? WaterPoolPreparationStatus::StalePending : WaterPoolPreparationStatus::Pending,entry.requestId};
		for(const auto& entry:state->ready) if(Same(entry.key,key)) return entry.observation;
		return {};
	}
	WaterPoolPreparationObservation WaterPoolResourcePreparation::Request(const WaterPoolResourceKey& key)
	{
		if(!Valid(key)) return {WaterPoolPreparationStatus::InvalidKey,0,WaterRippleReason::InvalidFrame};
		const auto existing=Read(key);if(existing.status!=WaterPoolPreparationStatus::Missing) return existing;
		if(state->pending.size()>=state->limits.maximumPending||state->nextRequest==std::numeric_limits<std::uint64_t>::max()) return {WaterPoolPreparationStatus::Capacity};
		if(!state->executor.getThreadCount()) return {WaterPoolPreparationStatus::ExecutorUnavailable};
		std::shared_ptr<Permit> permit;
		try
		{
			permit=AcquirePermit();if(!permit) return {WaterPoolPreparationStatus::Capacity};
			// The callable captures only copied values and immutable resource owners.
			// No raw coordinator pointer or callback can outlive this owner.
			auto task=state->executor.createTask([body=key.body,controls=key.controls,permit] {
				(void)permit;return PrepareWaterPoolResources(body,std::make_shared<const WaterPoolDisturbanceControls>(controls));
			});
			State::Pending entry;entry.key=key;entry.requestId=state->nextRequest++;entry.future=task->getFuture();entry.task=task;entry.permit=permit;
			const auto id=entry.requestId;state->pending.push_back(std::move(entry));
			try { state->executor.enqueue(task,1); }
			catch(...)
			{
				// Infrastructure normally settles its promise. If enqueue itself
				// throws before owning it, dropping this unqueued task breaks its
				// promise; Poll still consumes only actual ready state.
				state->pending.back().task.reset();task.reset();
			}
			return {WaterPoolPreparationStatus::Pending,id};
		}
		catch(...) { if(permit) permit->Release();return {WaterPoolPreparationStatus::Failed,0,WaterRippleReason::InputBudget,true}; }
	}
	void WaterPoolResourcePreparation::Poll()
	{
		for(std::size_t i=0;i<state->pending.size();)
		{
			auto& entry=state->pending[i];
			if(!entry.future.valid()||entry.future.wait_for(std::chrono::seconds(0))!=std::future_status::ready) { ++i;continue; }
			State::Ready result;result.key=entry.key;result.observation.requestId=entry.requestId;result.observation.status=WaterPoolPreparationStatus::Failed;
			try
			{
				const auto prepared=entry.future.get();result.observation.reason=prepared.reason;
				if(prepared.reason==WaterRippleReason::None&&prepared.resources&&Matches(*prepared.resources,entry.key)) { result.observation.status=WaterPoolPreparationStatus::Ready;result.resources=prepared.resources; }
				else if(prepared.reason==WaterRippleReason::None) result.observation.reason=WaterRippleReason::InvalidFrame;
			}
			catch(...) { result.observation.reason=WaterRippleReason::InvalidFrame;result.observation.taskException=true; }
			// A canceled interest holds its actual task/future/global capacity until
			// this observed terminal state. No stale result enters the ready cache.
			entry.permit->Release();
			if(!entry.stale)
			{
				if(state->ready.size()>=state->limits.maximumReady) state->ready.erase(state->ready.begin());
				state->ready.push_back(std::move(result));
			}
			state->pending.erase(state->pending.begin()+static_cast<std::ptrdiff_t>(i));
		}
	}
	WaterPoolPreparationReady WaterPoolResourcePreparation::TakeReady(const WaterPoolResourceKey& key)
	{
		WaterPoolPreparationReady result;result.observation=Read(key);
		for(std::size_t i=0;i<state->ready.size();++i) if(Same(state->ready[i].key,key))
		{
			result.observation=state->ready[i].observation;
			if(result.observation.status==WaterPoolPreparationStatus::Ready&&state->ready[i].resources&&Matches(*state->ready[i].resources,key)) result.resources=state->ready[i].resources;
			else if(result.observation.status==WaterPoolPreparationStatus::Ready) { result.observation.status=WaterPoolPreparationStatus::Failed;result.observation.reason=WaterRippleReason::InvalidFrame; }
			state->ready.erase(state->ready.begin()+static_cast<std::ptrdiff_t>(i));return result;
		}
		return result;
	}
	void WaterPoolResourcePreparation::RetainOnly(std::span<const WaterPoolResourceKey> keys)
	{
		const auto keep=[&](const WaterPoolResourceKey& key){return std::any_of(keys.begin(),keys.end(),[&](const auto& current){return Same(key,current);});};
		for(auto& entry:state->pending) if(!keep(entry.key)) entry.stale=true;
		std::erase_if(state->ready,[&](const auto& entry){return !keep(entry.key);});
	}
}
