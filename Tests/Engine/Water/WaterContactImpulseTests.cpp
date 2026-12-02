// Actual ordinary PhysicsWorld queue -> native ApplyCommand -> one world Update
// per tick. Full PhysicsSystem scheduler execution remains a parent gate.
#include "Physics/Backend/JoltPhysicsBackend.h"
#include "Physics/PhysicsCommands.h"
#include "Water/WaterNativeContactPublication.h"
#include "Water/WaterContactSubcellIngress.h"
#include "Water/WaterFrozenPoolContact.h"
#include "Water/WaterRuntimeOwner.h"
#include "Water/WaterSystem.h"
#include "Water/WaterRigidActorObserver.h"
#include "Water/WaterStillPoolSweep.h"
#include "Water/WaterPiecewiseContact.h"
#include "Water/WaterDynamicContact.h"
#include "Water/WaterActorForceFactory.h"
#include "Renderer/RHI/Vulkan/WaterContactRenderPreparation.h"
#include "Components/WaterInteractionComponent.h"
#include "Components/Physics/RigidBodyComponent.h"
#include "Components/WaterBodyComponent.h"
#include "Core/Object/ComponentRegistry.h"
#include "Core/Object/ObjectManager.h"
#include "Scene/SceneMutationQueue.h"
#include "ThreadPool/ThreadPool.h"
#include "TestHarness.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <functional>
#include <chrono>
#include <thread>
namespace TerraEngine::Tests
{
namespace
{
using namespace Water;using namespace Physics;using namespace Physics::Backend;
void Need(bool x,const char* s){if(!x)throw std::runtime_error(s);}

struct Validity final:WaterPhysicsInputValidity {
	WaterPhysicsGuard guard;const WaterActorAuthoringCapture* capture;
	std::optional<WaterPhysicsGuard> ReadCurrentGuard() const noexcept override {
		return IsWaterActorAuthoringCurrent(*capture,ObjectManager::instance())?std::optional(guard):std::nullopt;
	}
};
std::shared_ptr<const WaterActorForceFactory> Factory(std::span<const PhysicsStepParticipant> actors,PhysicsFrameHandle frame,PhysicsWorldHandle world,std::uint64_t scene) {
	std::vector<WaterActorForceFactory::Actor> copied;
	for(const auto& source:actors){WaterActorForceFactory::Actor a;a.binding.participant=source;a.binding.frame=frame;a.binding.sceneGeneration=scene;a.binding.interactionGeneration=source.componentGeneration;a.contactIntent=true;a.descriptor={frame,world,{},8192};copied.push_back(a);}
	return std::make_shared<const WaterActorForceFactory>(std::move(copied));
}
std::shared_ptr<WaterPhysicsRuntimeOutput> Run(const WaterRuntimeOwnerStage& stage,const PhysicsFixedStepPlan& plan,
	PhysicsWorld& world,JoltPhysicsBackend& backend,std::span<const PhysicsStepParticipant> participants,std::span<const PhysicsKinematicCommandClaim> claims,
	const std::function<std::vector<PhysicsKinematicCommandClaim>(const PhysicsFixedStepRequest&)>& beforeStep = {}) {
	const auto guard=stage.guard;Need(stage.input&&stage.input->validity->ReadCurrentGuard()==guard,"actual protected source guard");
	const auto binding=stage.input->clocks.front();const PhysicsFrameDescriptor frame{binding.frame,binding.world,binding.canonicalOrigin,binding.maximumLocalMagnitudeMetres};
	const WaterPhysicsFramePlan framePlan{binding,&plan};WaterPhysicsStepCoordinator coordinator(stage.input->limits);Need(coordinator.Prepare(stage.input->base,guard,{&framePlan,1})==WaterPhysicsDecision::Accepted,"actual source schedule");
	auto observer=stage.kernel->CreateObserver(frame,participants);Need(bool(observer),"actual captured provider handles admitted before solver preparation");
	std::vector<PhysicsBackendBodyState> pre(participants.size()),post(participants.size());std::vector<PhysicsKinematicTranslation> proofs(participants.size());std::vector<PhysicsStepForceAtPoint> forces(stage.input->limits.forceTerms);
	PhysicsStepExternalForces packet;packet.frame=binding.frame;packet.participants=participants;packet.pre=pre;packet.post=post;packet.forces=forces;packet.observer=observer.get();packet.kinematicClaims=claims;packet.kinematicResults=proofs;
	auto output=std::make_shared<WaterPhysicsRuntimeOutput>();output->inputGeneration=stage.input->inputGeneration;output->guard=guard;output->schedule=coordinator.Schedule();auto previous=stage.input->base;
	while(!coordinator.NextConsumers().empty()){
		const auto token=coordinator.NextConsumers()[0];
		const auto preceding=token.waterTime.tick==stage.input->base->time.tick+1?std::span<const std::shared_ptr<const WaterPhysicsStepCompletion>>{}:coordinator.Completed(token.waterTime.tick-1);
		const auto root=stage.kernel->PrepareTick(previous,token.waterTime,preceding);Need(bool(root),"actual ripple solver prepares exact next root");output->contactRoots.push_back(root);
		Need(coordinator.StageNext(root,guard)==WaterPhysicsDecision::Accepted,"actual root admitted");const auto dispatch=coordinator.Acquire(token,frame,guard);Need(dispatch&&observer->Bind(*dispatch),"observer bound to actual prepared slot");
		auto stepClaims=beforeStep?beforeStep(token.request):std::vector<PhysicsKinematicCommandClaim>{};if(beforeStep)packet.kinematicClaims=stepClaims;
		const PhysicsBackendStepRequest request{world.Handle(),token.request.tick,token.request.deltaTime,1};const auto result=backend.StepWithExternalForces(request,packet);Need(result.Succeeded()&&packet.completed,"one genuine native provider update");
		Need(coordinator.Complete(token,request,result,packet,frame,guard)==WaterPhysicsDecision::Accepted&&world.MarkStepCompleted(token.request),"actual root closure");++output->actualProviderSteps;output->actualWaterForceTerms+=packet.forceCount;previous=root;
	}
	(void)coordinator.PublishCompleted(guard);output->publication=coordinator.Publication();output->completedLogicalTicks=output->schedule->slots.size();
	for(const auto& slot:output->schedule->slots)for(const auto& row:coordinator.Completed(slot.time.tick))output->completed.push_back(row);
	output->status=WaterPhysicsRuntimeStatus::Completed;output->decision=WaterPhysicsDecision::Accepted;return output;
}

// This case uses ordinary queued targets and one real provider update per slot.
// It does not use a copied endpoint as continuous-contact authority.
void RunNextSlotZeroStepAndReplay(TestContext&,float shapeSize,double spacing,bool subcell)
{
	struct TestScope {
		bool ownsPool=ThreadPool::instance().getThreadCount()==0;
		TestScope(){if(ownsPool)ThreadPool::instance().initialize(2);}
		~TestScope(){ObjectManager::instance().clear();if(ownsPool)ThreadPool::instance().shutdown();}
	} scope;
	ComponentRegistry::RegisterAllComponents();auto& objects=ObjectManager::instance();objects.clear();
	std::array<UUID,3> ids;std::array<PhysicsGeneration,3> generations,components;
	Scene::SceneMutationQueue mutations;auto author=Scene::TransactionalMutationBuilder("actual-contact-opt-in",Scene::TransactionOrigin::Test);
	for(std::size_t i=0;i<3;++i){const auto object=objects.createObject("NativeKinematicSource");ids[i]=objects.getUUID(object);objects.AddComponent<WaterInteractionComponent>(object);objects.AddComponent<RigidBodyComponent>(object);
		generations[i]=objects.getObjectLifetimeGeneration(object);components[i]=objects.getObjectComponentGeneration(object);
	}
	for(std::size_t i=0;i<3;++i){		author.ObserveObject(objects,ids[i]).UpdateComponentProperty(ids[i],std::string(WaterInteractionComponent::kComponentName),"surfaceContactEnabled",Reflection::Variant{true})
		.UpdateComponentProperty(ids[i],std::string(RigidBodyComponent::kComponentName),"motionType",Reflection::Variant{std::uint32_t(2)});}

	author.ObserveScene(objects);mutations.EnqueueTransaction(author.Build());const auto authorResult=mutations.Apply(objects,"actual contact opt-in protected flush");Need(authorResult.transactionResults.size()==1&&authorResult.transactionResults[0].status==Scene::TransactionStatus::Committed,"actual typed contact authoring transaction");

	for(std::size_t i=0;i<3;++i){const auto actor=objects.getObject(ids[i]);Need(bool(actor),"actual actor survives authoring flush");generations[i]=objects.getObjectLifetimeGeneration(*actor);components[i]=objects.getObjectComponentGeneration(*actor);}
	const auto waterObject=objects.createObject("ActualPoolOwner");objects.AddComponent<WaterBodyComponent>(waterObject);const auto waterId=objects.getUUID(waterObject);
	const auto capture=CaptureWaterActorAuthoring(objects);Need(capture.rows.size()==3&&capture.rows[0].reason==WaterActorRowReason::Ready&&capture.rows[1].reason==WaterActorRowReason::Ready,"actual kinematic protected capture");
	PhysicsWorld world{{7}};Need(world.Create(PhysicsSettings::Defaults()),"actual fixed-clock world");const auto handle=world.Handle();const PhysicsFrameHandle frame{{1},handle.worldGeneration};
	JoltPhysicsBackend backend(ThreadPool::instance());Need(backend.Initialize().Succeeded(),"real Jolt init");PhysicsBackendWorldConfiguration configuration;configuration.world=handle;configuration.frame=frame;Need(backend.CreateWorld(configuration).Succeeded(),"real provider domain");
	struct ProviderScope {
		JoltPhysicsBackend& backend;PhysicsWorldHandle world;
		~ProviderScope(){(void)backend.DestroyWorld(world);(void)backend.Shutdown();}
	} providerScope{backend,handle};
	const auto shape=world.AllocateShape();PhysicsShapeRecipe shapeRecipe;shapeRecipe.kind=PhysicsShapeKind::Box;shapeRecipe.dimensions={shapeSize,shapeSize,shapeSize};PhysicsBackendStagingToken staging;Need(backend.CreateShape(handle,shape,shapeRecipe,staging).Succeeded()&&backend.CommitStaging(staging).Succeeded(),"native shared box");
	// This authored 90-degree yaw rounds below unit length. Jolt normalizes it
	// while preserving orientation, so actual translation must still qualify.
	const PhysicsQuaternion authoredYaw{0,.70710677f,0,.70710677f};
	std::vector<PhysicsStepParticipant> participants;std::vector<WaterPhysicsBodyIntent> intents;
	for(std::size_t i=0;i<3;++i){PhysicsBodyCreateRequest body;body.handle=world.AllocateBody();body.objectId=ids[i];body.objectGeneration=generations[i];body.componentGeneration=components[i];body.shape=shape;body.pose.position={i==2?3.f:-.5f,-.05f,i==1?.6f:0.f};if(i==0)body.pose.rotation=authoredYaw;body.motionType=PhysicsMotionType::Kinematic;body.mass=8;body.useGravity=false;body.allowSleeping=false;body.linearDamping=body.angularDamping=0;staging={};Need(backend.CreateBody(body,staging).Succeeded()&&backend.CommitStaging(staging).Succeeded(),"actual native kinematic body");participants.push_back({body.handle,body.objectId,body.objectGeneration,body.componentGeneration});intents.push_back({ids[i],generations[i],components[i],components[i],0,frame,false});}

	const auto firstPlan=world.PlanFixedSteps(1.01f/60);Need(firstPlan.requests.size()==1,"one actual initial provider step");std::vector<PhysicsKinematicCommandClaim> claims;
	for(std::size_t i=0;i<3;++i){PhysicsCommandMetadata metadata;metadata.effectiveTick=firstPlan.requests[0].tick;metadata.producerId=1;metadata.producerSequence=i+1;PhysicsPose target;target.position={i==2?3.25f:(subcell?.05f:0.f),-.05f,i==1?.6f:0.f};if(i==0)target.rotation=authoredYaw;const auto receipt=world.EnqueueCommand(PhysicsCommand::MakeKinematicTarget({handle,ids[i],generations[i],components[i]},target,world.Settings().fixedTimeStep,metadata));Need(receipt.accepted&&receipt.commandId,"real initial queued target ID");}
	for(const auto& command:world.MergeCommands(firstPlan.requests.back().tick).commands){Need(backend.ApplyCommand(command).Succeeded(),"real queued provider target");const auto source=std::find_if(participants.begin(),participants.end(),[&](const auto& p){return p.objectId==command.targetObjectId;});const auto& motion=std::get<PhysicsMotionPayload>(command.payload);claims.push_back({*source,frame,command.commandId,firstPlan.requests.back().tick,motion.pose,motion.duration});}
	const auto boundary=PrepareWaterBoundary({},{});Need(boundary.Succeeded(),"actual Pool boundary");auto pool=std::make_shared<WaterPreparedBody>();pool->identity={waterId,objects.GetSceneGeneration(),objects.getObjectLifetimeGeneration(waterObject),1};pool->componentGeneration=objects.getObjectComponentGeneration(waterObject);pool->transformRevision=objects.GetObjectTransformRevision(waterObject);pool->boundary=boundary.boundary;
	auto zero=std::make_shared<WaterSurfaceState>();zero->sceneGeneration=objects.GetSceneGeneration();zero->publicationRevision=1;zero->time={2,0,0};zero->bodies={pool};
	const auto mean=pool->boundary->waterlineOrigin;
	const auto makeStage=[&](std::shared_ptr<const WaterSurfaceState> base,const WaterPublication& captured,std::uint64_t generation,std::span<const PhysicsStepParticipant> actors,std::span<const WaterPhysicsBodyIntent> bodyIntents,std::span<const WaterRuntimeImpulseRequest> requests,WaterRuntimeContactPreparation contacts){
		WaterPhysicsGuard guard{base->sceneGeneration,base->time.epoch,1,generation};WaterPhysicsFrameBinding clock;clock.frame=frame;clock.world=handle;clock.providerTickOrigin=world.Timing().completedTick;clock.waterTickOrigin=base->time.tick;clock.fixedDeltaSeconds=world.Settings().fixedTimeStep;clock.waterDeltaSeconds=1.0/60;
		auto validity=std::make_shared<Validity>();validity->guard=guard;validity->capture=&capture;
		const auto stage=PrepareWaterRuntimeOwner(base,captured,guard,{&clock,1},bodyIntents,requests,validity,generation,{8,32,256,2048},{},Factory(actors,frame,handle,base->sceneGeneration),contacts);Need(stage.reason==WaterRuntimeOwnerReason::None,"actual runtime owner candidate");return stage;
	};
	const auto initial=makeStage(zero,{zero,{}},1,participants,intents,{},{});const auto first=Run(initial,firstPlan,world,backend,participants,claims);const auto firstAdoption=PrepareWaterRuntimeAdoption(initial,first,initial.guard);Need(firstAdoption.reason==WaterRuntimeOwnerReason::None,"actual first publication");const auto base=firstAdoption.publication.current;
	const auto allRecipes=std::make_shared<const std::vector<WaterNativeContactRecipe>>(CaptureWaterNativeContactRecipes(capture,intents));const auto prior=PrepareWaterNativeContactPublication(*allRecipes,*allRecipes,first,initial.guard,first->contactRoots);Need(prior&&prior->observedQualifiedSteps==3,"three real native source rows");std::size_t pending=0;for(const auto& row:prior->rows)pending+=row.preparedImpulses.size();Need(pending==4,"two wet sources emit, actual dry source emits none");
	auto controls=std::make_shared<WaterPoolDisturbanceControls>();controls->settings.cellSpacingMetres=spacing;const auto warmed=PrepareWaterPoolResources(*pool,controls);Need(warmed.reason==WaterRippleReason::None&&warmed.resources&&warmed.resources->grid&&warmed.resources->mesh,"actual prewarmed grid and cached refinement");
	if(subcell){
		WaterTime next=base->time;++next.tick;next.seconds+=1.0/60;
		const auto selected=SelectWaterContactImpulses(prior,*allRecipes,base,next,*pool,warmed.resources,nullptr,64);
		Need(selected.impulses.empty()&&selected.subcell.size()==4,"real small native contacts exclusively use conservative ingress");
		for(const auto& scatter:selected.subcell){
			double integral=0;glm::dvec2 moment{0};const auto& grid=*scatter->Grid();const double area=grid.cellSizeMetres.x*grid.cellSizeMetres.y;
			for(const auto& node:scatter->Nodes()){const auto point=grid.minimumMetres+(glm::dvec2{node.x,node.z}+glm::dvec2{.5})*grid.cellSizeMetres;integral+=area*node.velocityDelta;moment+=point*(area*node.velocityDelta);}
			const auto center=Scene::LocalizeWorldPosition(scatter->Impulse().position,grid.boundary->waterlineOrigin,8192);
			Need(center.Succeeded()&&std::abs(integral-scatter->IntegratedVelocityArea())<1e-16&&glm::length(moment/integral-glm::dvec2{center.offsetMetres.x,center.offsetMetres.z})<1e-12,"real native scatter preserves signed integral and centroid");
		}
	}
	WaterRuntimeContactPreparation contacts{allRecipes,prior,{warmed.resources}};
	WaterRuntimeImpulseRequest managed;managed.requestId=42;managed.componentGeneration=pool->componentGeneration;managed.transformRevision=pool->transformRevision;managed.resources=warmed.resources;managed.impulse.body=pool->identity;managed.impulse.sourceId=ids[0];managed.impulse.sequence=1;managed.impulse.epoch=2;managed.impulse.targetTick=2;managed.impulse.radiusMetres=.3;managed.impulse.velocityImpulseMetresPerSecond=.02;

	// Prewarm alone, or an actual zero-slot plan, grants no managed/native Applied receipt.
	const auto paused=makeStage(base,firstAdoption.publication,2,participants,intents,{&managed,1},contacts);const auto noPlan=world.PlanFixedSteps(0);Need(noPlan.requests.empty(),"actual no-step clock");const auto noOutput=Run(paused,noPlan,world,backend,participants,claims);const auto noAdoption=PrepareWaterRuntimeAdoption(paused,noOutput,paused.guard);Need(noAdoption.reason==WaterRuntimeOwnerReason::None&&noAdoption.receipts.empty()&&noAdoption.contactReceipts.empty()&&noAdoption.publication.current==base,"no-step exact frozen receipt/publication boundary");
	// Retire only one real provider body before the next Water admission.
	Need(backend.DestroyBody(participants[1].body).Succeeded()&&world.Release(participants[1].body),"actual provider retirement");PhysicsBackendBodyState retired;Need(!backend.ReadWaterBodyStates({&participants[1],1},{&retired,1}).Succeeded(),"retired provider read rejected");
	std::vector<PhysicsStepParticipant> current{participants[0],participants[2]};std::vector<WaterPhysicsBodyIntent> currentIntents{intents[0],intents[2]};std::vector<PhysicsKinematicCommandClaim> currentClaims;for(const auto& claim:claims)if(claim.participant.body!=participants[1].body)currentClaims.push_back(claim);
	contacts.recipes=std::make_shared<const std::vector<WaterNativeContactRecipe>>(CaptureWaterNativeContactRecipes(capture,currentIntents));
	const WaterTime target{2,2,2.0/60};const auto capped=SelectWaterContactImpulses(prior,*contacts.recipes,base,target,*pool,warmed.resources,nullptr,1);Need(capped.impulses.empty()&&std::any_of(capped.receipts.begin(),capped.receipts.end(),[](const auto& r){return r.status==WaterContactImpulseStatus::Capacity;}),"capacity rejects whole native wake pair");
	const auto noGrid=SelectWaterContactImpulses(prior,*contacts.recipes,base,target,*pool,{},nullptr,64);Need(noGrid.impulses.empty()&&std::any_of(noGrid.receipts.begin(),noGrid.receipts.end(),[](const auto& r){return r.status==WaterContactImpulseStatus::NoResources;}),"missing prewarm is diagnosed without lazy solver allocation");
	const auto stage=makeStage(base,firstAdoption.publication,3,current,currentIntents,{&managed,1},contacts);const auto secondPlan=world.PlanFixedSteps(world.Settings().fixedTimeStep);Need(secondPlan.requests.size()==1,"one actual consumer slot");const auto output=Run(stage,secondPlan,world,backend,current,currentClaims);const auto adopted=PrepareWaterRuntimeAdoption(stage,output,stage.guard);Need(adopted.reason==WaterRuntimeOwnerReason::None,"actual ripple target adopted after genuine provider closure");
	Need(adopted.receipts.size()==1&&adopted.receipts[0].requestId==42&&adopted.receipts[0].status==WaterRuntimeImpulseStatus::Applied,"managed identity and completion preserved under UUID/sequence collision");
	std::size_t applied=0,stale=0,dry=0;for(const auto& receipt:adopted.contactReceipts){if(receipt.status==WaterContactImpulseStatus::Applied){++applied;Need(receipt.source.objectId==ids[0]&&receipt.commandId&&receipt.providerTick==1&&receipt.preparedTarget==adopted.publication.current,"only live genuine prior source applied to exact target");}stale+=receipt.status==WaterContactImpulseStatus::StaleSource;dry+=receipt.status==WaterContactImpulseStatus::Dry;}
	Need(applied==2&&stale==1&&dry==1,"wet source, retired sibling and genuinely dry source remain independent");
	const auto root=adopted.publication.current;Need(root->disturbances.size()==1&&root->disturbances[0].frame&&!root->disturbances[0].frame->tiles.empty(),"real solver generated nonempty local wave field");const auto wave=root->disturbances[0].frame;
	const auto stamp=[&](WaterRippleIngressDomain domain,const UUID& source){const auto p=std::find_if(wave->sourceWatermarks.begin(),wave->sourceWatermarks.end(),[&](const auto& x){return x.domain==domain&&x.sourceId==source;});return p==wave->sourceWatermarks.end()?0ull:p->sequence;};
	Need(stamp(WaterRippleIngressDomain::Existing,ids[0])==1&&stamp(WaterRippleIngressDomain::Contact,ids[0])==2&&stamp(WaterRippleIngressDomain::Contact,ids[1])==0&&stamp(WaterRippleIngressDomain::Contact,ids[2])==0,"native domains preserve managed ordering and exclude retired/dry touches");
	const auto sample=SampleWaterSurface(*root,{});Need(sample.Succeeded()&&sample.sample&&sample.sample->surfacePosition.offsetMetres.y>0,"actual displaced surface witness");Need(pool->boundary->waterlineOrigin==mean&&root->bodies[0]==pool,"authored mean waterline and immutable geometry untouched");
	Scene::WorldPosition outside;outside.offsetMetres.x=3;const auto absent=SampleWaterSurface(*root,outside);Need(absent.Succeeded()&&!absent.sample,"dry source has no phantom eligible surface");
	Need(!stage.kernel->PrepareTick(base,target,{}),"duplicate old-root slot cannot replay native or managed ingress");auto missingRoot=std::make_shared<WaterPhysicsRuntimeOutput>(*output);missingRoot->contactRoots.clear();const auto noProof=PrepareWaterRuntimeAdoption(stage,missingRoot,stage.guard);Need(std::none_of(noProof.contactReceipts.begin(),noProof.contactReceipts.end(),[](const auto& r){return r.status==WaterContactImpulseStatus::Applied;}),"missing exact native target-owner join never reports Applied");
	// The next ordinary managed sequence is independent of Contact sequence 2.
	managed.requestId=43;managed.impulse.sequence=2;managed.impulse.targetTick=3;const auto nextStage=makeStage(root,adopted.publication,4,current,currentIntents,{&managed,1},contacts);const auto thirdPlan=world.PlanFixedSteps(world.Settings().fixedTimeStep);const auto third=Run(nextStage,thirdPlan,world,backend,current,currentClaims);const auto next=PrepareWaterRuntimeAdoption(nextStage,third,nextStage.guard);Need(next.reason==WaterRuntimeOwnerReason::None&&next.receipts.size()==1&&next.receipts[0].requestId==43&&next.receipts[0].status==WaterRuntimeImpulseStatus::Applied,"later managed sequence remains valid");Need(std::none_of(next.contactReceipts.begin(),next.contactReceipts.end(),[](const auto& r){return r.status==WaterContactImpulseStatus::Applied;}),"old native touch cannot replay on later root");
}
// Reuse the genuine ordinary provider fixture: only its physical box size
// and unchanged solver grid differ, so prepared and Applied stay separate.
void NextSlotZeroStepAndReplay(TestContext& context){RunNextSlotZeroStepAndReplay(context,.2f,.06,false);}
void NativeSubcellContactKeepsNextSlotAuthority(TestContext& context){RunNextSlotZeroStepAndReplay(context,.1f,.1,true);}

// Opaque native solver IDs below are not Jolt receipts. They isolate the two
// ingress domains while leaving the original public impulse packet unchanged.
void DomainIsolation(TestContext&)
{
	const auto boundary=PrepareWaterBoundary({},{});
	Need(boundary.Succeeded(),"real Pool boundary");
	WaterBodyIdentity body;body.objectId[0]=1;
	body.sceneGeneration=body.objectGeneration=body.authoredRevision=1;
	const auto seed=CreateWaterRippleField(body,boundary.boundary,{}, {2,1,1.0/60});
	Need(seed.Succeeded(),"real ripple initialization");
	WaterRippleImpulse managed;managed.body=body;managed.sourceId[0]=7;
	managed.sequence=1;managed.epoch=2;managed.targetTick=2;
	managed.radiusMetres=.3;managed.velocityImpulseMetresPerSecond=.02;
	auto contact=managed;
	const auto result=AdvanceWaterRipplesBatch(seed.current,{2,2,2.0/60},2,{{&managed,1},{&contact,1}});
	Need(result.Succeeded()&&result.current->sourceWatermarks.size()==2,
		"same UUID and sequence must be accepted independently in both domains");
	Need(seed.current->sourceWatermarks.empty(),"old immutable root remains untouched");
	auto later=managed;later.sequence=2;later.targetTick=3;
	const auto managedNext=AdvanceWaterRipples(result.current,{2,3,3.0/60},2,{&later,1});
	Need(managedNext.Succeeded(),"contact watermark cannot consume later managed sequence");
	const auto opaque=[](unsigned n){UUID id{};id[0]=0x80;id[14]=std::uint8_t(n>>8);id[15]=std::uint8_t(n);return id;};
	auto full=std::make_shared<WaterRippleFrame>(*seed.current);
	for(unsigned i=1;i<=256;++i)full->sourceWatermarks.push_back({opaque(i),1,WaterRippleIngressDomain::Existing});
	for(unsigned i=1;i<=64;++i)full->sourceWatermarks.push_back({opaque(i),1,WaterRippleIngressDomain::Contact});
	auto update=managed;update.sourceId=opaque(1);update.sequence=2;
	const auto atCap=AdvanceWaterRipples(full,{2,2,2.0/60},2,{&update,1});
	Need(atCap.Succeeded()&&atCap.current->sourceWatermarks.size()==320,
		"full contact domain cannot reduce the original managed capacity");
	Need(full->sourceWatermarks.front().sequence==1,"failed or successful advance cannot mutate prior root");
	update.sourceId=opaque(999);update.sequence=1;
	Need(AdvanceWaterRipples(full,{2,2,2.0/60},2,{&update,1}).reason==WaterRippleReason::InputBudget,
		"new managed source remains bounded by its own original cap");
	Need(AdvanceWaterRipplesBatch(full,{2,2,2.0/60},2,{{},{&update,1}}).reason==WaterRippleReason::InputBudget,
		"new contact source remains bounded by its own independent cap");
}
void RunRepeatedDisplacedContactSlots(TestContext&,bool catchup)
{
	struct TestScope {
		bool ownsPool=ThreadPool::instance().getThreadCount()==0;
		TestScope(){if(ownsPool)ThreadPool::instance().initialize(2);}
		~TestScope(){ObjectManager::instance().clear();if(ownsPool)ThreadPool::instance().shutdown();}
	} scope;
	ComponentRegistry::RegisterAllComponents();auto& objects=ObjectManager::instance();objects.clear();
	std::array<UUID,3> ids;std::array<PhysicsGeneration,3> generations,components;
	Scene::SceneMutationQueue mutations;auto author=Scene::TransactionalMutationBuilder("actual-contact-opt-in",Scene::TransactionOrigin::Test);
	for(std::size_t i=0;i<3;++i){const auto object=objects.createObject("NativeKinematicSource");ids[i]=objects.getUUID(object);objects.AddComponent<WaterInteractionComponent>(object);objects.AddComponent<RigidBodyComponent>(object);
		generations[i]=objects.getObjectLifetimeGeneration(object);components[i]=objects.getObjectComponentGeneration(object);
	}
	for(std::size_t i=0;i<3;++i){		author.ObserveObject(objects,ids[i]).UpdateComponentProperty(ids[i],std::string(WaterInteractionComponent::kComponentName),"surfaceContactEnabled",Reflection::Variant{true})
		.UpdateComponentProperty(ids[i],std::string(RigidBodyComponent::kComponentName),"motionType",Reflection::Variant{std::uint32_t(2)});}

	author.ObserveScene(objects);mutations.EnqueueTransaction(author.Build());const auto authorResult=mutations.Apply(objects,"actual contact opt-in protected flush");Need(authorResult.transactionResults.size()==1&&authorResult.transactionResults[0].status==Scene::TransactionStatus::Committed,"actual typed contact authoring transaction");

	for(std::size_t i=0;i<3;++i){const auto actor=objects.getObject(ids[i]);Need(bool(actor),"actual actor survives authoring flush");generations[i]=objects.getObjectLifetimeGeneration(*actor);components[i]=objects.getObjectComponentGeneration(*actor);}
	const auto waterObject=objects.createObject("ActualPoolOwner");objects.AddComponent<WaterBodyComponent>(waterObject);const auto waterId=objects.getUUID(waterObject);
	const auto capture=CaptureWaterActorAuthoring(objects);Need(capture.rows.size()==3&&capture.rows[0].reason==WaterActorRowReason::Ready&&capture.rows[1].reason==WaterActorRowReason::Ready,"actual kinematic protected capture");
	PhysicsWorld world{{7}};Need(world.Create(PhysicsSettings::Defaults()),"actual fixed-clock world");const auto handle=world.Handle();const PhysicsFrameHandle frame{{1},handle.worldGeneration};
	JoltPhysicsBackend backend(ThreadPool::instance());Need(backend.Initialize().Succeeded(),"real Jolt init");PhysicsBackendWorldConfiguration configuration;configuration.world=handle;configuration.frame=frame;Need(backend.CreateWorld(configuration).Succeeded(),"real provider domain");
	struct ProviderScope {
		JoltPhysicsBackend& backend;PhysicsWorldHandle world;
		~ProviderScope(){(void)backend.DestroyWorld(world);(void)backend.Shutdown();}
	} providerScope{backend,handle};
	const auto shape=world.AllocateShape();PhysicsShapeRecipe shapeRecipe;shapeRecipe.kind=PhysicsShapeKind::Box;shapeRecipe.dimensions={.2f,.2f,.2f};PhysicsBackendStagingToken staging;Need(backend.CreateShape(handle,shape,shapeRecipe,staging).Succeeded()&&backend.CommitStaging(staging).Succeeded(),"native shared box");
	std::vector<PhysicsStepParticipant> participants;std::vector<WaterPhysicsBodyIntent> intents;
	for(std::size_t i=0;i<3;++i){PhysicsBodyCreateRequest body;body.handle=world.AllocateBody();body.objectId=ids[i];body.objectGeneration=generations[i];body.componentGeneration=components[i];body.shape=shape;body.pose.position={i==2?3.f:-.5f,-.05f,i==1?.6f:0.f};body.motionType=PhysicsMotionType::Kinematic;body.mass=8;body.useGravity=false;body.allowSleeping=false;body.linearDamping=body.angularDamping=0;staging={};Need(backend.CreateBody(body,staging).Succeeded()&&backend.CommitStaging(staging).Succeeded(),"actual native kinematic body");participants.push_back({body.handle,body.objectId,body.objectGeneration,body.componentGeneration});intents.push_back({ids[i],generations[i],components[i],components[i],0,frame,false});}

	const auto firstPlan=world.PlanFixedSteps(1.01f/60);Need(firstPlan.requests.size()==1,"one actual initial provider step");std::vector<PhysicsKinematicCommandClaim> claims;
	for(std::size_t i=0;i<3;++i){PhysicsCommandMetadata metadata;metadata.effectiveTick=firstPlan.requests[0].tick;metadata.producerId=1;metadata.producerSequence=i+1;PhysicsPose target;target.position={i==2?3.25f:0.f,-.05f,i==1?.6f:0.f};const auto receipt=world.EnqueueCommand(PhysicsCommand::MakeKinematicTarget({handle,ids[i],generations[i],components[i]},target,world.Settings().fixedTimeStep,metadata));Need(receipt.accepted&&receipt.commandId,"real initial queued target ID");}
	for(const auto& command:world.MergeCommands(firstPlan.requests.back().tick).commands){Need(backend.ApplyCommand(command).Succeeded(),"real queued provider target");const auto source=std::find_if(participants.begin(),participants.end(),[&](const auto& p){return p.objectId==command.targetObjectId;});const auto& motion=std::get<PhysicsMotionPayload>(command.payload);claims.push_back({*source,frame,command.commandId,firstPlan.requests.back().tick,motion.pose,motion.duration});}
	const auto boundary=PrepareWaterBoundary({},{});Need(boundary.Succeeded(),"actual Pool boundary");auto pool=std::make_shared<WaterPreparedBody>();pool->identity={waterId,objects.GetSceneGeneration(),objects.getObjectLifetimeGeneration(waterObject),1};pool->componentGeneration=objects.getObjectComponentGeneration(waterObject);pool->transformRevision=objects.GetObjectTransformRevision(waterObject);pool->boundary=boundary.boundary;
	auto zero=std::make_shared<WaterSurfaceState>();zero->sceneGeneration=objects.GetSceneGeneration();zero->publicationRevision=1;zero->time={2,0,0};zero->bodies={pool};
	const auto mean=pool->boundary->waterlineOrigin;
	const auto makeStage=[&](std::shared_ptr<const WaterSurfaceState> base,const WaterPublication& captured,std::uint64_t generation,std::span<const PhysicsStepParticipant> actors,std::span<const WaterPhysicsBodyIntent> bodyIntents,std::span<const WaterRuntimeImpulseRequest> requests,WaterRuntimeContactPreparation contacts){
		WaterPhysicsGuard guard{base->sceneGeneration,base->time.epoch,1,generation};WaterPhysicsFrameBinding clock;clock.frame=frame;clock.world=handle;clock.providerTickOrigin=world.Timing().completedTick;clock.waterTickOrigin=base->time.tick;clock.fixedDeltaSeconds=world.Settings().fixedTimeStep;clock.waterDeltaSeconds=1.0/60;
		auto validity=std::make_shared<Validity>();validity->guard=guard;validity->capture=&capture;
		const auto stage=PrepareWaterRuntimeOwner(base,captured,guard,{&clock,1},bodyIntents,requests,validity,generation,{8,32,256,2048},{},Factory(actors,frame,handle,base->sceneGeneration),contacts);Need(stage.reason==WaterRuntimeOwnerReason::None,"actual runtime owner candidate");return stage;
	};
	const auto initial=makeStage(zero,{zero,{}},1,participants,intents,{},{});const auto first=Run(initial,firstPlan,world,backend,participants,claims);const auto firstAdoption=PrepareWaterRuntimeAdoption(initial,first,initial.guard);Need(firstAdoption.reason==WaterRuntimeOwnerReason::None,"actual first publication");const auto base=firstAdoption.publication.current;
	const auto allRecipes=std::make_shared<const std::vector<WaterNativeContactRecipe>>(CaptureWaterNativeContactRecipes(capture,intents));const auto prior=PrepareWaterNativeContactPublication(*allRecipes,*allRecipes,first,initial.guard,first->contactRoots);Need(prior&&prior->observedQualifiedSteps==3,"three real native source rows");std::size_t pending=0;for(const auto& row:prior->rows)pending+=row.preparedImpulses.size();Need(pending==4,"two wet sources emit, actual dry source emits none");
	auto controls=std::make_shared<WaterPoolDisturbanceControls>();controls->settings.cellSpacingMetres=.06;const auto warmed=PrepareWaterPoolResources(*pool,controls);Need(warmed.reason==WaterRippleReason::None&&warmed.resources&&warmed.resources->grid&&warmed.resources->mesh,"actual prewarmed grid and cached refinement");
	WaterRuntimeContactPreparation contacts{allRecipes,prior,{warmed.resources}};
	WaterRuntimeImpulseRequest managed;managed.requestId=42;managed.componentGeneration=pool->componentGeneration;managed.transformRevision=pool->transformRevision;managed.resources=warmed.resources;managed.impulse.body=pool->identity;managed.impulse.sourceId=ids[0];managed.impulse.sequence=1;managed.impulse.epoch=2;managed.impulse.targetTick=2;managed.impulse.radiusMetres=.3;managed.impulse.velocityImpulseMetresPerSecond=.02;

	// Prewarm alone, or an actual zero-slot plan, grants no managed/native Applied receipt.
	const auto paused=makeStage(base,firstAdoption.publication,2,participants,intents,{&managed,1},contacts);const auto noPlan=world.PlanFixedSteps(0);Need(noPlan.requests.empty(),"actual no-step clock");const auto noOutput=Run(paused,noPlan,world,backend,participants,claims);const auto noAdoption=PrepareWaterRuntimeAdoption(paused,noOutput,paused.guard);Need(noAdoption.reason==WaterRuntimeOwnerReason::None&&noAdoption.receipts.empty()&&noAdoption.contactReceipts.empty()&&noAdoption.publication.current==base,"no-step exact frozen receipt/publication boundary");
	// Retire only one real provider body before the next Water admission.
	Need(backend.DestroyBody(participants[1].body).Succeeded()&&world.Release(participants[1].body),"actual provider retirement");PhysicsBackendBodyState retired;Need(!backend.ReadWaterBodyStates({&participants[1],1},{&retired,1}).Succeeded(),"retired provider read rejected");
	std::vector<PhysicsStepParticipant> current{participants[0],participants[2]};std::vector<WaterPhysicsBodyIntent> currentIntents{intents[0],intents[2]};std::vector<PhysicsKinematicCommandClaim> currentClaims;for(const auto& claim:claims)if(claim.participant.body!=participants[1].body)currentClaims.push_back(claim);
	contacts.recipes=std::make_shared<const std::vector<WaterNativeContactRecipe>>(CaptureWaterNativeContactRecipes(capture,currentIntents));
	const WaterTime target{2,2,2.0/60};const auto capped=SelectWaterContactImpulses(prior,*contacts.recipes,base,target,*pool,warmed.resources,nullptr,1);Need(capped.impulses.empty()&&std::any_of(capped.receipts.begin(),capped.receipts.end(),[](const auto& r){return r.status==WaterContactImpulseStatus::Capacity;}),"capacity rejects whole native wake pair");
	const auto noGrid=SelectWaterContactImpulses(prior,*contacts.recipes,base,target,*pool,{},nullptr,64);Need(noGrid.impulses.empty()&&std::any_of(noGrid.receipts.begin(),noGrid.receipts.end(),[](const auto& r){return r.status==WaterContactImpulseStatus::NoResources;}),"missing prewarm is diagnosed without lazy solver allocation");
	const auto moveFor=[&](const PhysicsFixedStepPlan& plan,float x){
		std::vector<PhysicsKinematicCommandClaim> commands;
		for(std::size_t i=0;i<current.size();++i){
			PhysicsCommandMetadata metadata;metadata.effectiveTick=plan.requests[0].tick;metadata.producerId=2;metadata.producerSequence=plan.requests[0].tick*10+i+1;
			PhysicsPose pose;pose.position={i==1?3.25f:x,-.05f,0};
			// The catch-up variant turns the wet actor on the live displaced Pool.
			if(catchup&&i==0&&plan.requests[0].tick>2){
				const float halfYaw=.025f*float(plan.requests[0].tick-2);
				pose.rotation={0,std::sin(halfYaw),0,std::cos(halfYaw)};
			}
			const auto queued=world.EnqueueCommand(PhysicsCommand::MakeKinematicTarget({handle,current[i].objectId,current[i].objectGeneration,current[i].componentGeneration},pose,world.Settings().fixedTimeStep,metadata));
			Need(queued.accepted&&queued.commandId,"real subsequent queued target");
		}
		for(const auto& command:world.MergeCommands(plan.requests[0].tick).commands){
			Need(backend.ApplyCommand(command).Succeeded(),"actual subsequent native target");
			const auto actor=std::find_if(current.begin(),current.end(),[&](const auto& actor){return actor.objectId==command.targetObjectId;});
			Need(actor!=current.end(),"actual queued actor scope");
			const auto& payload=std::get<PhysicsMotionPayload>(command.payload);
			commands.push_back({*actor,frame,command.commandId,plan.requests[0].tick,payload.pose,payload.duration});
		}
		return commands;
	};
	const auto stage=makeStage(base,firstAdoption.publication,3,current,currentIntents,{&managed,1},contacts);const auto secondPlan=world.PlanFixedSteps(world.Settings().fixedTimeStep);Need(secondPlan.requests.size()==1,"one actual consumer slot");const auto secondClaims=moveFor(secondPlan,.2f);const auto output=Run(stage,secondPlan,world,backend,current,secondClaims);const auto adopted=PrepareWaterRuntimeAdoption(stage,output,stage.guard);Need(adopted.reason==WaterRuntimeOwnerReason::None,"actual ripple target adopted after genuine provider closure");
	Need(adopted.receipts.size()==1&&adopted.receipts[0].requestId==42&&adopted.receipts[0].status==WaterRuntimeImpulseStatus::Applied,"managed identity and completion preserved under UUID/sequence collision");
	std::size_t applied=0,stale=0,dry=0;for(const auto& receipt:adopted.contactReceipts){if(receipt.status==WaterContactImpulseStatus::Applied){++applied;Need(receipt.source.objectId==ids[0]&&receipt.commandId&&receipt.providerTick==1&&receipt.preparedTarget==adopted.publication.current,"only live genuine prior source applied to exact target");}stale+=receipt.status==WaterContactImpulseStatus::StaleSource;dry+=receipt.status==WaterContactImpulseStatus::Dry;}
	Need(applied==2&&stale==1&&dry==1,"wet source, retired sibling and genuinely dry source remain independent");
	const auto root=adopted.publication.current;Need(root->disturbances.size()==1&&root->disturbances[0].frame&&!root->disturbances[0].frame->tiles.empty(),"real solver generated nonempty local wave field");const auto wave=root->disturbances[0].frame;
	const auto stamp=[&](WaterRippleIngressDomain domain,const UUID& source){const auto p=std::find_if(wave->sourceWatermarks.begin(),wave->sourceWatermarks.end(),[&](const auto& x){return x.domain==domain&&x.sourceId==source;});return p==wave->sourceWatermarks.end()?0ull:p->sequence;};
	Need(stamp(WaterRippleIngressDomain::Existing,ids[0])==1&&stamp(WaterRippleIngressDomain::Contact,ids[0])==2&&stamp(WaterRippleIngressDomain::Contact,ids[1])==0&&stamp(WaterRippleIngressDomain::Contact,ids[2])==0,"native domains preserve managed ordering and exclude retired/dry touches");
	const auto sample=SampleWaterSurface(*root,{});Need(sample.Succeeded()&&sample.sample&&sample.sample->surfacePosition.offsetMetres.y>0,"actual displaced surface witness");Need(pool->boundary->waterlineOrigin==mean&&root->bodies[0]==pool,"authored mean waterline and immutable geometry untouched");
	Scene::WorldPosition outside;outside.offsetMetres.x=3;const auto absent=SampleWaterSurface(*root,outside);Need(absent.Succeeded()&&!absent.sample,"dry source has no phantom eligible surface");
	Need(!stage.kernel->PrepareTick(base,target,{}),"duplicate old-root slot cannot replay native or managed ingress");auto missingRoot=std::make_shared<WaterPhysicsRuntimeOutput>(*output);missingRoot->contactRoots.clear();const auto noProof=PrepareWaterRuntimeAdoption(stage,missingRoot,stage.guard);Need(std::none_of(noProof.contactReceipts.begin(),noProof.contactReceipts.end(),[](const auto& r){return r.status==WaterContactImpulseStatus::Applied;}),"missing exact native target-owner join never reports Applied");
	// The completed current root contains the first actual wake. A fresh queued
	// translation must qualify against that exact frozen displaced sampler.
	const auto secondContacts=PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,output,stage.guard,output->contactRoots,prior);
	Need(secondContacts&&secondContacts->observedQualifiedSteps==2,"both surviving genuine trajectories qualify on displaced Pool");
	const auto secondActor=std::find_if(secondContacts->rows.begin(),secondContacts->rows.end(),[&](const auto& row){return row.recipe.source.objectId==ids[0];});
	Need(secondActor!=secondContacts->rows.end()&&secondActor->status==WaterNativeContactStatus::Observed&&secondActor->nextSequence>3,"continuous wet actor retains monotonic wake sequence");
	contacts.prior=secondContacts;
	managed.requestId=43;managed.impulse.sequence=2;managed.impulse.targetTick=3;
	const auto nextStage=makeStage(root,adopted.publication,4,current,currentIntents,{&managed,1},contacts);
	if(catchup){
		// Queue a genuine per-slot target on the ordinary provider path. Earlier
		// completed groups must affect their immediate next Water tick even when
		// three logical ticks share this one display-frame input.
		const auto plan=world.PlanFixedSteps(world.Settings().fixedTimeStep*3.01f);Need(plan.requests.size()==3,"three genuine catch-up slots");
		const auto update=[&](const PhysicsFixedStepRequest& request){PhysicsFixedStepPlan one;one.requests={request};return moveFor(one,.2f+.1f*float(request.tick-2));};
		const auto output=Run(nextStage,plan,world,backend,current,{},update);
		const auto adoption=PrepareWaterRuntimeAdoption(nextStage,output,nextStage.guard);
		Need(adoption.reason==WaterRuntimeOwnerReason::None&&output->actualProviderSteps==3,"actual three-slot provider completion adopted");
		for(std::uint64_t tick=3;tick<=5;++tick)Need(std::count_if(adoption.contactReceipts.begin(),adoption.contactReceipts.end(),[&](const auto& receipt){return receipt.status==WaterContactImpulseStatus::Applied&&receipt.targetTime.tick==tick&&receipt.source.objectId==ids[0];})==2,"each actual completed wake is consumed exactly by its next slot");
		const auto prefix=nextStage.kernel->PreparedContactPublication();Need(prefix&&prefix->surface==output->contactRoots[1]&&prefix->completed.size()==2,"prefix ends at actual penultimate completed root");
		const auto tail=PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,output,nextStage.guard,output->contactRoots,prefix);
		Need(tail&&tail->surface==adoption.publication.current&&tail->observedQualifiedSteps>=3,"tail preserves all three genuinely qualified wet groups");
		const auto full=PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,output,nextStage.guard,output->contactRoots,secondContacts);
		Need(full&&full->rows.size()==tail->rows.size()&&full->observedQualifiedSteps==tail->observedQualifiedSteps,"independent full reduction has exact qualified-group count parity");
		for(std::size_t i=0;i<tail->rows.size();++i){Need(tail->rows[i].nextSequence==full->rows[i].nextSequence&&tail->rows[i].observedMarks.size()==full->rows[i].observedMarks.size(),"prefix continuation cannot duplicate sequence or optical marks");for(const auto& impulse:tail->rows[i].preparedImpulses)Need(impulse.targetTick==6,"only actual final group remains pending next launch");}
		const auto visualRow=std::find_if(tail->rows.begin(),tail->rows.end(),[&](const auto& row){return row.recipe.source.objectId==ids[0];});
		Need(visualRow!=tail->rows.end()&&visualRow->status==WaterNativeContactStatus::Observed&&visualRow->trajectory&&visualRow->trajectory->request.tick==5&&visualRow->observedMarks.size()==6&&visualRow->observedContexts.size()==3,"all three genuine wet groups retain final provider and optical contexts");
		Need(visualRow->trajectory->pre.pose.rotation!=visualRow->trajectory->post.pose.rotation
			&&std::all_of(visualRow->observedMarks.begin(),visualRow->observedMarks.end(),[](const auto& mark){return mark.kind==InteractionMarkKind::Wake;}),
			"the actual native turn continues Wake without inventing splash crossings");
		const auto firstContext=FindWaterNativeContactMarkContext(*visualRow,visualRow->observedMarks.front());
		Need(firstContext&&firstContext->water==output->contactRoots.front()&&firstContext->step.providerTick==3,"earliest marks retain actual Water root and provider context");
		Need(visualRow->pointStates.front()->current!=firstContext&&visualRow->pointStates.front()->previous!=firstContext,"regression reaches beyond the old two-context window");
		auto forged=std::make_shared<WaterNativeContactPublication>(*prefix);forged->completed[0]=std::make_shared<const WaterPhysicsStepCompletion>(*forged->completed[0]);
		Need(!PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,output,nextStage.guard,output->contactRoots,forged),"copied completion cannot impersonate an already reduced exact prefix");
		return;
	}

	const auto thirdPlan=world.PlanFixedSteps(world.Settings().fixedTimeStep);const auto thirdClaims=moveFor(thirdPlan,.4f);
	const auto third=Run(nextStage,thirdPlan,world,backend,current,thirdClaims);
	const auto next=PrepareWaterRuntimeAdoption(nextStage,third,nextStage.guard);
	Need(next.reason==WaterRuntimeOwnerReason::None&&next.receipts.size()==1&&next.receipts[0].requestId==43&&next.receipts[0].status==WaterRuntimeImpulseStatus::Applied,"managed sequence remains independent during repeated wake");
	Need(std::count_if(next.contactReceipts.begin(),next.contactReceipts.end(),[](const auto& receipt){return receipt.status==WaterContactImpulseStatus::Applied;})==2,"second consecutive wake applies on its genuine next slot");
	const auto thirdContacts=PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,third,nextStage.guard,third->contactRoots,secondContacts);
	Need(thirdContacts&&thirdContacts->observedQualifiedSteps>=1,"third actual queued translation retains displaced contact continuity");
	const auto thirdActor=std::find_if(thirdContacts->rows.begin(),thirdContacts->rows.end(),[&](const auto& row){return row.recipe.source.objectId==ids[0];});
	Need(thirdActor!=thirdContacts->rows.end()&&thirdActor->status==WaterNativeContactStatus::Observed&&thirdActor->nextSequence>secondActor->nextSequence,"exact wet actor, not merely a dry sibling, proves repeated qualification");
	// A real step with no accepted target is a proof gap, never an invented
	// straight trajectory. It must drop only physical contact history, not IDs.
	contacts.prior=thirdContacts;
	const auto gapStage=makeStage(next.publication.current,next.publication,5,current,currentIntents,{},contacts);
	const auto gapPlan=world.PlanFixedSteps(world.Settings().fixedTimeStep);
	const auto gap=Run(gapStage,gapPlan,world,backend,current,{});
	const auto gapAdoption=PrepareWaterRuntimeAdoption(gapStage,gap,gapStage.guard);
	Need(gapAdoption.reason==WaterRuntimeOwnerReason::None,"real no-target provider step still closes its Water slot");
	const auto gapContacts=PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,gap,gapStage.guard,gap->contactRoots,thirdContacts);
	Need(gapContacts&&gapContacts->observedQualifiedSteps==0,"no target does not manufacture continuous coverage");
	for(const auto& row:gapContacts->rows){const auto old=std::find_if(thirdContacts->rows.begin(),thirdContacts->rows.end(),[&](const auto& old){return old.recipe==row.recipe;});Need(!row.trajectory&&std::all_of(row.pointStates.begin(),row.pointStates.end(),[](const auto& p){return !p;})&&old!=thirdContacts->rows.end()&&row.nextSequence==old->nextSequence,"gap retires hysteresis but preserves actor sequence");}
	contacts.prior=gapContacts;
	const auto resumeStage=makeStage(gapAdoption.publication.current,gapAdoption.publication,6,current,currentIntents,{},contacts);
	const auto resumePlan=world.PlanFixedSteps(world.Settings().fixedTimeStep);const auto resumeClaims=moveFor(resumePlan,.7f);
	const auto resumed=Run(resumeStage,resumePlan,world,backend,current,resumeClaims);
	const auto resumedContacts=PrepareWaterNativeContactPublication(*contacts.recipes,*contacts.recipes,resumed,resumeStage.guard,resumed->contactRoots,gapContacts);
	Need(resumedContacts&&resumedContacts->observedQualifiedSteps>=1,"actual accepted post-gap target reseeds against current displaced root");
	const auto resumedActor=std::find_if(resumedContacts->rows.begin(),resumedContacts->rows.end(),[&](const auto& row){return row.recipe.source.objectId==ids[0];});
	Need(resumedActor!=resumedContacts->rows.end()&&resumedActor->status==WaterNativeContactStatus::Observed&&resumedActor->preparedImpulses.size()==2&&resumedActor->nextSequence>thirdActor->nextSequence,"exact wet actor resumes monotonic wake after real proof gap");
	for(const auto& row:resumedContacts->rows)for(const auto& point:row.pointStates)if(point&&point->current)
		Need(std::none_of(point->current->contact.events.begin(),point->current->contact.events.end(),[](const auto& event){return event.transition==ContactDraft::Transition::Entry&&event.fraction==0;}),"reseed cannot emit phantom Entry at t=0");
}

// Exercise the same contact slot sequence with and without substep catch-up.
void RepeatedDisplacedContactSlots(TestContext& context){RunRepeatedDisplacedContactSlots(context,false);}
void MultiSlotDisplacedContactCatchup(TestContext& context){RunRepeatedDisplacedContactSlots(context,true);}

// Mathematical segment certification is not a claim of Dynamic/native motion.
std::shared_ptr<WaterSurfaceState> ContractPool(std::uint64_t tick=1,bool hole=false)
{
	WaterBoundaryInput input;if(hole)input.cutouts={{{{-.2,-.2},{.2,-.2},{.2,.2},{-.2,.2}}}};
	const auto geometry=PrepareWaterBoundary(input,{});Need(geometry.Succeeded(),"actual finite contract Pool");
	auto body=std::make_shared<WaterPreparedBody>();body->identity={{1},1,1,1};body->componentGeneration=body->transformRevision=1;body->boundary=geometry.boundary;
	auto root=std::make_shared<WaterSurfaceState>();root->sceneGeneration=1;root->publicationRevision=tick;root->time={7,tick,double(tick)/60};root->bodies={body};return root;
}
ContactDraft::SourceKey ContractSource(){return {{2},1,1,1};}
std::shared_ptr<const WaterInteractionContactFrame> CertifiedContractFrame(std::shared_ptr<const WaterSurfaceState> root,
	const ContactDraft::History& prior,glm::dvec3 from,glm::dvec3 to,double elapsed,double half=.1)
{
	const auto origin=root->bodies[0]->boundary->waterlineOrigin;
	const auto a=Scene::ApplyWorldDelta(origin,{{},from}),b=Scene::ApplyWorldDelta(origin,{{},to});
	Need(a.Succeeded()&&b.Succeeded(),"canonical segment endpoints");
	const auto certificate=SweepWaterStillPoolLinearPath(*root->bodies[0]->boundary,{a.position,b.position,half,128});
	Need(certificate.reason==WaterPoolSweepReason::Complete,"actual exhaustive mathematical segment certificate");
	std::vector<double> fractions{0,1};for(const auto& interval:certificate.intervals)fractions.push_back((interval.begin+interval.end)*.5);
	std::sort(fractions.begin(),fractions.end());fractions.erase(std::unique(fractions.begin(),fractions.end()),fractions.end());
	std::vector<ContactDraft::Probe> probes;for(double fraction:fractions){
		const auto point=Scene::ApplyWorldDelta(origin,{{},from+(to-from)*fraction});Need(point.Succeeded(),"canonical certified probe");
		probes.push_back({point.position,(to-from)/elapsed,fraction,half});
	}
	const ContactDraft::StepKey step{{{7},1},{{1},1},root->time.tick,root->time.epoch,root->time.tick};
	auto result=PrepareWaterInteractionContact(root,ContractSource(),ContractSource(),step,prior,probes,true);
	Need(bool(result),"real ContactDraft and reducer frame from complete certificate");return result;
}
WaterTime ContractTarget(const WaterSurfaceState& root,double elapsed){return {root.time.epoch,root.time.tick+1,root.time.seconds+elapsed};}
void MultiPointWakeUsesItsEmittingSample(TestContext&)
{
	using namespace Renderer::Vulkan;
	const auto water=ContractPool();
	const auto source=ContractSource();
	ContactDraft::History wet{source,water->bodies[0]->identity,1,true};
	constexpr double dt=1./60;
	// Both points are submerged and translate together. Their vertical fluid-
	// relative velocities differ, as they can over a live ripple field.
	const std::array points{
		CertifiedContractFrame(water,wet,{0,.04,-.20},{.02,.04,-.20},dt),
		CertifiedContractFrame(water,wet,{0,.05,.20},{.02,.04,.20},dt)};
	Need(points[0]->contact.observations.back().relativeToFluid!=points[1]->contact.observations.back().relativeToFluid,"same-tick samples have distinct native inputs");
	auto contacts=std::make_shared<WaterNativeContactPublication>();
	contacts->surface=water;
	contacts->guard.sceneGeneration=water->sceneGeneration;
	contacts->guard.waterEpoch=water->time.epoch;
	contacts->inputGeneration=1;
	auto schedule=std::make_shared<WaterPhysicsSchedule>();
	schedule->guard=contacts->guard;
	contacts->schedule=schedule;
	auto& row=contacts->rows.emplace_back();
	row.recipe.source=source;
	row.recipe.rigidComponentGeneration=1;
	row.recipe.frame=points[0]->step.frame;
	row.status=WaterNativeContactStatus::Observed;
	for(const auto& point:points){
		auto seed=std::make_shared<WaterInteractionState>();
		seed->nextSequence=row.nextSequence;
		const auto reduction=ReduceWaterInteraction(seed,point,source,dt,ContractTarget(*water,dt));
		Need(reduction.reason==InteractionReason::None&&reduction.marks.size()==2,"each exact point reduction emits one pair");
		row.observedContexts.push_back({row.nextSequence,reduction.state->nextSequence,point});
		row.nextSequence=reduction.state->nextSequence;
		row.observedMarks.insert(row.observedMarks.end(),reduction.marks.begin(),reduction.marks.end());
		row.pointStates.push_back(reduction.state);
	}
	// Detached receipt tests the renderer's matching rules. The catch-up sibling
	// above separately checks retained context ranges from an actual provider run.
	auto done=std::make_shared<WaterPhysicsStepCompletion>();
	done->token.frame=row.recipe.frame;
	done->token.request.world=points[0]->step.world;
	done->token.request.tick=points[0]->step.providerTick;
	done->token.request.deltaTime=static_cast<float>(dt);
	done->token.waterTime=water->time;
	auto& proof=done->kinematic.emplace_back();
	proof.completed=proof.targetAccepted=true;
	proof.nativeAuthoritySerial=proof.commandId=1;
	proof.status=PhysicsKinematicTrajectoryStatus::Completed;
	proof.participant.objectId=source.objectId;
	proof.participant.objectGeneration=proof.participant.componentGeneration=1;
	proof.frame=done->token.frame;
	proof.request.world=done->token.request.world;
	proof.request.tick=done->token.request.tick;
	proof.request.deltaTime=done->token.request.deltaTime;
	contacts->completed={done};
	auto actors=std::make_shared<WaterActorPublication>();
	actors->contacts=contacts;
	actors->contactInputGeneration=contacts->inputGeneration;
	actors->surfaceRevision=water->publicationRevision;
	actors->time=water->time;
	const auto visual=PrepareWaterContactVisualState(water,actors,{});
	Need(visual.reason==WaterContactVisualReason::Ready&&visual.state&&visual.state->unverifiedMarks==0&&visual.state->events.size()==4,"unrelated points cannot suppress all four visible wake marks");
	for(const auto& event:visual.state->events){
		const auto& expected=points[(event->mark.sequence-1)/2];
		Need(event->contactOwner==expected&&event->relativeFluidVelocity==expected->contact.observations.back().relativeToFluid,"each retained mark uses the exact point response");
	}
	auto missing=row.observedMarks.front();
	missing.sequence=row.nextSequence;
	Need(!FindWaterNativeContactMarkContext(row,missing),"missing mark sequences cannot borrow a different point's owner");
}
void CertifiedWetMotionHasNoDuplicateTransitionsAndStopsAtRest(TestContext&)
{
	constexpr double dt=1./60;std::shared_ptr<const WaterInteractionState> state;ContactDraft::History history;
	auto first=ContractPool();history.source=ContractSource();history.body=first->bodies[0]->identity;history.bodyComponentGeneration=1;history.contacting=true;
	for(unsigned i=0;i<20;++i){
		auto root=ContractPool(i+1);const double x=-.4+.02*i;auto frame=CertifiedContractFrame(root,history,{x,.05,0},{x+.02,.05,0},dt);
		Need(frame->contact.events.empty()&&frame->contact.next.contacting,"continuous wet skim has no extra Entry or Exit");
		auto result=ReduceWaterInteraction(state,frame,ContractSource(),dt,ContractTarget(*root,dt));
		Need(result.reason==InteractionReason::None&&result.state&&result.marks.size()==2&&result.impulses.size()==2,"moving wet source has one actual lateral wake pair");
		Need(std::all_of(result.marks.begin(),result.marks.end(),[](const auto& mark){return mark.kind==InteractionMarkKind::Wake;}),"no splash from steady horizontal contact");
		state=result.state;history=frame->contact.next;
	}
	const auto retained=state;const auto sequence=state->nextSequence;
	for(unsigned i=0;i<16;++i){
		auto root=ContractPool(i+21);auto frame=CertifiedContractFrame(root,history,{0,.05,0},{0,.05,0},dt);
		Need(frame->contact.events.empty()&&frame->contact.next.contacting,"stationary wet hold has no transition");
		auto result=ReduceWaterInteraction(state,frame,ContractSource(),dt,ContractTarget(*root,dt));
		Need(result.reason==InteractionReason::None&&result.marks.empty()&&result.impulses.empty(),"rest creates zero wake marks or impulses");
		Need(result.state->nextSequence==sequence,"rest consumes no emission sequence");
		state=result.state;history=frame->contact.next;
	}
	Need(retained->nextSequence==sequence&&retained->current->step.providerTick==20,"later rest cannot mutate retained moving owner");
}
double CopiedPrestateForceY(double downwardSpeed,double bodyHeight=-.02,double sampleOffsetY=0)
{
	using namespace Physics;using namespace Physics::Backend;
	auto root=ContractPool();WaterRigidActorBinding actor;actor.participant={{{7},1,0,1},{2},1,1};actor.frame={{1},1};actor.sceneGeneration=actor.interactionGeneration=1;actor.forcesEnabled=true;
	actor.localSamplePoints={{0,sampleOffsetY,0}};
	WaterRigidForceSettings settings;settings.linearDragNewtonsPerMetrePerSecond=2;
	auto prepared=PrepareWaterRigidActorObserver(actor,actor,settings);Need(prepared.reason==WaterRigidObserverReason::Ready&&bool(prepared.observer),"actual copied-prestate force callback");
	WaterPhysicsDispatch dispatch;dispatch.water=root;dispatch.token.scheduleId=1;dispatch.token.frame=actor.frame;dispatch.token.request={{{7},1},1,.02f,0,false};dispatch.token.waterTime=root->time;
	Need(prepared.observer->Bind(dispatch),"exact fixture Water/force token");
	PhysicsBackendBodyState body;body.handle=actor.participant.body;body.objectId={2};body.objectGeneration=body.componentGeneration=1;body.pose.position={0,float(bodyHeight),0};
	body.linearVelocity={0,float(-downwardSpeed),0};body.mass=1;body.motionType=PhysicsMotionType::Dynamic;
	body.fields=PhysicsBodyStateFieldMask::Pose|PhysicsBodyStateFieldMask::LinearVelocity|PhysicsBodyStateFieldMask::AngularVelocity|PhysicsBodyStateFieldMask::Mass;
	body.waterForcesSupported=body.waterCenterOfMassValid=body.waterVolumeValid=true;body.waterCenterOfMassPosition=body.pose.position;body.waterDisplacedVolumeCubicMetres=.008f;
	body.waterColliderMinYMetres=float(bodyHeight-.05);body.waterColliderMaxYMetres=float(bodyHeight+.05);
	std::array<PhysicsStepForceAtPoint,1> forces;std::size_t count=0;
	Need(prepared.observer->Prepare({{{7},1},1,.02f,1},{&body,1},forces,count)==PhysicsStepForcePreparation::Ready&&count<=1,"actual force law on assumed-qualified copied native prestate");
	return count==1?forces[0].newtons.y:0;
}

void OffsetForceProbeClearsAtColliderExit(TestContext&)
{
	// A low sample is still near the flat waterline when the actual collider leaves it.
	// Its volume support must clear at the collider bottom, not another half extent later.
	const double offsetY=-.04;
	Need(CopiedPrestateForceY(-2,.04,offsetY)>0,"partially submerged ascending collider still has Water forces");
	Need(CopiedPrestateForceY(-2,.06,offsetY)==0,"fully exited collider has no ghost buoyancy or drag from an offset probe");
	Need(CopiedPrestateForceY(-2,-4.06,-offsetY)==0,"collider fully below authored bed has no Water forces");
}
void FastCertifiedEntryScalesRippleAndInstantaneousDrag(TestContext&)
{
	const auto run=[](double speed){
		auto root=ContractPool();const double elapsed=.16/speed;
		auto frame=CertifiedContractFrame(root,{}, {0,.14,0},{0,-.02,0},elapsed,.05);
		Need(frame->contact.events.size()==1&&frame->contact.events[0].transition==ContactDraft::Transition::Entry,"one true top crossing, not endpoint-only wet labelling");
		auto result=ReduceWaterInteraction({},frame,ContractSource(),elapsed,ContractTarget(*root,elapsed));
		Need(result.reason==InteractionReason::None&&result.marks.size()==1&&result.impulses.size()==1,"vertical entry creates exactly one splash/ripple pair");
		Need(result.marks[0].kind==InteractionMarkKind::Splash&&result.impulses[0].velocityImpulseMetresPerSecond<0,"entry sign and typed splash");
		Need(std::abs(result.impulses[0].velocityImpulseMetresPerSecond)<1,"comparison stays below authored clamp");
		return result;
	};
	const auto slow=run(2),fast=run(8);
	Need(std::abs(fast.marks[0].intensity/slow.marks[0].intensity-4)<1e-12,"uncapped empirical splash scales with actual normal entry speed");
	Need(std::abs(fast.impulses[0].velocityImpulseMetresPerSecond/slow.impulses[0].velocityImpulseMetresPerSecond-4)<1e-12,"actual local ripple impulse speed response");
	Need(fast.impulses[0].radiusMetres==slow.impulses[0].radiusMetres&&fast.marks[0].position==slow.marks[0].position,"speed does not move contact or inflate support");
	// Force is a separate instantaneous Dynamic-prestate contract. This does not
	// apply forces to a kinematic actor or certify a Dynamic crossing trajectory.
	const double baseline=CopiedPrestateForceY(0),f2=CopiedPrestateForceY(2),f8=CopiedPrestateForceY(8);
	Need(f8>f2&&f2>baseline&&std::abs((f8-baseline)/(f2-baseline)-4)<1e-4,"equal-immersion drag opposes faster entry while buoyancy is unchanged");
}
// Logical hysteresis prevents chatter; it must not manufacture a physical
// wake when the actual sampled lower extent is already above the water.
void DryHysteresisRetainsContactWithoutWake(TestContext&)
{
	auto root=ContractPool();const auto source=ContractSource();
	ContactDraft::History prior{source,root->bodies[0]->identity,1,true};
	std::array<ContactDraft::Probe,2> probes{{{{{},{-.1,.025,0}},{1,0,0},0,.02},{{{},{.1,.025,0}},{1,0,0},1,.02}}};
	auto frame=PrepareWaterInteractionContact(root,source,source,{{{7},1},{{1},1},1,7,1},prior,probes,true);
	Need(frame&&frame->contact.next.contacting&&frame->contact.events.empty(),"dry hysteresis preserves logical contact without chatter");
	const auto reduced=ReduceWaterInteraction({},frame,source,1./60,ContractTarget(*root,1./60));
	Need(reduced.reason==InteractionReason::None&&reduced.marks.empty()&&reduced.impulses.empty(),"zero actual immersion produces no wake or impulse");
}
// Supplied complete translation metadata below is a CPU contract precondition,
// not proof of a Dynamic provider trajectory. The existing native case above
// supplies genuine queued kinematic authority separately.
void SignedSurfaceTransitionsUseCertifiedCuts(TestContext&)
{
	auto root=ContractPool();const auto source=ContractSource();
	for(bool exiting:{false,true}){
		PhysicsKinematicTranslation motion;motion.participant={{{7},1,0,1},{2},1,1};motion.frame={{1},1};
		motion.request={{{7},1},1,1.f/60,1};motion.commandId=motion.nativeAuthoritySerial=1;
		motion.completed=motion.targetAccepted=true;motion.status=PhysicsKinematicTrajectoryStatus::Completed;
		motion.pre.handle=motion.post.handle=motion.participant.body;motion.pre.objectId=motion.post.objectId={2};
		motion.pre.objectGeneration=motion.post.objectGeneration=motion.pre.componentGeneration=motion.post.componentGeneration=1;
		motion.pre.motionType=motion.post.motionType=PhysicsMotionType::Kinematic;
		motion.pre.pose.position={-.8f,exiting?-.2f:.2f,0};motion.post.pose.position={.8f,exiting?.2f:-.2f,0};
		motion.pre.linearVelocity=motion.post.linearVelocity={96,exiting?24.f:-24.f,0};motion.worldHalfExtents={.02f,.02f,.02f};
		ContactDraft::History prior; // Fresh submerged start is seeded by the actual sampler.
		const auto prepared=PrepareWaterKinematicContact(motion,root,source,source,prior,{},{},.02,.01);
		Need(prepared.contact&&prepared.contact->contact.events.size()==1,"one signed surface transition from exact partition");
		const auto& event=prepared.contact->contact.events[0];
		const double y=motion.pre.pose.position.y,dy=double(motion.post.pose.position.y)-y;
		const double expected=(.02+(exiting?.01:-.01)-y)/dy;
		Need(event.transition==(exiting?ContactDraft::Transition::Exit:ContactDraft::Transition::Entry)&&std::abs(event.fraction-expected)<1e-10,"transition is located at signed hysteresis root, not midpoint");
		const double x=double(motion.pre.pose.position.x)+(double(motion.post.pose.position.x)-motion.pre.pose.position.x)*expected;
		Need(std::abs(event.observation.surface.surfacePosition.offsetMetres.x-x)<1e-10,"effect location matches actual certified crossing");
	}
	// A malformed optional cut cannot publish a partial transition or replace
	// retained history. This directly exercises the classifier rollback path.
	std::array<ContactDraft::Probe,2> probes{{{{{},{0,.2,0}},{0,-1,0},0,.02},{{{},{0,-.2,0}},{0,-1,0},1,.02}}};
	probes[1].transitionBoundary=ContactDraft::TransitionBoundary{.475,{{},{.1,.01,0}}};
	const auto invalid=ContactDraft::Evaluate(root,source,source,{{{7},1},{{1},1},1,7,1},{},probes,true);
	Need(invalid.reason==ContactDraft::Reason::Invalid&&invalid.events.empty()&&!invalid.next.contacting,"off-segment cut rejects atomically");
}
// A real retained ripple over a clipped finite Pool must not disable contact
// everywhere just because a remote cell is dry. The traversed support itself
// still has to be fully wet; crossing a mixed cutout remains unsupported.
void FrozenDisplacedCutoutUsesOnlyCertifiedWetStencils(TestContext&)
{
	auto root=ContractPool(1,true);const auto& body=*root->bodies[0];
	const auto seed=CreateWaterRippleField(body.identity,body.boundary,{}, {7,0,0});
	Need(seed.Succeeded(),"actual clipped Pool solver grid");
	WaterRippleImpulse impulse;impulse.body=body.identity;impulse.sourceId[0]=9;impulse.sequence=1;impulse.epoch=7;impulse.targetTick=1;
	impulse.position=Scene::ApplyWorldDelta(body.boundary->waterlineOrigin,{{},{-.43,0,.47}}).position;
	impulse.radiusMetres=.4;impulse.velocityImpulseMetresPerSecond=.3;
	const auto advanced=AdvanceWaterRipples(seed.current,root->time,2,{&impulse,1});
	Need(advanced.Succeeded()&&!advanced.current->tiles.empty(),"actual nonzero retained disturbance");
	const auto mesh=PrepareWaterRippleMesh(advanced.current->grid);Need(bool(mesh.mesh),"actual wet clipped render mesh");
	WaterBodyDisturbanceState row;row.identity=body.identity;row.componentGeneration=row.transformRevision=1;row.frame=advanced.current;row.mesh=mesh.mesh;root->disturbances={row};
	Need(std::any_of(row.frame->grid->wet.begin(),row.frame->grid->wet.end(),[](auto wet){return !wet;}),"fixture contains genuine dry cutout cells");
	const auto check=[&](glm::dvec3 a,glm::dvec3 b){
		const auto from=Scene::ApplyWorldDelta(body.boundary->waterlineOrigin,{{},a}),to=Scene::ApplyWorldDelta(body.boundary->waterlineOrigin,{{},b});
		Need(from.Succeeded()&&to.Succeeded(),"canonical frozen contact endpoints");
		const auto footprint=SweepWaterStillPoolLinearPath(*body.boundary,{from.position,to.position,.02,128});
		Need(footprint.reason==WaterPoolSweepReason::Complete,"actual complete static footprint partition");
		return PrepareFrozenPoolContactPartition(root,body,from.position,to.position,.02,.01,footprint);
	};
	const auto safe=check({-.61,.08,.43},{-.53,-.08,.446});
	Need(safe.reason==WaterPoolSweepReason::Complete&&safe.cuts.size()>2,"remote hole does not reject exact interior displaced contact");
	const auto crossing=check({-.6,.08,0},{.6,-.08,0});
	Need(crossing.reason!=WaterPoolSweepReason::Complete,"mixed dry stencil cannot certify displaced cutout crossing");
	Need(root->time.tick==1&&root->bodies[0]->boundary->waterlineOrigin.offsetMetres.y==0,"classification cannot advance field or authored mean");
}
// Deliberately supplied immutable DTOs exercise numerical/structural gates
// only. They are not new provider-completion evidence; the native sibling
// verifies the same packet factory after ordinary Jolt queue completion.
void SubcellSignedIntegralAndDryRejection(TestContext&)
{
	const auto prepare=[](bool hole,double radius,double velocity,glm::dvec2 position){
		auto root=ContractPool(1,hole);const auto& body=*root->bodies[0];
		const auto grid=PrepareWaterRippleGrid(body.identity,body.boundary,{});Need(grid.reason==WaterRippleReason::None&&grid.grid,"actual numerical scatter grid");
		auto publication=std::make_shared<WaterNativeContactPublication>();publication->surface=root;publication->guard={1,7,1,1};publication->inputGeneration=1;
		PhysicsKinematicTranslation native;native.participant={{{7},1,0,1},{2},1,1};native.frame={{1},1};native.request={{{7},1},1,1.f/60,1};
		native.completed=native.targetAccepted=true;native.commandId=native.nativeAuthoritySerial=1;
		// This deliberately supplied DTO must describe the same completed state
		// the real provider emits; booleans alone cannot override NoAcceptedCommand.
		native.status=PhysicsKinematicTrajectoryStatus::Completed;
		auto done=std::make_shared<WaterPhysicsStepCompletion>();done->token.scheduleId=1;done->token.frame=native.frame;done->token.request={native.request.world,native.request.tick,native.request.deltaTime,0,false};done->token.waterTime=root->time;done->kinematic={native};publication->completed={done};
		auto schedule=std::make_shared<WaterPhysicsSchedule>();schedule->guard=publication->guard;schedule->slots={{root->time,{done->token}}};publication->schedule=schedule;
		WaterNativeContactRow row;row.recipe.source=ContractSource();row.recipe.rigidComponentGeneration=1;row.recipe.frame=native.frame;
		row.status=WaterNativeContactStatus::Observed;row.trajectory=std::make_shared<const PhysicsKinematicTranslation>(native);
		WaterRippleImpulse impulse;impulse.body=body.identity;impulse.sourceId={2};impulse.sequence=1;impulse.epoch=7;impulse.targetTick=2;
		impulse.position=Scene::ApplyWorldDelta(body.boundary->waterlineOrigin,{{},{position.x,0,position.y}}).position;impulse.radiusMetres=radius;impulse.velocityImpulseMetresPerSecond=velocity;
		WaterInteractionMark mark;mark.body=body.identity;mark.source=ContractSource();mark.sequence=1;mark.position=impulse.position;mark.radiusMetres=radius;mark.time=root->time;
		mark.providerTick=mark.componentGeneration=mark.transformRevision=1;row.observedMarks={mark};row.preparedImpulses={impulse};publication->rows={row};
		return std::pair{grid.grid,publication};
	};
	for(double radius:{.012615,.07,.1})for(double velocity:{-.2,.2})for(glm::dvec2 position:{glm::dvec2{0,0},glm::dvec2{.023,.017}}){
		const auto [grid,publication]=prepare(false,radius,velocity,position);
		const auto result=PrepareWaterContactSubcellScatter(grid,publication,0,0,{7,2,2./60});
		Need(result.reason==WaterContactScatterReason::Ready&&result.scatter,"bounded signed subcell support qualifies");
		double integral=0;glm::dvec2 moment{0};const double area=grid->cellSizeMetres.x*grid->cellSizeMetres.y;
		for(const auto& node:result.scatter->Nodes()){
			const auto at=grid->minimumMetres+(glm::dvec2{node.x,node.z}+glm::dvec2{.5})*grid->cellSizeMetres;
			Need(node.velocityDelta*velocity>=0,"scatter never reverses or amplifies by cancellation");integral+=area*node.velocityDelta;moment+=at*(area*node.velocityDelta);
		}
		Need(std::abs(integral-result.scatter->IntegratedVelocityArea())<1e-16&&glm::length(moment/integral-position)<1e-12,"signed physical integral and centroid preserved for all grid phases");
		Need(result.scatter->Impulse().radiusMetres==radius&&result.scatter->Target().tick==2,"radius and exact target are unchanged");
		auto missing=std::make_shared<WaterNativeContactPublication>(*publication);missing->completed.clear();
		Need(!PrepareWaterContactSubcellScatter(grid,missing,0,0,{7,2,2./60}).scatter,"missing actual-completion tuple cannot qualify a packet");
		auto unaccepted=std::make_shared<WaterNativeContactPublication>(*publication);
		auto invalidProof=std::make_shared<PhysicsKinematicTranslation>(*unaccepted->rows[0].trajectory);
		invalidProof->status=PhysicsKinematicTrajectoryStatus::NoAcceptedCommand;unaccepted->rows[0].trajectory=invalidProof;
		Need(!PrepareWaterContactSubcellScatter(grid,unaccepted,0,0,{7,2,2./60}).scatter,"completed booleans cannot override a missing accepted-command status");
		auto invalidCompletion=std::make_shared<WaterPhysicsStepCompletion>(*publication->completed[0]);
		invalidCompletion->kinematic[0].status=PhysicsKinematicTrajectoryStatus::NoAcceptedCommand;
		unaccepted=std::make_shared<WaterNativeContactPublication>(*publication);unaccepted->completed={invalidCompletion};
		Need(!PrepareWaterContactSubcellScatter(grid,unaccepted,0,0,{7,2,2./60}).scatter,"exact completed provider status must match retained authority");
		Need(!PrepareWaterContactSubcellScatter(grid,publication,0,0,{7,3,3./60}).scatter,"stale target cannot replay scatter");
	}
	for(glm::dvec2 position:{glm::dvec2{0,0},glm::dvec2{.23,0}}){
		const auto [grid,publication]=prepare(true,.07,.2,position);
		const auto result=PrepareWaterContactSubcellScatter(grid,publication,0,0,{7,2,2./60});
		Need(result.reason==WaterContactScatterReason::UnsupportedBoundary&&!result.scatter,"dry cutout or boundary support cannot consume or scatter");
	}
}
void FiniteDryAndCutoutMotionCannotCreateSurfaceEffects(TestContext&)
{
	const auto run=[](std::shared_ptr<const WaterSurfaceState> root,glm::dvec3 from,glm::dvec3 to){
		auto frame=CertifiedContractFrame(root,{},from,to,1./60);
		Need(frame->contact.events.empty()&&!frame->contact.next.contacting,"complete dry segment has no Entry or Exit");
		auto result=ReduceWaterInteraction({},frame,ContractSource(),1./60,ContractTarget(*root,1./60));
		Need(result.reason==InteractionReason::None&&result.marks.empty()&&result.impulses.empty(),"authored dry motion emits nothing");
	};
	run(ContractPool(1,true),{-.1,.05,0},{.1,.05,0});
	run(ContractPool(),{1.4,.05,0},{1.6,.05,0});
	auto root=ContractPool(1,true);
	const auto a=Scene::ApplyWorldDelta({},{{},{-.5,.05,.2}}),b=Scene::ApplyWorldDelta({},{{},{.5,.05,.2}});
	const auto boundarySkim=SweepWaterStillPoolLinearPath(*root->bodies[0]->boundary,{a.position,b.position,.1,128});
	Need(boundarySkim.reason==WaterPoolSweepReason::UnsupportedSkimming,"collinear dry-edge ambiguity stays unsupported, never fabricates a complete sweep");
}

// Detached contract adversaries exercise the actual geometry/adapter. Their
// explicitly supplied receipts are not evidence of a real Jolt job; the native
// backend regression separately checks that the provider can issue them.
PhysicsDynamicTranslation DynamicContract(double fraction=1) {
	PhysicsDynamicTranslation motion;motion.participant={{{7},1,0,1},{2},1,1};motion.frame={{1},1};
	motion.request={{{7},1},1,1.f/60,1};motion.nativeAuthoritySerial=9;motion.completed=true;motion.status=PhysicsDynamicTrajectoryStatus::Completed;
	motion.pre.handle=motion.post.handle=motion.participant.body;motion.pre.objectId=motion.post.objectId={2};
	motion.pre.objectGeneration=motion.post.objectGeneration=motion.pre.componentGeneration=motion.post.componentGeneration=1;
	motion.pre.motionType=motion.post.motionType=PhysicsMotionType::Dynamic;
	motion.sweepStart.position={0,.2f,0};motion.sweepEnd.position={0,-.2f,0};motion.pre.pose=motion.sweepStart;motion.post.pose=motion.sweepEnd;
	motion.sweepEndFraction=fraction;motion.sweepLinearVelocity={0,float(-.4/(double(motion.request.deltaTime)*fraction)),0};
	motion.worldHalfExtents={.02f,.02f,.02f};return motion;
}
void PiecewiseCompletedContactKeepsExactCutsAndDerivatives(TestContext&) {
	auto root=ContractPool();const auto source=ContractSource();const ContactDraft::StepKey step{{{7},1},{{1},1},1,7,1};
	const std::array<WaterContactLinearPiece,2> path{{{{{},{0,.2,0}},{{},{0,-.2,0}},0,.25},{{{},{0,-.2,0}},{{},{0,.2,0}},.25,1}}};
	const auto contact=PrepareWaterPiecewiseContact(root,source,source,step,{},path,1./60,.02);
	Need(contact.contact&&contact.contact->contact.events.size()==2,"piecewise dip has exact Entry and Exit although both endpoints are dry");
	const auto& events=contact.contact->contact.events;
	Need(std::abs(events[0].fraction-.11875)<1e-12&&std::abs(events[1].fraction-.68125)<1e-12,"piece-local signed hysteresis cuts map to provider fraction");
	Need(std::abs(events[0].observation.relativeToSurface.y+96)<1e-10&&std::abs(events[1].observation.relativeToSurface.y-32)<1e-10,"one-sided event derivatives use actual piece duration");
	auto broken=path;broken[1].from.offsetMetres.x=.1;
	Need(!PrepareWaterPiecewiseContact(root,source,source,step,{},broken,1./60,.02).contact,"correction gap rejects whole detached contact without bridging");
	broken=path;broken[1].beginFraction=.3;
	Need(!PrepareWaterPiecewiseContact(root,source,source,step,{},broken,1./60,.02).contact,"missing temporal coverage cannot become a completed path");
}
void DynamicCompletedContactStopsAtCcdAndReseeds(TestContext&) {
	auto root=ContractPool();const auto source=ContractSource();
	for(double fraction:{1.,.25}){
		auto motion=DynamicContract(fraction);const auto contact=PrepareWaterDynamicContact(motion,root,source,source,{}, {},{},.02);
		Need(contact.contact&&contact.contact->contact.events.size()==1,"completed dynamic translation classifies signed Entry");
		const auto& event=contact.contact->contact.events.front();
		const double expected=(.01-double(motion.sweepStart.position.y))/(double(motion.sweepEnd.position.y)-motion.sweepStart.position.y)*fraction;
		Need(std::abs(event.fraction-expected)<1e-10,"CCD fraction scales actual signed root without extending clipped path");
		if(fraction<1)Need(contact.contact->probes.back().velocity==glm::dvec3{0},"clipped CCD remainder is stationary, not pre-impact velocity");
	}
	auto rotated=DynamicContract();rotated.sweepStart.position.y=rotated.sweepEnd.position.y=-.2f;rotated.post.pose=rotated.sweepEnd;
	rotated.sweepLinearVelocity={};rotated.discontinuityBefore=true;
	const auto seeded=PrepareWaterDynamicContact(rotated,root,source,source,{}, {},{},.02);
	Need(seeded.historyReset&&seeded.contact&&seeded.contact->contact.events.empty(),"split rotation/pose change seeds actual wet cast start without fabricated Entry");
	auto invalid=DynamicContract();invalid.nativeAuthoritySerial=0;
	Need(!PrepareWaterDynamicContact(invalid,root,source,source,{}, {},{},.02).contact,"absent native authority cannot become contact");
	invalid=DynamicContract();invalid.sweepEnd.position.x=.4f;
	Need(!PrepareWaterDynamicContact(invalid,root,source,source,{}, {},{},.02).contact,"uncertified collision endpoint cannot replace declared native line");
}
void DynamicReseedPreservesEffectSequence(TestContext&) {
	const auto source=ContractSource();auto firstRoot=ContractPool();auto first=DynamicContract();
	const auto firstContact=PrepareWaterDynamicContact(first,firstRoot,source,source,{}, {},{},.02);
	Need(bool(firstContact.contact),"initial actual-path contract prepares");
	const auto initial=ReduceWaterInteraction({},firstContact.contact,source,first.request.deltaTime,ContractTarget(*firstRoot,first.request.deltaTime));
	Need(initial.state&&!initial.marks.empty(),"initial completed contact emits a bounded effect sequence");
	auto nextRoot=ContractPool(2);auto second=DynamicContract();second.request.tick=2;second.pre=first.post;second.discontinuityBefore=true;
	const auto next=PrepareWaterDynamicContact(second,nextRoot,source,source,initial.state->current->contact.next, {},{},.02,&first);
	Need(next.historyReset&&next.contact&&next.contact->contact.events.size()==1,"correction seeds cast start then retains only genuine next translation Entry");
	auto reseeded=std::make_shared<WaterInteractionState>();reseeded->nextSequence=initial.state->nextSequence;
	const auto reduced=ReduceWaterInteraction(reseeded,next.contact,source,second.request.deltaTime,ContractTarget(*nextRoot,second.request.deltaTime));
	Need(reduced.state&&!reduced.marks.empty()&&reduced.marks.front().sequence==initial.state->nextSequence,"history reset never resets renderer-visible actor effect sequence");
	second.discontinuityBefore=false;
	Need(!PrepareWaterDynamicContact(second,nextRoot,source,source,{}, {},{},.02).contact,"unmarked pose mutation cannot claim continuous native translation");
}

void ObjectOccupancyAggregatesLowerAndUpperCorners(TestContext&) {
	const auto source=ContractSource();std::vector<std::shared_ptr<const WaterInteractionContactFrame>> previous(8);
	std::vector<std::shared_ptr<const WaterInteractionState>> states(8);std::uint64_t sequence=1;
	const auto run=[&](std::uint64_t tick,double lowerFrom,double lowerTo,double upperFrom,double upperTo){
		auto root=ContractPool(tick);std::vector<std::shared_ptr<const WaterInteractionContactFrame>> frames;
		for(std::size_t p=0;p<8;++p){const double x=(p%2?1:-1)*.2,z=(p/2%2?1:-1)*.2;
			const WaterContactLinearPiece path{{{},{x,p<4?lowerFrom:upperFrom,z}},{{},{x,p<4?lowerTo:upperTo,z}},0,1};
			const auto contact=PrepareWaterPiecewiseContact(root,source,source,{{{7},1},{{1},1},tick,7,tick},
				previous[p]?previous[p]->contact.next:ContactDraft::History{},{&path,1},1./60,.02);
			Need(bool(contact.contact),"actual certified corner timeline");frames.push_back(contact.contact);}
		const auto selection=SelectWaterObjectSplashes(frames);Need(selection.reason==InteractionReason::None,"complete exact object occupancy selection");
		std::size_t selected=0,marks=0;for(std::size_t p=0;p<frames.size();++p){selected+=selection.eventIndicesByPoint[p].size();
			auto seed=states[p]?std::make_shared<WaterInteractionState>(*states[p]):std::make_shared<WaterInteractionState>();seed->nextSequence=sequence;
			const WaterInteractionSplashSelection admitted{selection.eventIndicesByPoint[p]};
			const auto reduced=ReduceWaterInteraction(seed,frames[p],source,1./60,ContractTarget(*root,1./60),{},&admitted);
			Need(reduced.reason==InteractionReason::None&&reduced.state,"selected point reduction remains independently verified");
			marks+=std::count_if(reduced.marks.begin(),reduced.marks.end(),[](const auto& mark){return mark.kind==InteractionMarkKind::Splash;});
			sequence=reduced.state->nextSequence;states[p]=reduced.state;}
		previous=frames;Need(selected==marks,"only admitted object boundary transitions allocate splash marks/impulses");return marks;
	};
	Need(run(1,.2,-.2,.6,.2)==1,"four coplanar lower corners emit one first-wet Entry");
	Need(run(2,-.2,-.6,.2,-.2)==0,"upper corners entering later do not re-enter an occupied object");
	Need(run(3,-.6,-.2,-.2,.2)==0,"upper corners leaving cannot exit while lower corners remain wet");
	Need(run(4,-.2,.2,.2,.6)==1&&sequence==3,"four last lower-corner exits emit one Exit with distinct monotonic sequence");
	auto missing=previous;missing[2].reset();Need(SelectWaterObjectSplashes(missing).reason!=InteractionReason::None,"unsupported point never authorizes partial object entry");
	// A complete swept dip can enter and exit within one provider step even
	// when every point starts/ends dry; endpoint-only dedup would lose it.
	auto root=ContractPool(5);std::vector<std::shared_ptr<const WaterInteractionContactFrame>> dip;
	for(std::size_t p=0;p<4;++p){const double x=p%2?.2:-.2,z=p/2?.2:-.2;
		const std::array<WaterContactLinearPiece,2> path{{{{{},{x,.2,z}},{{},{x,-.2,z}},0,.25},{{{},{x,-.2,z}},{{},{x,.2,z}},.25,1}}};
		const auto contact=PrepareWaterPiecewiseContact(root,source,source,{{{7},1},{{1},1},5,7,5},{},path,1./60,.02);
		Need(bool(contact.contact),"exact coplanar swept-dip timeline");dip.push_back(contact.contact);}
	const auto selection=SelectWaterObjectSplashes(dip);Need(selection.reason==InteractionReason::None,"swept dip object occupancy valid");
	std::size_t count=0;for(const auto& point:selection.eventIndicesByPoint)count+=point.size();
	Need(count==2&&selection.eventIndicesByPoint[0].size()==2,"coincident coplanar dip retains exactly one Entry and Exit with stable point tie");
	std::vector<std::shared_ptr<const WaterInteractionContactFrame>> reseeded;
	for(std::size_t p=0;p<4;++p){const WaterContactLinearPiece rest{{{},{0,-.2,0}},{{},{0,-.2,0}},0,1};
		const auto contact=PrepareWaterPiecewiseContact(root,source,source,{{{7},1},{{1},1},5,7,5},{},{&rest,1},1./60,.02);
		Need(bool(contact.contact),"actual wet reseed owns its sampled initial occupancy");reseeded.push_back(contact.contact);}
	const auto noEntry=SelectWaterObjectSplashes(reseeded);Need(noEntry.reason==InteractionReason::None&&std::all_of(noEntry.eventIndicesByPoint.begin(),noEntry.eventIndicesByPoint.end(),[](const auto& events){return events.empty();}),"wet correction/reseed cannot fabricate a new object Entry");
	const WaterContactLinearPiece wakePath{{{},{-.2,-.05,0}},{{},{.2,-.05,0}},0,1};
	const auto wake=PrepareWaterPiecewiseContact(root,source,source,{{{7},1},{{1},1},5,7,5},{},{&wakePath,1},1./60,.02);
	Need(bool(wake.contact),"independent certified point wake");const WaterInteractionSplashSelection none{};
	const auto pointWake=ReduceWaterInteraction({},wake.contact,source,1./60,ContractTarget(*root,1./60));
	const auto objectWake=ReduceWaterInteraction({},wake.contact,source,1./60,ContractTarget(*root,1./60),{},&none);
	Need(pointWake.reason==InteractionReason::None&&objectWake.reason==InteractionReason::None&&!pointWake.marks.empty()&&pointWake.marks.size()==objectWake.marks.size()&&pointWake.impulses.size()==objectWake.impulses.size(),"object splash admission preserves bounded point-based wakes and impulses");
	Need(std::abs(dip[0]->contact.events[selection.eventIndicesByPoint[0][0]].fraction-.11875)<1e-12&&std::abs(dip[0]->contact.events[selection.eventIndicesByPoint[0][1]].fraction-.68125)<1e-12,"selection preserves exact certified fractions and signs");
}

// The completed provider packet is an explicit native contract input here,
// not a new claim that this unit test ran Jolt. Actual retained ripple roots
// are generated by the same solver/sampler used by ordinary Pool gameplay.
void DynamicTinyRotationRetainsWetExitHysteresis(TestContext&) {
	const auto source=ContractSource();auto oldRoot=ContractPool(1);auto currentRoot=std::make_shared<WaterSurfaceState>(*oldRoot);
	currentRoot->time={7,2,2./60};currentRoot->publicationRevision=2;const auto& body=*oldRoot->bodies[0];
	const auto field=CreateWaterRippleField(body.identity,body.boundary,{}, {7,0,0});Need(field.Succeeded(),"actual retained Pool field");
	WaterRippleImpulse impulse;impulse.body=body.identity;impulse.sourceId[0]=9;impulse.sequence=1;impulse.epoch=7;impulse.targetTick=1;
	impulse.position={{},{0,0,0}};impulse.radiusMetres=.4;impulse.velocityImpulseMetresPerSecond=.005;
	const auto first=AdvanceWaterRipples(field.current,oldRoot->time,2,{&impulse,1});Need(first.Succeeded(),"actual previous ripple tick");
	const auto second=AdvanceWaterRipples(first.current,currentRoot->time,2,{});Need(second.Succeeded()&&second.current!=first.current,"actual evolving current ripple tick");
	const auto mesh=PrepareWaterRippleMesh(first.current->grid);Need(bool(mesh.mesh),"actual retained sampling mesh");
	WaterBodyDisturbanceState disturbed;disturbed.identity=body.identity;disturbed.componentGeneration=disturbed.transformRevision=1;disturbed.frame=first.current;disturbed.mesh=mesh.mesh;
	oldRoot->disturbances={disturbed};disturbed.frame=second.current;currentRoot->disturbances={disturbed};
	const glm::dvec3 local{.03,-.05,.03};
	auto previous=DynamicContract();previous.request.tick=1;previous.pre.pose.position={0,.12f,0};previous.sweepStart=previous.pre.pose;
	previous.sweepEnd.position={0,.155f,0};previous.post.pose=previous.sweepEnd;previous.sweepLinearVelocity={0,(.155f-.12f)/previous.request.deltaTime,0};previous.worldHalfExtents={.05f,.1f,.05f};
	const auto entered=PrepareWaterDynamicContact(previous,oldRoot,source,source,{}, {},local,.1);
	Need(entered.contact&&entered.contact->contact.next.contacting&&entered.contact->contact.events.empty(),"genuine previous line ends wet inside exit hysteresis without new Entry");
	auto motion=previous;motion.request.tick=2;motion.nativeAuthoritySerial=10;motion.pre=previous.post;
	motion.sweepStart=motion.pre.pose;motion.sweepStart.rotation={.0001f,0,0,1};motion.sweepEnd=motion.sweepStart;motion.sweepEnd.position.y=.22f;
	motion.post.pose=motion.sweepEnd;motion.sweepLinearVelocity={0,(.22f-.155f)/motion.request.deltaTime,0};motion.discontinuityBefore=true;
	const auto exit=PrepareWaterDynamicContact(motion,currentRoot,source,source,entered.contact->contact.next,{},local,.1,&previous,oldRoot.get());
	Need(!exit.historyReset&&exit.contact&&exit.contact->prior.contacting&&exit.contact->contact.events.size()==1,"tiny interior native rotation preserves wet hysteresis until genuine linear Exit");
	Need(exit.contact->contact.events[0].transition==ContactDraft::Transition::Exit&&exit.contact->contact.events[0].fraction>0
		&&exit.contact->contact.events[0].fraction<1&&exit.contact->contact.events[0].observation.relativeToSurface.y>0,"Exit retains exact certified source fraction and upward derivative");
	const auto withoutWater=PrepareWaterDynamicContact(motion,currentRoot,source,source,entered.contact->contact.next,{},local,.1,&previous);
	Need(withoutWater.historyReset&&(!withoutWater.contact||withoutWater.contact->contact.events.empty()),"missing retained Water proof cannot preserve wet hysteresis");
	auto changedRoot=std::make_shared<WaterSurfaceState>(*currentRoot);auto replacedBody=std::make_shared<WaterPreparedBody>(*currentRoot->bodies[0]);replacedBody->transformRevision++;
	changedRoot->bodies={replacedBody};changedRoot->disturbances[0].transformRevision++;
	const auto changed=PrepareWaterDynamicContact(motion,changedRoot,source,source,entered.contact->contact.next,{},local,.1,&previous,oldRoot.get());
	Need(changed.historyReset,"changed exact Water transform/owner resets continuity");
	auto corrected=previous;corrected.discontinuityAfter=true;
	Need(PrepareWaterDynamicContact(motion,currentRoot,source,source,entered.contact->contact.next,{},local,.1,&corrected,oldRoot.get()).historyReset,"solver correction remains isolated from rotational hysteresis requalification");
	auto jump=motion;jump.sweepStart.position.x=jump.sweepEnd.position.x=.03f;jump.post.pose=jump.sweepEnd;
	Need(PrepareWaterDynamicContact(jump,currentRoot,source,source,entered.contact->contact.next,{},local,.1,&previous,oldRoot.get()).historyReset,"actual positional correction/jump never becomes a rotational continuation");
	auto stale=previous;stale.participant.componentGeneration++;
	Need(PrepareWaterDynamicContact(motion,currentRoot,source,source,entered.contact->contact.next,{},local,.1,&stale,oldRoot.get()).historyReset,"different provider attachment cannot retain logical wet state");
	// Both endpoints can be wet beside a bank, but the complete possible
	// rotation neighborhood is not wet. Endpoint membership alone is insufficient.
	auto bankOld=std::make_shared<WaterSurfaceState>(*oldRoot),bankNew=std::make_shared<WaterSurfaceState>(*currentRoot);bankOld->disturbances.clear();bankNew->disturbances.clear();
	auto bankPrevious=previous;bankPrevious.pre.pose.position.x=bankPrevious.sweepStart.position.x=bankPrevious.sweepEnd.position.x=bankPrevious.post.pose.position.x=.96f;
	auto bankMotion=motion;bankMotion.pre=bankPrevious.post;bankMotion.sweepStart.position.x=bankMotion.sweepEnd.position.x=bankMotion.post.pose.position.x=.96f;
	const auto bank=PrepareWaterDynamicContact(bankMotion,bankNew,source,source,entered.contact->contact.next,{},local,.1,&bankPrevious,bankOld.get());
	Need(bank.historyReset,"rotation disk touching a dry bank cannot use endpoint-only wet proof");
}

void ZeroStepRippleRepublishKeepsContactOwner(TestContext&) {
	struct Scope {
		bool ownsPool=ThreadPool::instance().getThreadCount()==0;WaterSystem system;Object pool;
		Scope(){if(ownsPool)ThreadPool::instance().initialize(2);ComponentRegistry::RegisterAllComponents();auto& objects=ObjectManager::instance();objects.clear();pool=objects.createObject("ZeroStepContactPool");objects.AddComponent<WaterBodyComponent>(pool);
			const auto id=objects.getUUID(pool);Scene::SceneMutationQueue authored;
			authored.EnqueueTransaction(Scene::TransactionalMutationBuilder("zero-step-adaptive-pool",Scene::TransactionOrigin::Test).ObserveScene(objects).ObserveObject(objects,id)
				.UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"widthMetres",Reflection::Variant{40.0})
				.UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"lengthMetres",Reflection::Variant{24.0}).Build());
			const auto result=authored.Apply(objects,"zero-step fixture authored geometry flush");Need(result.transactionResults.size()==1&&result.transactionResults[0].status==Scene::TransactionStatus::Committed,"actual40x24adaptive Pool authoring");
			system.Initialize();system.SetClockMode(WaterClockMode::EditPreview);system.Update(1.f/60);}
		~Scope(){system.Shutdown();ObjectManager::instance().clear();if(ownsPool)ThreadPool::instance().shutdown();}
	} scope;
	auto initial=scope.system.AcquirePublication().current;Need(initial&&initial->bodies.size()==1,"actual WaterSystem protected Pool publication");
	const auto& body=*initial->bodies.front();const auto request=scope.system.QueuePreviewImpulse({body.identity,body.componentGeneration,body.transformRevision,initial->time.epoch,body.boundary->waterlineOrigin,.3,.2});
	Need(request!=0,"real typed preview ingress starts retained field");
	const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);std::optional<WaterPreviewImpulseReceipt> applied;
	do{scope.system.Update(1.f/60);applied=scope.system.ReadPreviewImpulse(request);if(applied&&applied->status!=WaterPreviewImpulseStatus::Pending)break;std::this_thread::sleep_for(std::chrono::milliseconds(2));}while(std::chrono::steady_clock::now()<deadline);
	Need(applied&&applied->status==WaterPreviewImpulseStatus::Applied,"actual fixed tick owns the preview field");
	const auto before=scope.system.AcquirePublication().current;Need(before&&before->disturbances.size()==1&&before->disturbances[0].adaptiveMesh,"actual accepted adaptive disturbance owner exists");
	// These are explicit mathematical contact contracts, not native provider
	// acknowledgements. The intervening zero-step frame runs the real system.
	const ContactDraft::SourceKey source{{2},before->sceneGeneration,1,1};
	const auto anchor=before->bodies[0]->boundary->waterlineOrigin;
	const auto above=Scene::ApplyWorldDelta(anchor,{{},{0,.2,0}}),below=Scene::ApplyWorldDelta(anchor,{{},{0,-.2,0}});
	Need(above.Succeeded()&&below.Succeeded(),"canonical same-field Entry/Exit endpoints");
	const WaterContactLinearPiece entryPath{above.position,below.position,0,1};
	const auto entry=PrepareWaterPiecewiseContact(before,source,source,{{{7},1},{{1},1},1,before->time.epoch,before->time.tick},{},{&entryPath,1},1./60,.02);
	Need(entry.contact&&entry.contact->contact.events.size()==1,"certified Entry on actual retained field");
	const auto entryState=ReduceWaterInteraction({},entry.contact,source,1./60,ContractTarget(*before,1./60));
	Need(entryState.reason==InteractionReason::None&&entryState.state&&!entryState.marks.empty(),"Entry retains real contact history/sequence");
	scope.system.Update(0);const auto held=scope.system.AcquirePublication().current;
	Need(held==before&&held->publicationRevision==before->publicationRevision&&held->time.tick==before->time.tick,"zero-step ripple republish keeps exact accepted surface identity");
	Need(held->disturbances[0].frame==before->disturbances[0].frame&&held->disturbances[0].mesh==before->disturbances[0].mesh
		&&held->disturbances[0].adaptiveMesh==before->disturbances[0].adaptiveMesh,"zero-step preparation does not rematerialize unchanged field or adaptive mesh");
	const WaterContactLinearPiece exitPath{below.position,above.position,0,1};
	const auto exit=PrepareWaterPiecewiseContact(held,source,source,{{{7},1},{{1},1},2,held->time.epoch,held->time.tick},entry.contact->contact.next,{&exitPath,1},1./60,.02);
	Need(exit.contact&&exit.contact->contact.events.size()==1&&exit.contact->contact.events[0].transition==ContactDraft::Transition::Exit,"certified Exit follows actual zero-step gap without lost history");
	const auto exitState=ReduceWaterInteraction(entryState.state,exit.contact,source,1./60,ContractTarget(*held,1./60));
	Need(exitState.reason==InteractionReason::None&&!exitState.marks.empty()&&exitState.marks[0].sequence==entryState.state->nextSequence,"Exit sequence remains distinct across zero-step republish");
	// A real durable edit still creates new geometry/control authority. The
	// zero-step hold must never hide changed authoring, detach or a new epoch.
	auto& objects=ObjectManager::instance();const auto id=objects.getUUID(scope.pool);Scene::SceneMutationQueue queue;
	queue.EnqueueTransaction(Scene::TransactionalMutationBuilder("zero-step-control-edit",Scene::TransactionOrigin::Test).ObserveScene(objects).ObserveObject(objects,id)
		.UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"localDisplacementEnabled",Reflection::Variant{false}).Build());
	const auto committed=queue.Apply(objects,"zero-step test protected authored flush");Need(committed.transactionResults.size()==1&&committed.transactionResults[0].status==Scene::TransactionStatus::Committed,"actual authored control transaction");
	scope.system.Update(0);const auto changed=scope.system.AcquirePublication().current;
	Need(changed&&changed!=held&&changed->bodies[0]!=held->bodies[0],"changed controls invalidate zero-step identity reuse");
}

void DynamicReceiptAdmissionKeepsSolverAndCommandDistinct(TestContext&) {
	WaterNativeContactRow row;row.recipe.source=ContractSource();row.recipe.rigidComponentGeneration=1;row.recipe.frame={{1},1};
	row.dynamicTrajectory=std::make_shared<const PhysicsDynamicTranslation>(DynamicContract());
	WaterPhysicsStepCompletion done;done.token.frame=row.recipe.frame;done.token.request.world=row.dynamicTrajectory->request.world;
	done.token.request.tick=1;done.token.request.deltaTime=row.dynamicTrajectory->request.deltaTime;done.dynamic={*row.dynamicTrajectory};
	Need(HasWaterNativeContactAuthority(row)&&MatchesWaterNativeContactCompletion(row,done)&&WaterNativeContactProviderTick(row)==1,"actual receipt kind admits solver serial without fabricated queued command");
	done.dynamic[0].sweepEnd.position.x=.1f;
	Need(!MatchesWaterNativeContactCompletion(row,done),"retained dynamic coordinates must match exact completed native receipt");
	done.dynamic={*row.dynamicTrajectory};done.dynamic[0].nativeAuthoritySerial++;
	Need(!MatchesWaterNativeContactCompletion(row,done),"different native authority cannot reuse effects");
	row.trajectory=std::make_shared<const PhysicsKinematicTranslation>();
	Need(!HasWaterNativeContactAuthority(row),"ambiguous solver and command authority rejects atomically");
}

}
void RegisterWaterContactImpulseTests(TestRegistry& registry)
{
	registry.Add("Water.ContactImpulse.NextSlotZeroStepAndReplay",NextSlotZeroStepAndReplay);
	registry.Add("Water.ContactImpulse.PiecewiseExactContact",PiecewiseCompletedContactKeepsExactCutsAndDerivatives);
	registry.Add("Water.ContactImpulse.CompletedDynamicCcd",DynamicCompletedContactStopsAtCcdAndReseeds);
	registry.Add("Water.ContactImpulse.DynamicSolverAuthority",DynamicReceiptAdmissionKeepsSolverAndCommandDistinct);
	registry.Add("Water.ContactImpulse.DynamicReseedSequence",DynamicReseedPreservesEffectSequence);
	registry.Add("Water.ContactImpulse.ObjectOccupancyCorners",ObjectOccupancyAggregatesLowerAndUpperCorners);
	registry.Add("Water.ContactImpulse.DynamicRotationExitHysteresis",DynamicTinyRotationRetainsWetExitHysteresis);
	registry.Add("Water.ContactImpulse.ZeroStepRippleContactOwner",ZeroStepRippleRepublishKeepsContactOwner);
	registry.Add("Water.ContactImpulse.NativeSubcellNextSlotAuthority",NativeSubcellContactKeepsNextSlotAuthority);
	registry.Add("Water.ContactImpulse.DomainIsolation",DomainIsolation);
	registry.Add("Water.ContactImpulse.RepeatedDisplacedContactSlots",RepeatedDisplacedContactSlots);
	registry.Add("Water.ContactImpulse.MultiSlotDisplacedCatchup",MultiSlotDisplacedContactCatchup);
	registry.Add("Water.ContactImpulse.MultiPointWakeUsesItsEmittingSample",MultiPointWakeUsesItsEmittingSample);
	registry.Add("Water.ContactImpulse.CertifiedWetMotionAndRest",CertifiedWetMotionHasNoDuplicateTransitionsAndStopsAtRest);
	registry.Add("Water.ContactImpulse.CertifiedEntrySpeedResponse",FastCertifiedEntryScalesRippleAndInstantaneousDrag);
	registry.Add("Water.ContactImpulse.OffsetForceProbeClearsAtColliderExit",OffsetForceProbeClearsAtColliderExit);
	registry.Add("Water.ContactImpulse.AuthoredDryMotionExclusion",FiniteDryAndCutoutMotionCannotCreateSurfaceEffects);
	registry.Add("Water.ContactImpulse.DryHysteresisNoWake",DryHysteresisRetainsContactWithoutWake);
	registry.Add("Water.ContactImpulse.SignedSurfaceTransitionCuts",SignedSurfaceTransitionsUseCertifiedCuts);
	registry.Add("Water.ContactImpulse.FrozenCutoutWetStencil",FrozenDisplacedCutoutUsesOnlyCertifiedWetStencils);
	registry.Add("Water.ContactImpulse.SubcellSignedConservation",SubcellSignedIntegralAndDryRejection);
}
}
