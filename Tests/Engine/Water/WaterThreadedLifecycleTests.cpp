// CPU ownership regressions only: actual jobs, copied geometry and protected
// publication. No test manufactures provider completion or a GPU/device fence.
#include "TestHarness.h"
#include "Runtime/CorrectnessTestSupport.h"
#include "Components/WaterBodyComponent.h"
#include "Components/WaterInteractionComponent.h"
#include "Core/Object/ComponentRegistry.h"
#include "Core/Object/ObjectManager.h"
#include "Resource/ResourceManager.h"
#include <fstream>
#include "Core/Scheduling/JobGraph.h"
#include "Scene/SceneMutationQueue.h"
#include "Scene/Serializer.h"
#include "ThreadPool/ThreadPool.h"
#include "Water/WaterBoundary.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterPoolResourcePreparation.h"
#include "Water/WaterRuntimeOwner.h"
#include "Water/WaterShoreDepthAsset.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterSystem.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <future>
#include <string>
#include <thread>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		WaterPreparedBody DetachedSource(std::uint8_t id)
		{
			WaterPreparedBody source;source.identity.objectId[0]=id;
			source.identity.sceneGeneration=17;source.identity.objectGeneration=1;
			source.identity.authoredRevision=1;source.componentGeneration=source.transformRevision=1;
			return source;
		}
		template<class T> T Joined(TestContext& context,std::future<T>& value)
		{
			context.Expect(value.wait_for(Correctness::kDefaultTimeout)==std::future_status::ready,
				"A bounded actual Water worker must settle before its retained inputs retire.");
			return value.get();
		}
		Scene::WorldPosition Delta(const Scene::WorldPosition& origin,glm::dvec3 metres)
		{
			const auto result=Scene::ApplyWorldDelta(origin,{{},metres});
			if(!result.Succeeded())throw std::runtime_error("Test canonical delta failed");
			return result.position;
		}
		struct PreparedObservation
		{
			std::shared_ptr<const WaterPreparedBody> body;
			Scene::WorldPosition query;
			bool actualOwnedWorker=false;
		};
		// The task owns every authored value. Large-world origin and resource
		// generations are copied before dispatch, never read from live ECS.
		PreparedObservation PrepareMixed(ThreadPool* pool,unsigned index)
		{
			const auto worker=pool->CurrentExecutingWorkerIndex();
			PreparedObservation result;result.actualOwnedWorker=worker&&*worker<pool->getThreadCount();
			auto source=DetachedSource(static_cast<std::uint8_t>(index+1));
			const Scene::WorldPosition origin{{1'000'000'000,0,-1'000'000'000},{32767.5,3.25,-32767.5}};
			result.query=Delta(origin,{0,0,0});
			if(index%4==0)
			{
				WaterBoundaryInput input;input.poolSizeMetres={3,4};input.yawRadians=.17;
				const auto prepared=PrepareWaterBoundary(input,origin);if(!prepared.Succeeded())return result;
				source.boundary=prepared.boundary;result.body=std::make_shared<const WaterPreparedBody>(std::move(source));return result;
			}
			WaterOutdoorAuthoredInput input;input.boundary.bottomDepthMetres=4;
			std::shared_ptr<const WaterShoreDepthInput> depth;
			if(index%4==1)
			{
				input.preset=WaterPreset::Lake;input.boundary.outer.vertices={{-2,-2},{2,-2},{2,2},{-2,2}};
				auto copied=std::make_shared<WaterShoreDepthInput>();copied->identity.assetId[0]=200;
				copied->identity.generation=index+1;copied->origin=Delta(origin,{-2,0,-2});
				copied->width=copied->height=2;copied->sampleSpacingMetres={4,4};copied->depthMetres={2,2,2,2};
				input.shoreDepthAsset=copied->identity.assetId;source.resources={copied->identity};depth=std::move(copied);
			}
			else if(index%4==2)
			{
				input.preset=WaterPreset::River;input.river.knots={{{-4,0},0,3,1,4},{{4,0},0,3,1,4}};
			}
			else input.preset=WaterPreset::Ocean;
			const auto prepared=PrepareWaterOutdoorBody(source,input,origin,depth);
			if(prepared.Succeeded())result.body=prepared.body;return result;
		}
		struct SystemFixture
		{
			ObjectManager& objects=ObjectManager::instance();
			WaterSystem system;
			std::unique_ptr<ThreadPool> pool=ThreadPool::CreateOwned(4);
			std::vector<UUID> ids;
			SystemFixture()
			{
				ComponentRegistry::RegisterAllComponents();objects.clear();
				for(unsigned i=0;i<16;++i){const auto object=objects.createObject("Threaded Pool "+std::to_string(i));objects.AddComponent<WaterBodyComponent>(object);ids.push_back(objects.getUUID(object));}
				system.Initialize();
			}
			~SystemFixture(){pool->shutdown();system.Shutdown();objects.clear();}
			static void Protected(TestContext& context,std::vector<Scheduling::FrameWorkloadDeclaration>& work,std::string_view suffix)
			{
				const auto found=std::find_if(work.begin(),work.end(),[&](const auto& row){return row.stableDescriptorId.ends_with(suffix);});
				context.Expect(found!=work.end()&&!found->workerEligible&&bool(found->work),"Actual protected Water boundary must exist.");
				Scheduling::JobGraphContext job;found->work(job);
			}
			std::vector<std::future<bool>> Workers(std::vector<Scheduling::FrameWorkloadDeclaration>& work,std::function<Correctness::GateResult()> waiter={})
			{
				std::vector<std::future<bool>> futures;
				for(const auto& row:work)if(row.workerEligible){auto callback=row.work;auto task=pool->createTask([callback=std::move(callback),waiter,owner=pool.get()]{if(waiter&&waiter()!=Correctness::GateResult::Released)return false;const bool owned=owner->CurrentExecutingWorkerIndex().has_value();Scheduling::JobGraphContext job;callback(job);return owned;});futures.push_back(task->getFuture());pool->enqueue(task);}
				return futures;
			}
			void Publish(TestContext& context)
			{
				auto work=system.DeclareFrameWorkloads(0);Protected(context,work,"/Capture");auto futures=Workers(work);
				for(auto& value:futures)context.Expect(Joined(context,value),"The actual detached Water callback must run on its owned worker.");
				Protected(context,work,"/Commit");Protected(context,work,"/Publish");
			}
		};
		struct CopiedGuard final : WaterPhysicsInputValidity
		{
			WaterPhysicsGuard value;
			std::optional<WaterPhysicsGuard> ReadCurrentGuard() const noexcept override{return value;}
		};
	}
	void RegisterWaterThreadedLifecycleTests(TestRegistry& registry)
	{
		registry.Add("Water.ThreadedLifecycle.MixedCanonicalGeometryRetainsOwners",[](TestContext& context)
		{
			auto pool=ThreadPool::CreateOwned(4);std::vector<std::future<PreparedObservation>> futures;
			for(unsigned i=0;i<32;++i){auto task=pool->createTask([owner=pool.get(),i]{return PrepareMixed(owner,i);});futures.push_back(task->getFuture());pool->enqueue(task);}
			std::vector<std::shared_ptr<const WaterSurfaceState>> retained;
			for(auto& future:futures){auto prepared=Joined(context,future);context.Expect(prepared.actualOwnedWorker&&prepared.body,"Actual workers must prepare all four real geometry kinds.");auto state=std::make_shared<WaterSurfaceState>();state->sceneGeneration=17;state->publicationRevision=1;state->time={3,0,0};state->bodies={prepared.body};const auto sampled=SampleWaterSurface(*state,prepared.query);context.Expect(sampled.Succeeded()&&sampled.sample&&sampled.sample->surfacePosition==prepared.query,"Canonical queries must use the same flat/outdoor owner across large cell edges.");retained.push_back(std::move(state));}
			pool->shutdown();pool.reset();
			for(const auto& state:retained){context.Expect(state->bodies.size()==1&&state->bodies[0]->identity.sceneGeneration==17,"Executor retirement cannot mutate retained geometry or scene authority.");if(state->bodies[0]->outdoor)context.Expect(MatchesWaterOutdoorBody(*state->bodies[0]),"Copied outdoor/resource ownership remains internally exact after physical worker drain.");}
		});
		registry.Add("Water.ThreadedLifecycle.ActualWorkersRejectValueAndWorldRetirement",[](TestContext& context)
		{
			SystemFixture fixture;fixture.Publish(context);const auto original=fixture.system.AcquirePublication().current;
			context.Expect(original&&original->bodies.size()==16,"Initial real multi-range publication must contain every authored body.");
			for(unsigned pass=0;pass<2;++pass)
			{
				const auto before=fixture.system.AcquirePublication().current;
				auto work=fixture.system.DeclareFrameWorkloads(0);SystemFixture::Protected(context,work,"/Capture");
				// Gate destruction precedes fixture drain on every assertion path.
				// Workers capture callbacks by value; no work-vector stack reference
				// can outlive an early assertion while the owned executor settles.
				Correctness::ControlledGate gate;auto futures=fixture.Workers(work,gate.MakeWaiter());
				context.Expect(futures.size()==4&&gate.WaitForArrivals(4),"All four actual Water preparation callbacks must reach the controlled worker boundary.");
				if(pass==0){Scene::SceneMutationQueue queue;queue.EnqueueTransaction(Scene::TransactionalMutationBuilder("threaded-water-width",Scene::TransactionOrigin::Test).ObserveScene(fixture.objects).ObserveObject(fixture.objects,fixture.ids[0]).UpdateComponentProperty(fixture.ids[0],std::string(WaterBodyComponent::kComponentName),"widthMetres",Reflection::Variant{5.0}).Build());const auto applied=queue.Apply(fixture.objects,"Threaded Water protected mutation");context.Expect(applied.transactionResults.size()==1&&applied.transactionResults[0].status==Scene::TransactionStatus::Committed,"Only the real protected mutation queue may change authored width.");}
				else fixture.objects.clear(); // Actual scene/object generation retirement, never a pretend source counter.
				gate.Release();for(auto& future:futures)context.Expect(Joined(context,future),"Retiring authored/world state cannot turn the actual worker into an ECS writer.");
				SystemFixture::Protected(context,work,"/Commit");SystemFixture::Protected(context,work,"/Publish");
				context.Expect(fixture.system.AcquirePublication().current==before,"Stale detached candidates cannot partially replace the accepted publication.");
				fixture.Publish(context);const auto fresh=fixture.system.AcquirePublication().current;
				context.Expect(fresh&&fresh!=before,"A fresh protected capture must recover after stale rejection.");
				context.Expect(pass==0?fresh->bodies.size()==16:fresh->bodies.empty(),"Recovery adopts the complete edited body set or true empty world, never a partial prefix.");
				if(pass==0){const auto edited=std::find_if(fresh->bodies.begin(),fresh->bodies.end(),[&](const auto& body){return body->identity.objectId==fixture.ids[0];});context.Expect(edited!=fresh->bodies.end()&&(*edited)->boundary->maximumMetres.x-(*edited)->boundary->minimumMetres.x==5,"Fresh recovery must contain the actual accepted edited geometry, not just a new root identity.");}
			}
			context.Expect(original->bodies.size()==16&&original->bodies.front()->boundary->maximumMetres.x-original->bodies.front()->boundary->minimumMetres.x==2,"World retirement and later edits leave earlier immutable body/boundary owners unchanged.");
		});
		registry.Add("Water.ThreadedLifecycle.ShoreGenerationReplacementRetainsOldDecode",[](TestContext& context)
		{
			const auto id=ParseUUID("e5100000000000000000000000000010");context.Expect(id.has_value(),"Depth replacement needs a stable actual asset UUID.");
			const auto document=[&](double depth){return nlohmann::json{{"schemaVersion",1},{"assetId",ToHexString(*id)},{"width",2},{"height",2},{"origin",{{"cell",{{"x","0"},{"y","0"},{"z","0"}}},{"offsetMetres",{-2,0,-2}}}},{"sampleSpacingMetres",{4,4}},{"depthMetres",{depth,depth,depth,depth}}}.dump();};
			auto pool=ThreadPool::CreateOwned(2);const auto source=DetachedSource(80);WaterOutdoorAuthoredInput input;input.preset=WaterPreset::Lake;input.boundary.outer.vertices={{-2,-2},{2,-2},{2,2},{-2,2}};input.shoreDepthAsset=*id;
			const auto prepare=[source,input](std::string bytes,WaterResourceIdentity identity){auto body=source;body.resources={identity};const auto decoded=DecodeWaterShoreDepthAsset(bytes,identity);return decoded.input?PrepareWaterOutdoorBody(body,input,{},decoded.input):WaterOutdoorPreparationResult{};};
			Correctness::ControlledGate oldGate;auto oldTask=pool->createTask([prepare,bytes=document(1),identity=WaterResourceIdentity{*id,1},wait=oldGate.MakeWaiter()]{if(wait()!=Correctness::GateResult::Released)return WaterOutdoorPreparationResult{};return prepare(bytes,identity);});auto oldFuture=oldTask->getFuture();pool->enqueue(oldTask);context.Expect(oldGate.WaitForArrivals(1),"Old copied depth generation must actually be in flight.");
			auto newTask=pool->createTask([prepare,bytes=document(2),identity=WaterResourceIdentity{*id,2}]{return prepare(bytes,identity);});auto newFuture=newTask->getFuture();pool->enqueue(newTask);const auto replacement=Joined(context,newFuture);context.Expect(replacement.Succeeded(),"Replacement depth bytes/generation must prepare through real codecs while old worker is retained.");
			oldGate.Release();const auto prior=Joined(context,oldFuture);context.Expect(prior.Succeeded(),"Held old decode still owns valid immutable input after replacement.");
			auto stale=*prior.body;stale.resources={{*id,2}};context.Expect(!MatchesWaterOutdoorBody(stale),"Old prepared depth cannot impersonate a newly registered resource generation.");
			const auto oldDecoded=DecodeWaterShoreDepthAsset(document(1),{*id,1});const auto rejected=PrepareWaterOutdoorBody(stale,input,{},oldDecoded.input);context.Expect(!rejected.Succeeded()&&rejected.reason==WaterOutdoorReason::DepthResourceMismatch,"Mismatched old decode/new resource identity rejects the complete new body.");
			const auto a=SampleWaterShoreDepth(prior.body->outdoor->shoreDepth.get(),{},9),b=SampleWaterShoreDepth(replacement.body->outdoor->shoreDepth.get(),{},9);context.Expect(a.depthMetres==1&&a.resource.generation==1&&b.depthMetres==2&&b.resource.generation==2,"Both generations retain their actual separate depth data; no in-place reimport mutation is allowed.");
		});
		registry.Add("Water.ThreadedLifecycle.RetiredPrewarmHoldsCapacityUntilSettled",[](TestContext& context)
		{
			auto pool=ThreadPool::CreateOwned(1);WaterPoolResourcePreparation preparation(*pool,{1,1});Correctness::ControlledGate held;
			auto blocker=pool->createTask([wait=held.MakeWaiter()]{return wait()==Correctness::GateResult::Released;});auto blocked=blocker->getFuture();pool->enqueue(blocker);context.Expect(held.WaitForArrivals(1),"The actual executor must be occupied before prewarm queues.");
			auto source=DetachedSource(90);const auto boundary=PrepareWaterBoundary({},{});context.Expect(boundary.Succeeded(),"Prewarm needs a real checked Pool footprint.");source.boundary=boundary.boundary;WaterPoolResourceKey old{source,{},3};const auto requested=preparation.Request(old);context.Expect(requested.status==WaterPoolPreparationStatus::Pending&&requested.requestId,"Actual prewarm must own an unresolved queued task.");
			auto current=old;++current.epoch;++current.body.identity.objectGeneration;preparation.RetainOnly({&current,1});context.Expect(preparation.Read(old).status==WaterPoolPreparationStatus::StalePending&&preparation.PendingCount()==1,"Retirement keeps actual pending task storage and does not reopen its cap.");context.Expect(preparation.Request(current).status==WaterPoolPreparationStatus::Capacity,"A replacement cannot overtake an unresolved stale task through the same bounded owner.");
			held.Release();context.Expect(Joined(context,blocked),"Physical executor work must really finish before stale capacity is released.");const auto deadline=std::chrono::steady_clock::now()+Correctness::kDefaultTimeout;
			while(preparation.PendingCount()&&std::chrono::steady_clock::now()<deadline){preparation.Poll();std::this_thread::yield();}
			context.Expect(preparation.PendingCount()==0&&!preparation.TakeReady(old).resources&&preparation.Read(old).status==WaterPoolPreparationStatus::Missing,"A settled retired prewarm cannot enter the ready cache or be adopted under its old epoch.");
			context.Expect(preparation.Request(current).status==WaterPoolPreparationStatus::Pending,"The replacement may be admitted after actual future settlement.");
			const auto nextDeadline=std::chrono::steady_clock::now()+Correctness::kDefaultTimeout;while(preparation.PendingCount()&&std::chrono::steady_clock::now()<nextDeadline){preparation.Poll();std::this_thread::yield();}
			const auto ready=preparation.TakeReady(current);context.Expect(ready.observation.status==WaterPoolPreparationStatus::Ready&&ready.resources&&ready.resources->identity==current.body.identity,"Only the exact new body/epoch key may own the actual completed resources.");
		});
		registry.Add("Water.ThreadedLifecycle.PartialDepthResidencyRetainsWholePublication",[](TestContext& context)
		{
			SystemFixture fixture;fixture.Publish(context);const auto before=fixture.system.AcquirePublication().current;
			Correctness::DisposableFixturePath files;const auto asset=GenerateUUID();const auto path=files.Child("Partial.tewaterdepth");
			WaterBoundaryInput boundary;boundary.outer.vertices={{-2,-2},{2,-2},{2,2},{-2,2}};
			Scene::SceneMutationQueue queue;queue.EnqueueTransaction(Scene::TransactionalMutationBuilder("partial-depth-link",Scene::TransactionOrigin::Test).ObserveScene(fixture.objects).ObserveObject(fixture.objects,fixture.ids[0])
				.UpdateComponentProperty(fixture.ids[0],"WaterBodyComponent","preset",Reflection::Variant{std::uint32_t(WaterPreset::Lake)})
				.UpdateComponentProperty(fixture.ids[0],"WaterBodyComponent","boundary",Reflection::Variant{boundary})
				.UpdateComponentProperty(fixture.ids[0],"WaterBodyComponent","shoreDepthAsset",Reflection::Variant{asset}).Build());
			const auto linked=queue.Apply(fixture.objects,"Partial residency authored link");context.Expect(linked.transactionResults.size()==1&&linked.transactionResults[0].status==Scene::TransactionStatus::Committed,"A valid authored asset link can await resource residency.");
			fixture.Publish(context);context.Expect(fixture.system.AcquirePublication().current==before,"One unavailable resource must not publish the other fifteen ready body candidates as a prefix.");
			// A registered owner without its bytes is a separate real availability
			// failure. Neither lookup nor registration fabricates a decoded field.
			ResourceManager::Instance().RegisterAssetPath(asset,path,AssetType::WaterShoreDepth);
			fixture.Publish(context);context.Expect(fixture.system.AcquirePublication().current==before,"Missing registered content still retains the complete last-good publication.");
			const nlohmann::json document{{"schemaVersion",1},{"assetId",ToHexString(asset)},{"width",2},{"height",2},{"origin",{{"cell",{{"x","0"},{"y","0"},{"z","0"}}},{"offsetMetres",{-2,0,-2}}}},{"sampleSpacingMetres",{4,4}},{"depthMetres",{2,2,2,2}}};{std::ofstream out(path);out<<document.dump();}
			fixture.Publish(context);const auto ready=fixture.system.AcquirePublication().current;context.Expect(ready&&ready!=before&&ready->bodies.size()==16,"Actual bytes permit one complete fresh recovery, not partial residency substitution.");
			const auto body=std::find_if(ready->bodies.begin(),ready->bodies.end(),[&](const auto& b){return b->identity.objectId==fixture.ids[0];});context.Expect(body!=ready->bodies.end()&&(*body)->outdoor&&(*body)->outdoor->shoreDepth&&(*body)->resources.size()==1&&(*body)->resources[0].assetId==asset,"Recovered body retains the genuinely decoded registered field owner.");
			context.Expect(before->bodies.size()==16&&std::all_of(before->bodies.begin(),before->bodies.end(),[](const auto& b){return bool(b->boundary)&&!b->outdoor;}),"Unavailable and later resident resources never mutate an earlier retained Pool generation.");
		});
		registry.Add("Water.ThreadedLifecycle.RegisteredDepthReplacementRejectsCapturedWorker",[](TestContext& context)
		{
			SystemFixture fixture;Correctness::DisposableFixturePath files;const auto asset=GenerateUUID();const auto oldPath=files.Child("Old.tewaterdepth"),newPath=files.Child("New.tewaterdepth");
			const auto write=[&](const std::filesystem::path& path,double depth){std::ofstream out(path);out<<nlohmann::json{{"schemaVersion",1},{"assetId",ToHexString(asset)},{"width",2},{"height",2},{"origin",{{"cell",{{"x","0"},{"y","0"},{"z","0"}}},{"offsetMetres",{-2,0,-2}}}},{"sampleSpacingMetres",{4,4}},{"depthMetres",{depth,depth,depth,depth}}}.dump();};write(oldPath,2);write(newPath,3);
			ResourceManager::Instance().RegisterAssetPath(asset,oldPath,AssetType::WaterShoreDepth);WaterBoundaryInput boundary;boundary.outer.vertices={{-2,-2},{2,-2},{2,2},{-2,2}};
			Scene::SceneMutationQueue queue;queue.EnqueueTransaction(Scene::TransactionalMutationBuilder("depth-first",Scene::TransactionOrigin::Test).ObserveScene(fixture.objects).ObserveObject(fixture.objects,fixture.ids[0])
				.UpdateComponentProperty(fixture.ids[0],"WaterBodyComponent","preset",Reflection::Variant{std::uint32_t(WaterPreset::Lake)}).UpdateComponentProperty(fixture.ids[0],"WaterBodyComponent","boundary",Reflection::Variant{boundary}).UpdateComponentProperty(fixture.ids[0],"WaterBodyComponent","shoreDepthAsset",Reflection::Variant{asset}).Build());
			context.Expect(queue.Apply(fixture.objects,"First depth owner").transactionResults.front().status==Scene::TransactionStatus::Committed,"Initial complete Lake link must commit.");fixture.Publish(context);const auto before=fixture.system.AcquirePublication().current;
			context.Expect(before&&before->bodies.size()==16,"Initial real field publication must exist.");const auto oldBody=*std::find_if(before->bodies.begin(),before->bodies.end(),[&](const auto& b){return b->identity.objectId==fixture.ids[0];});
			// Change geometry before capture so workers actually prepare a detached
			// body instead of reusing its accepted immutable geometry cache.
			queue.EnqueueTransaction(Scene::TransactionalMutationBuilder("depth-rebuild",Scene::TransactionOrigin::Test).ObserveScene(fixture.objects).ObserveObject(fixture.objects,fixture.ids[0]).UpdateComponentProperty(fixture.ids[0],"WaterBodyComponent","waterlineMetres",Reflection::Variant{.125}).Build());context.Expect(queue.Apply(fixture.objects,"Depth rebuild geometry").transactionResults.front().status==Scene::TransactionStatus::Committed,"New authored geometry is visible before protected capture.");
			auto work=fixture.system.DeclareFrameWorkloads(0);SystemFixture::Protected(context,work,"/Capture");Correctness::ControlledGate gate;auto futures=fixture.Workers(work,gate.MakeWaiter());context.Expect(gate.WaitForArrivals(4),"All real copied Water jobs must be held before resource replacement.");
			ResourceManager::Instance().RegisterAssetPath(asset,newPath,AssetType::WaterShoreDepth);gate.Release();for(auto& future:futures)context.Expect(Joined(context,future),"Old registered field worker must settle using its copied owner.");SystemFixture::Protected(context,work,"/Commit");SystemFixture::Protected(context,work,"/Publish");
			context.Expect(fixture.system.AcquirePublication().current==before,"A late old-generation worker result cannot adopt after the registry's real generation changes.");fixture.Publish(context);const auto fresh=fixture.system.AcquirePublication().current;context.Expect(fresh&&fresh!=before&&fresh->bodies.size()==16,"Fresh exact resource capture recovers the complete authored body set.");const auto newBody=*std::find_if(fresh->bodies.begin(),fresh->bodies.end(),[&](const auto& b){return b->identity.objectId==fixture.ids[0];});
			context.Expect(oldBody->resources[0].generation!=newBody->resources[0].generation&&SampleWaterShoreDepth(oldBody->outdoor->shoreDepth.get(),{},9).depthMetres==2&&SampleWaterShoreDepth(newBody->outdoor->shoreDepth.get(),{},9).depthMetres==3,"Old retained depth and new registered bytes remain independently owned, with no in-place reload mutation.");
		});
		registry.Add("Water.ThreadedLifecycle.RepeatedCapturedEditsStayAtomic",[](TestContext& context)
		{
			SystemFixture fixture;fixture.Publish(context);std::vector<std::shared_ptr<const WaterSurfaceState>> retained;
			for(unsigned round=0;round<8;++round){const auto before=fixture.system.AcquirePublication().current;retained.push_back(before);auto work=fixture.system.DeclareFrameWorkloads(0);SystemFixture::Protected(context,work,"/Capture");Correctness::ControlledGate gate;auto jobs=fixture.Workers(work,gate.MakeWaiter());context.Expect(gate.WaitForArrivals(4),"Each stress round holds four actual worker callbacks.");Scene::SceneMutationQueue queue;queue.EnqueueTransaction(Scene::TransactionalMutationBuilder("stress-water-"+std::to_string(round),Scene::TransactionOrigin::Test).ObserveScene(fixture.objects).ObserveObject(fixture.objects,fixture.ids[round]).UpdateComponentProperty(fixture.ids[round],"WaterBodyComponent","widthMetres",Reflection::Variant{3.0+round}).Build());context.Expect(queue.Apply(fixture.objects,"Repeated protected edit").transactionResults.front().status==Scene::TransactionStatus::Committed,"Stress mutations are real protected transactions.");gate.Release();for(auto& job:jobs)context.Expect(Joined(context,job),"Every stale worker must actually drain.");SystemFixture::Protected(context,work,"/Commit");SystemFixture::Protected(context,work,"/Publish");context.Expect(fixture.system.AcquirePublication().current==before,"Every racing generation rejects without partial publication.");fixture.Publish(context);context.Expect(fixture.system.AcquirePublication().current->bodies.size()==16,"Fresh recovery is complete after every rejected worker cohort.");}
			for(const auto& old:retained)context.Expect(old&&old->bodies.size()==16&&std::all_of(old->bodies.begin(),old->bodies.end(),[](const auto& b){return b&&b->boundary;}),"All eight retained publication generations remain usable after repeated worker and authored retirement.");
		});
		registry.Add("Water.ThreadedLifecycle.InteractionProviderGenerationsRejectRetirement",[](TestContext& context)
		{
			// This exercises only the production pure admission predicate. These
			// typed token values are not claimed to be live Jolt bodies or steps.
			WaterInteractionComponent settings;settings.surfaceContactEnabled=settings.physicsForcesEnabled=true;
			InteractionProviderKey captured;captured.objectId[0]=7;captured.sceneGeneration=captured.objectGeneration=captured.rigidComponentGeneration=captured.interactionGeneration=1;captured.world={{1},1};captured.frame={{1},1};captured.body={{1},1,0,1};
			context.Expect(CheckInteractionProvider(settings,captured,captured,true)==InteractionAdmission::ForcesQualified,"Exact typed tokens must qualify the pure admission predicate before retirement negatives.");
			for(unsigned scenario=0;scenario<7;++scenario){auto current=captured;switch(scenario){case 0:++current.sceneGeneration;break;case 1:++current.objectGeneration;break;case 2:++current.rigidComponentGeneration;break;case 3:++current.interactionGeneration;break;case 4:++current.world.worldGeneration;break;case 5:++current.frame.frameGeneration;break;default:++current.body.slotGeneration;break;}context.Expect(CheckInteractionProvider(settings,captured,current,true)==InteractionAdmission::StaleProvider,"Retired scene/object/attachment/world/frame/body generations must reject the complete old force authority.");}
			context.Expect(CheckInteractionProvider(settings,captured,captured,false)==InteractionAdmission::UnsupportedMotion,"Matching IDs do not turn an unsupported non-Dynamic source into an accepted force producer.");
		});
		registry.Add("Water.ThreadedLifecycle.DryElisionAndStaleGuardRetainPublication",[](TestContext& context)
		{
			auto prior=std::make_shared<WaterSurfaceState>();prior->sceneGeneration=17;prior->publicationRevision=1;prior->time={3,0,0};auto source=DetachedSource(91);const auto boundary=PrepareWaterBoundary({},{});context.Expect(boundary.Succeeded(),"Retained old publication needs real geometry.");source.boundary=boundary.boundary;prior->bodies={std::make_shared<const WaterPreparedBody>(source)};
			auto empty=std::make_shared<WaterSurfaceState>(*prior);empty->bodies.clear();empty->publicationRevision=2;
			const WaterPhysicsGuard guard{17,3,2,1};auto validity=std::make_shared<CopiedGuard>();validity->value=guard;
			WaterPhysicsBodyIntent forceActor;forceActor.requiresForces=true;
			auto pool=ThreadPool::CreateOwned(1);auto task=pool->createTask([empty,prior,guard,validity,forceActor]{return PrepareWaterRuntimeOwner(empty,{prior,{}},guard,{}, {&forceActor,1},{},validity,1,{8,32,256,2048});});auto future=task->getFuture();pool->enqueue(task);const auto stage=Joined(context,future);
			context.Expect(stage.reason==WaterRuntimeOwnerReason::Dry&&!stage.input&&!stage.kernel,"Real dry preparation elides runtime kernel/provider observer allocation even with an otherwise enabled actor intent.");
			auto changed=guard;++changed.physicsScheduleGeneration;const auto stale=PrepareWaterRuntimeAdoption(stage,{},changed);context.Expect(stale.reason==WaterRuntimeOwnerReason::Stale&&stale.publication.current==prior&&stale.receipts.empty(),"Stale protected generation cannot partially retire the accepted publication or acknowledge any request.");
			const auto dry=PrepareWaterRuntimeAdoption(stage,{},guard);context.Expect(dry.reason==WaterRuntimeOwnerReason::Dry&&dry.publication.current==empty&&dry.publication.previous==prior&&dry.receipts.empty()&&dry.publication.current->time.tick==0,"Exact dry adoption retires the whole body set without inventing a provider tick, force, effect or GPU completion.");
		});
	}
}
