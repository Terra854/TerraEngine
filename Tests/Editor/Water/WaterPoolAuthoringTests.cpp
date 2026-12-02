// Proposed T018 cases bind actual queue, history, codec and scene manager APIs.
// No fabricated commit receipt or renderer completion ends an editor operation.
#include "TestHarness.h"
#include "Editor/TerraEngine-Editor/Windows/WaterOutdoorAuthoringHandles.h"
#include <algorithm>
#include "Tests/Engine/Runtime/CorrectnessTestSupport.h"
#include "Editor/TerraEngine-Editor/Windows/WaterAuthoringHandles.h"
#include "Editor/TerraEngine-Editor/Windows/WaterAuthoringControls.h"
#include "Editor/TerraEngine-Editor/Subsystems/UndoRedoSystem.h"
#include "Core/Object/ComponentRegistry.h"
#include "Core/Object/ObjectManager.h"
#include "Scene/SceneManager.h"
#include "Scene/SceneMutationQueue.h"
#include "Scene/Serializer.h"
#include "Scripting/ScriptingSystem.h"
#include <fstream>
#include <limits>

namespace TerraEngine::EditorTests
{
	namespace
	{
		using namespace Scene;
		namespace Authoring=Editor::WaterAuthoring;
		struct Fixture
		{
			Tests::Correctness::DisposableFixturePath paths;
			ObjectManager& objects=ObjectManager::instance();
			SceneMutationQueue& queue=SceneMutationQueue::Instance();
			UndoRedoSystem& history=UndoRedoSystem::Instance();
			SceneManager& scenes=SceneManager::Instance();
			std::filesystem::path previousRoot=scenes.GetSceneRoot(),scenePath;
			explicit Fixture(TestContext& context)
			{
				ComponentRegistry::RegisterAllComponents();ScriptingSystem::Instance().SetRunning(false);
				queue.Clear();history.Clear();scenes.UnloadAll();scenes.BeginLoadSession();objects.clear();
				auto assets=paths.Child("Assets");std::filesystem::create_directories(assets/"Scenes");scenes.SetSceneRoot(assets);scenePath=assets/"Scenes/Pool.tescene";
				const nlohmann::json empty{{"format","TerraSceneUnboundedV1"},{"name","Pool Authoring"},{"objects",nlohmann::json::array()}};
				{std::ofstream file(scenePath);file<<empty.dump();}
				const auto id=scenes.LoadScene(scenePath);context.Expect(id!=EMPTY_UUID&&scenes.SetActiveScene(id),"A real disposable scene must become active.");
			}
			~Fixture(){history.Clear();queue.Clear();scenes.UnloadAll();objects.clear();scenes.SetSceneRoot(previousRoot);}
			Authoring::CreateContext CreateContext(std::optional<UUID> parent={},bool prefab=false)
			{
				TransactionalMutationBuilder capture("pool-capture",TransactionOrigin::Editor);capture.ObserveScene(objects);if(parent)capture.ObserveObject(objects,*parent);
				Authoring::CreateContext result;result.observations=capture.Build().readSet;result.parent=parent;result.prefabEditing=prefab;return result;
			}
			TransactionResult Flush(TestContext& context,Transaction transaction,bool record=true)
			{
				queue.EnqueueTransaction(std::move(transaction));auto batch=queue.Apply(objects,"T018 protected editor flush");
				context.Expect(batch.transactionResults.size()==1,"One real transaction must receive one protected result.");
				const auto receipts=queue.DrainCompletedEditorTransactions();
				for(const auto& receipt:receipts)if(record&&receipt.result.status==TransactionStatus::Committed)
					context.Expect(history.RecordCommittedTransaction(receipt.transaction,receipt.result),"Actual committed edit should enter history exactly once.");
				return batch.transactionResults.front();
			}
			TransactionResult Replay(TestContext& context,bool undo)
			{
				if(undo)history.Undo();else history.Redo();
				context.Expect(!queue.Empty(),"History must queue its real typed replay.");
				const auto batch=queue.Apply(objects,"T018 history flush");const auto receipts=queue.DrainCompletedEditorTransactions();
				context.Expect(receipts.size()==1&&batch.transactionResults.size()==1,"Actual history should produce one receipt.");
				context.Expect(history.CompleteDeferredReplay(receipts.front().result),"The real receipt must settle the deferred history cursor.");
				return receipts.front().result;
			}
			UUID CreatePool(TestContext& context,std::string id="create-pool")
			{
				std::string reason;auto creation=Authoring::BuildPoolCreation(CreateContext(),std::move(id),reason);context.Expect(bool(creation),"Real Pool defaults must prepare.");
				const auto result=Flush(context,std::move(creation->transaction));context.Expect(result.status==TransactionStatus::Committed,"Pool creation must really commit.");
				return result.createdObjects.at(creation->localObjectId);
			}
			Authoring::Snapshot Capture(UUID id)
			{
				const auto object=*objects.getObject(id);TransactionalMutationBuilder capture("snapshot",TransactionOrigin::Editor);capture.ObserveScene(objects).ObserveObject(objects,id);
				Authoring::Snapshot result;result.observations=capture.Build().readSet;result.target.identity={id,objects.GetSceneGeneration(),objects.getObjectLifetimeGeneration(object),objects.GetComponentValueMutationRevision(WaterBodyComponent::kComponentName)};
				result.target.componentGeneration=objects.getObjectComponentGeneration(object);result.target.pose=*objects.GetCanonicalWorldPose(object);
				auto* component=objects.GetComponent<WaterBodyComponent>(object);{auto lock=component->acquireReadLock();result.authored=*component;}return result;
			}
			nlohmann::json Payload(UUID id){auto object=*objects.getObject(id);auto* water=objects.GetComponent<WaterBodyComponent>(object);auto lock=water->acquireReadLock();return WaterBodyComponent::SerializeAuthored(*water);}
			Transaction Edit(UUID id,double width,std::string transactionId)
			{
				std::string reason;auto source=Capture(id);auto candidate=source.authored;candidate.SetWidthMetres(width);
				auto edit=Authoring::BuildPoolEdit(source,candidate,std::move(transactionId),"Edit Water Pool",reason);
				if(!edit)throw std::runtime_error(reason);return std::move(edit->transaction);
			}
		};
	}
	void RegisterWaterPoolAuthoringTests(TestRegistry& registry)
	{
		registry.Add("Editor.Water.PoolPlacedCreationPublishesOnceAndReplays",[](TestContext& context){
			Fixture f(context);auto input=f.CreateContext();WorldPose pose;pose.position.cell={17,-2,31};pose.position.offsetMetres={12,3,-7};input.placement=pose;
			std::string reason;auto creation=Authoring::BuildPoolCreation(input,"placed-pool",reason);context.Expect(bool(creation),"Canonical placement should prepare.");
			const auto transaction=creation->transaction;f.queue.EnqueueTransaction(transaction);
			context.Expect(f.objects.getRootObjects().empty()&&f.history.GetUndoDepth()==0,"Neither object nor undo entry may appear on queue admission.");
			const auto batch=f.queue.Apply(f.objects,"placed pool flush");const auto receipts=f.queue.DrainCompletedEditorTransactions();
			context.Expect(receipts.size()==1&&batch.transactionResults.size()==1&&receipts.front().result.status==TransactionStatus::Committed,"Real placement must commit atomically.");
			const auto& receipt=receipts.front();context.Expect(f.history.RecordCommittedTransaction(receipt.transaction,receipt.result),"One actual creation should produce one history entry.");
			const auto id=receipt.result.createdObjects.at(creation->localObjectId);const auto object=*f.objects.getObject(id);const auto payload=f.Payload(id);const auto saved=Serializer::SerializeObject(object.EntityId());
			context.Expect(f.objects.GetCanonicalWorldPose(object)->position==pose.position&&payload["boundary"]["poolSizeMetres"]==nlohmann::json::array({2.0,3.0}),"Placement and genuine default dimensions must agree.");
			Authoring::PendingSelection pending{transaction.id,creation->localObjectId,input.observations.sceneGeneration,4};
			context.Expect(Authoring::ResolveCreatedSelection(pending,receipt.result,f.objects.GetSceneGeneration(),4)==id,"Only the real committed mapping qualifies selection.");
			context.Expect(!Authoring::ResolveCreatedSelection(pending,receipt.result,f.objects.GetSceneGeneration(),5),"A later user selection must not be overwritten.");
			context.Expect(f.history.GetUndoDepth()==1&&f.Replay(context,true).status==TransactionStatus::Committed&&!f.objects.getObject(id),"One undo must remove the complete placed object.");
			context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&Serializer::SerializeObject(f.objects.getObject(id)->EntityId())==saved,"Redo must restore stable identity, complete Water and exact placement.");
		});
		registry.Add("Editor.Water.PrefabPlacementKeepsOneRoot",[](TestContext& context){
			Fixture f(context);const auto root=f.objects.createObject("Prefab root");const auto parent=f.objects.getUUID(root);auto input=f.CreateContext(parent,true);WorldPose pose;pose.position.offsetMetres={3,0,4};input.placement=pose;
			std::string reason;auto creation=Authoring::BuildPoolCreation(input,"prefab-pool",reason);context.Expect(bool(creation),"Observed prefab parent and canonical placement should prepare.");
			const auto committed=f.Flush(context,std::move(creation->transaction));context.Expect(committed.status==TransactionStatus::Committed,"Parented placement must commit through the existing coordinator.");
			const auto id=committed.createdObjects.at(1);const auto object=*f.objects.getObject(id);
			context.Expect(f.objects.getRootObjects().size()==1&&f.objects.getParent(object)==root&&f.objects.GetCanonicalWorldPose(object)->position==pose.position,"Final prefab graph must keep one root and requested world position.");
			context.Expect(f.Replay(context,true).status==TransactionStatus::Committed&&!f.objects.getObject(id)&&f.objects.getObject(parent),"Undo keeps the original prefab root.");
			context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&f.objects.getRootObjects().size()==1,"Redo restores the same single tree.");
		});
		registry.Add("Editor.Water.DetachedGestureCommitsOneUndoEntry",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();const auto before=f.Payload(id);auto snapshot=f.Capture(id);Authoring::Gesture gesture;std::string reason;
			context.Expect(gesture.Begin(snapshot,reason),"Real copied Pool should start a detached gesture.");
			for(const double width:{4.0,5.0,6.0}){auto candidate=snapshot.authored;candidate.SetWidthMetres(width);context.Expect(gesture.Update(f.Capture(id),candidate,reason),"Each valid drag update stays detached.");}
			context.Expect(f.Payload(id)==before&&f.queue.Empty()&&f.history.GetUndoDepth()==0,"Preview must not mutate live Water, enqueue edits or create undo entries.");
			auto edit=gesture.Finish(f.Capture(id),"gesture",reason);context.Expect(bool(edit)&&edit->transaction.readSet.componentValues.size()==1,"Release must carry the original exact authored precondition.");
			context.Expect(f.Flush(context,std::move(edit->transaction)).status==TransactionStatus::Committed&&f.history.GetUndoDepth()==1,"One real committed drag should create exactly one undo entry.");
			context.Expect(!gesture.Finish(f.Capture(id),"duplicate",reason)&&f.queue.Empty(),"Second release cannot duplicate the edit.");
			context.Expect(f.Replay(context,true).status==TransactionStatus::Committed&&f.Payload(id)==before,"Actual undo restores the full baseline.");
			context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&f.Payload(id)["boundary"]["poolSizeMetres"][0]==6.0,"Actual redo restores the final drag value.");
		});
		registry.Add("Editor.Water.InvalidInputAndLateFailureRetainAuthoring",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();const auto before=f.Payload(id);auto snapshot=f.Capture(id);Authoring::Gesture gesture;std::string reason;context.Expect(gesture.Begin(snapshot,reason),"Gesture should start.");
			auto invalid=snapshot.authored;invalid.SetWidthMetres(std::numeric_limits<double>::quiet_NaN());
			context.Expect(!gesture.Update(f.Capture(id),invalid,reason)&&!reason.empty()&&!gesture.Draft(),"Invalid preview resets to committed authoring.");
			TransactionalMutationBuilder raw("invalid-native",TransactionOrigin::Editor);raw.ObserveScene(f.objects).ObserveObject(f.objects,id).SetUndoGroup("Invalid Pool").UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"widthMetres",Reflection::Variant{-1.0});
			context.Expect(f.Flush(context,raw.Build()).status!=TransactionStatus::Committed&&f.Payload(id)==before&&f.history.GetUndoDepth()==0,"The real coordinator also rejects invalid final geometry atomically.");
			auto fault=f.Edit(id,4,"late-fault");fault.origin=TransactionOrigin::Test;TransactionWriteOperation name;name.kind=TransactionWriteKind::SetName;name.target=ExistingObject(id);name.stringValue="Must Roll Back";fault.writeSet.operations.push_back(name);fault.injectedFailureOperationIndex=1;
			context.Expect(f.Flush(context,std::move(fault)).status!=TransactionStatus::Committed&&f.Payload(id)==before&&f.objects.getObjectName(*f.objects.getObject(id))=="Pool"&&f.history.GetUndoDepth()==0,"A real later commit fault must roll back the preceding Water write.");
		});
		registry.Add("Editor.Water.StaleSameBodyEditRejectsAtProtectedFlush",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();auto pending=f.Edit(id,4,"old-gesture");auto newer=f.Edit(id,3,"newer");newer.origin=TransactionOrigin::Test;
			context.Expect(f.Flush(context,std::move(newer),false).status==TransactionStatus::Committed,"A genuine newer value should be visible first.");
			context.Expect(f.Flush(context,std::move(pending)).status!=TransactionStatus::Committed&&f.Payload(id)["boundary"]["poolSizeMetres"][0]==3.0&&f.history.GetUndoDepth()==0,"A queued gesture cannot overwrite a same-body value changed before its boundary.");
		});
		registry.Add("Editor.Water.ReattachmentCannotReviveQueuedGesture",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();auto pending=f.Edit(id,4,"stale-attachment");const auto object=*f.objects.getObject(id);
			f.objects.RemoveComponent<WaterBodyComponent>(object);f.objects.AddComponent<WaterBodyComponent>(object);
			context.Expect(f.Flush(context,std::move(pending)).status!=TransactionStatus::Committed&&f.Payload(id)["boundary"]["poolSizeMetres"][0]==2.0&&f.history.GetUndoDepth()==0,"Equal defaults on a new attachment cannot satisfy the old gesture lifetime.");
		});
		registry.Add("Editor.Water.SaveReloadPreservesInactiveBoundary",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);auto source=f.Capture(id);auto candidate=source.authored;candidate.active=false;candidate.priority=7;candidate.boundary.poolSizeMetres={6,4};candidate.boundary.yawRadians=.35;candidate.boundary.waterlineMetres=.25;candidate.boundary.bottomDepthMetres=2.125;
			candidate.boundary.outer.vertices={{-3,-2},{3,-2},{3,2},{-3,2}};Water::WaterRing hole;hole.vertices={{-.5,-.5},{-.5,.5},{.5,.5},{.5,-.5}};candidate.boundary.cutouts={hole};std::string reason;
			auto edit=Authoring::BuildPoolEdit(source,candidate,"authored-boundary","Edit Water Boundary",reason);context.Expect(bool(edit)&&f.Flush(context,std::move(edit->transaction)).status==TransactionStatus::Committed,"Complex inactive authoring must pass the real whole-candidate validator.");
			const auto expected=f.Payload(id);context.Expect(f.scenes.SaveScene(),"Actual scene save must succeed.");nlohmann::json document;{std::ifstream input(f.scenePath);input>>document;}
			const auto& saved=document["objects"][0]["components"]["WaterBodyComponent"];context.Expect(saved==expected&&!saved.contains("triangles")&&!saved.contains("publicationRevision"),"Only exact durable Water data belongs in saved bytes.");
			f.history.Clear();f.scenes.UnloadAll();f.scenes.BeginLoadSession();const auto scene=f.scenes.LoadScene(f.scenePath);context.Expect(scene!=EMPTY_UUID&&f.scenes.SetActiveScene(scene),"Real scene manager must reload saved Water.");
			context.Expect(f.objects.getObject(id).has_value()&&f.Payload(id)==expected,"Reload must restore UUID, active, doubles, order and cutouts.");
		});
		registry.Add("Editor.Water.DeleteUndoRestoresValidatedBoundary",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);auto edit=f.Edit(id,6,"wide");context.Expect(f.Flush(context,std::move(edit)).status==TransactionStatus::Committed,"Width edit must commit.");f.history.Clear();const auto expected=f.Payload(id);
			TransactionalMutationBuilder remove("remove-pool",TransactionOrigin::Editor);remove.ObserveScene(f.objects).ObserveObject(f.objects,id).SetUndoGroup("Delete Water Pool").DeleteObject(id);
			context.Expect(f.Flush(context,remove.Build()).status==TransactionStatus::Committed&&!f.objects.getObject(id),"Actual delete must retire the body object.");
			context.Expect(f.Replay(context,true).status==TransactionStatus::Committed&&f.Payload(id)==expected,"Undo uses actual prepared snapshot restoration and Water codec.");
			context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&!f.objects.getObject(id),"Redo must delete the same restored UUID.");
		});
		registry.Add("Editor.Water.PendingUndoRejectsNewerAuthoredValue",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();context.Expect(f.Flush(context,f.Edit(id,4,"edit-before-undo")).status==TransactionStatus::Committed,"A real edit must enter history.");
			f.history.Undo();auto newer=f.Edit(id,5,"newer-during-undo");newer.origin=TransactionOrigin::Test;
			context.Expect(CommitTransaction(f.objects,newer).status==TransactionStatus::Committed,"Intervening authored value must really commit before pending replay.");
			const auto batch=f.queue.Apply(f.objects,"stale undo flush");const auto receipts=f.queue.DrainCompletedEditorTransactions();
			context.Expect(batch.transactionResults.size()==1&&receipts.size()==1&&receipts.front().result.status!=TransactionStatus::Committed,"Pending history must retain a fresh exact Water baseline at replay admission.");
			context.Expect(f.history.CompleteDeferredReplay(receipts.front().result)&&f.Payload(id)["boundary"]["poolSizeMetres"][0]==5.0&&f.history.GetUndoDepth()==1&&f.history.GetRedoDepth()==0,"Rejected replay must preserve the newer value and restore the history cursor.");
		});
		registry.Add("Editor.Water.OpticsControlsUseWholeCandidateAndHistory",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();auto source=f.Capture(id);
			context.Expect(source.authored.appearance==Water::WaterAppearanceSettings{},"Pool uses the actual frozen optical defaults.");
			auto candidate=source.authored;auto& a=candidate.appearance;a.surfaceColorLinear={.1f,.2f,.3f};a.surfaceOpacity=.7f;a.absorptionPerMetre={1,2,3};a.indexOfRefraction=1.4f;a.smoothness=.8f;a.reflectionStrength=.6f;a.refractionStrength=.5f;a.causticsStrength=.2f;a.underwaterColorLinear={.03f,.06f,.12f};a.visibilityMetres=12;
			std::string reason;auto edit=Authoring::BuildPoolEdit(source,candidate,"optics-controls","Edit Pool Appearance",reason);
			context.Expect(bool(edit)&&edit->transaction.writeSet.operations.size()==11,"One candidate includes boundary plus all ten changed typed optical accessors.");
			context.Expect(f.Flush(context,std::move(edit->transaction)).status==TransactionStatus::Committed&&f.history.GetUndoDepth()==1,"One real appearance Apply creates one durable history record.");
			context.Expect(f.Capture(id).authored.appearance==a,"Actual component stores the requested linear and metric values.");
			context.Expect(f.Replay(context,true).status==TransactionStatus::Committed&&f.Capture(id).authored.appearance==source.authored.appearance,"Real undo restores complete optics.");
			context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&f.Capture(id).authored.appearance==a,"Real redo restores complete optics.");
			context.Expect(f.scenes.SaveScene(),"Real scene save must persist typed appearance.");f.history.Clear();f.scenes.UnloadAll();f.scenes.BeginLoadSession();const auto scene=f.scenes.LoadScene(f.scenePath);
			context.Expect(scene!=EMPTY_UUID&&f.scenes.SetActiveScene(scene)&&f.Capture(id).authored.appearance==a,"Real disk reload must preserve all optical controls.");
		});
		registry.Add("Editor.Water.InvalidOpticsRejectWholeCandidate",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();const auto before=f.Payload(id);auto source=f.Capture(id);auto candidate=source.authored;candidate.appearance.surfaceColorLinear.x=std::numeric_limits<float>::quiet_NaN();std::string reason;
			context.Expect(!Authoring::BuildPoolEdit(source,candidate,"invalid-control","Invalid Appearance",reason)&&!reason.empty(),"Detached controls cannot admit nonfinite color.");
			TransactionalMutationBuilder raw("invalid-optics-native",TransactionOrigin::Editor);raw.ObserveScene(f.objects).ObserveObject(f.objects,id).SetUndoGroup("Invalid Appearance")
				.UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"surfaceOpacity",Reflection::Variant{.5f})
				.UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"visibilityMetres",Reflection::Variant{0.0f});
			context.Expect(f.Flush(context,raw.Build()).status!=TransactionStatus::Committed&&f.Payload(id)==before&&f.history.GetUndoDepth()==0,"Native final validation rejects the entire invalid optics batch, including preceding valid opacity.");
		});
		registry.Add("Editor.Water.NewAppearanceRejectsOlderShapeGesture",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();auto pending=f.Edit(id,4,"old-shape-before-optics");auto source=f.Capture(id);auto candidate=source.authored;candidate.appearance.reflectionStrength=.2f;std::string reason;
			auto newer=Authoring::BuildPoolEdit(source,candidate,"newer-optics","New Appearance",reason);context.Expect(bool(newer),"Real optical candidate should prepare.");newer->transaction.origin=TransactionOrigin::Test;
			context.Expect(f.Flush(context,std::move(newer->transaction),false).status==TransactionStatus::Committed,"Newer appearance must really commit first.");
			context.Expect(f.Flush(context,std::move(pending)).status!=TransactionStatus::Committed&&f.Capture(id).authored.GetWidthMetres()==2&&f.Capture(id).authored.appearance.reflectionStrength==.2f&&f.history.GetUndoDepth()==0,"Same-body precondition includes appearance and preserves newer controls.");
		});
		registry.Add("Editor.Water.PendingControlsUseRealTerminalReceipts",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();auto source=f.Capture(id);auto candidate=source.authored;candidate.appearance.visibilityMetres=13;std::string reason;Authoring::PendingEdits pending;
			auto edit=Authoring::BuildPoolEdit(source,candidate,"pending-controls","Edit Visibility",reason);context.Expect(bool(edit)&&pending.Enqueue(std::move(*edit),f.queue,reason),"UI tracker reserves a real editor request before queue admission.");
			context.Expect(pending.IsPendingFor(source.target)&&f.Capture(id).authored.appearance.visibilityMetres==25&&f.history.GetUndoDepth()==0,"Pending request cannot masquerade as live data/history.");
			const auto first=f.queue.Apply(f.objects,"T023 controls flush");const auto receipts=f.queue.DrainCompletedEditorTransactions();
			context.Expect(first.transactionResults.size()==1&&receipts.size()==1&&receipts.front().result.status==TransactionStatus::Committed,"The real queue supplies the committed control receipt.");
			context.Expect(f.history.RecordCommittedTransaction(receipts.front().transaction,receipts.front().result)&&pending.Observe(receipts.front()).has_value()&&!pending.IsPendingFor(source.target)&&f.Capture(id).authored.appearance.visibilityMetres==13,"Only actual receipt settles Pending and records history.");
			context.Expect(!pending.Observe(receipts.front()),"Retrying the real receipt is idempotent.");
			source=f.Capture(id);candidate=source.authored;candidate.appearance.visibilityMetres=14;edit=Authoring::BuildPoolEdit(source,candidate,"stale-controls","Edit Visibility",reason);context.Expect(bool(edit)&&pending.Enqueue(std::move(*edit),f.queue,reason),"Second request should queue.");
			TransactionalMutationBuilder newer("other-optical-field",TransactionOrigin::Test);newer.UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"surfaceOpacity",Reflection::Variant{.5f});context.Expect(CommitTransaction(f.objects,newer.Build()).status==TransactionStatus::Committed,"An actual same-body optical edit becomes visible first.");
			const auto failed=f.queue.Apply(f.objects,"stale control flush");const auto rejected=f.queue.DrainCompletedEditorTransactions();
			context.Expect(failed.transactionResults.size()==1&&rejected.size()==1&&rejected.front().result.status!=TransactionStatus::Committed&&pending.Observe(rejected.front()).has_value()&&!pending.IsPendingFor(source.target),"A real rejection also terminalizes UI pending state.");
			context.Expect(f.Capture(id).authored.appearance.visibilityMetres==13&&f.Capture(id).authored.appearance.surfaceOpacity==.5f&&f.history.GetUndoDepth()==1,"Rejected controls preserve latest accepted data and do not add undo.");
		});
		registry.Add("Editor.Water.OutdoorPointHandlesStageTypedCommitAndHistory",[](TestContext& context){
			for(const auto kind:{Authoring::OutdoorPointKind::LakeShoreline,Authoring::OutdoorPointKind::LakeCutout,Authoring::OutdoorPointKind::RiverKnot,Authoring::OutdoorPointKind::OceanExclusion}){
				Fixture f(context);std::string reason;const auto preset=kind==Authoring::OutdoorPointKind::RiverKnot?Water::WaterPreset::River:(kind==Authoring::OutdoorPointKind::OceanExclusion?Water::WaterPreset::Ocean:Water::WaterPreset::Lake);
				auto creation=Authoring::BuildOutdoorCreation(f.CreateContext(),preset,"create-outdoor-point",reason);context.Expect(bool(creation),"Actual native outdoor defaults prepare.");if(!creation)continue;
				const auto created=f.Flush(context,std::move(creation->transaction));context.Expect(created.status==TransactionStatus::Committed,"Actual queue must create the requested preset.");if(created.status!=TransactionStatus::Committed)continue;const auto id=created.createdObjects.at(creation->localObjectId);
				if(kind==Authoring::OutdoorPointKind::LakeCutout||kind==Authoring::OutdoorPointKind::OceanExclusion){auto source=f.Capture(id);auto candidate=source.authored;Water::WaterRing ring{{{-.5,-.5},{.5,-.5},{0,.5}}};if(kind==Authoring::OutdoorPointKind::LakeCutout)candidate.boundary.cutouts.push_back(ring);else candidate.oceanExclusions.push_back(ring);
					auto seed=Authoring::BuildOutdoorEdit(source,candidate,"seed-outdoor-contour","Seed contour",reason);context.Expect(bool(seed),"Real typed contour seed must prepare.");if(!seed)continue;context.Expect(f.Flush(context,std::move(seed->transaction)).status==TransactionStatus::Committed,"Real contour seed commits.");}
				f.history.Clear();const auto source=f.Capture(id);Authoring::OutdoorPointGesture gesture;const Authoring::OutdoorPointAddress address{kind,0,0};context.Expect(gesture.Begin(source,address,reason),"Canonical point gesture begins from actual protected source.");const auto point=gesture.Point(reason);context.Expect(bool(point),"Actual authored point resolves canonically.");if(!point)continue;
				const auto destination=ApplyWorldDelta(*point,{{},{.1,kind==Authoring::OutdoorPointKind::RiverKnot?.25:0,0}});context.Expect(destination.Succeeded()&&gesture.Update(source,destination.position,reason),"Real detached point update validates complete native geometry.");
				const auto before=f.Payload(id);auto edit=gesture.Finish(f.Capture(id),"commit-outdoor-point",reason);context.Expect(bool(edit),"One release produces a typed edit.");if(!edit)continue;
				context.Expect(edit->transaction.readSet.componentValues.size()==1&&std::all_of(edit->transaction.writeSet.operations.begin(),edit->transaction.writeSet.operations.end(),[](const auto& op){return op.kind==TransactionWriteKind::UpdateComponentProperty;}),"Point staging retains one exact authored condition and typed property writes only.");
				context.Expect(f.Payload(id)==before&&f.history.GetUndoDepth()==0&&f.queue.Empty(),"Detached preview is invisible until actual queue admission.");
				context.Expect(f.Flush(context,std::move(edit->transaction)).status==TransactionStatus::Committed&&f.history.GetUndoDepth()==1,"Actual release commits once and records one real undo.");const auto after=f.Payload(id);context.Expect(after!=before,"Actual native authored payload changed.");
				context.Expect(!gesture.Finish(f.Capture(id),"duplicate-release",reason),"A second release cannot stage another edit.");
				context.Expect(f.Replay(context,true).status==TransactionStatus::Committed&&f.Payload(id)==before,"Real queued undo restores the point.");context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&f.Payload(id)==after,"Real queued redo restores the accepted point.");
			}
		});
		registry.Add("Editor.Water.OutdoorPointStaleAndInvalidGesturesStayDetached",[](TestContext& context){
			Fixture f(context);std::string reason;auto creation=Authoring::BuildOutdoorCreation(f.CreateContext(),Water::WaterPreset::River,"river-invalid-handle",reason);context.Expect(bool(creation),"Actual River defaults prepare.");if(!creation)return;const auto created=f.Flush(context,std::move(creation->transaction));if(created.status!=TransactionStatus::Committed)return;const auto id=created.createdObjects.at(creation->localObjectId);f.history.Clear();auto source=f.Capture(id);const auto before=f.Payload(id);
			Authoring::OutdoorPointGesture gesture;context.Expect(gesture.Begin(source,{Authoring::OutdoorPointKind::RiverKnot,0,0},reason),"Begin genuine River point edit.");const auto coincident=Authoring::ResolveOutdoorPoint(source,source.authored,{Authoring::OutdoorPointKind::RiverKnot,0,1},reason);context.Expect(coincident&&!gesture.Update(source,*coincident,reason)&&!gesture.Draft(),"Native geometry rejects a collapsed segment and cancels preview.");context.Expect(f.Payload(id)==before&&f.history.GetUndoDepth()==0&&f.queue.Empty(),"Invalid gesture has no live/undo/queued partial write.");
			context.Expect(gesture.Begin(source,{Authoring::OutdoorPointKind::RiverKnot,0,0},reason),"Begin another genuine gesture.");auto candidate=source.authored;candidate.priority=7;auto newer=Authoring::BuildOutdoorEdit(source,candidate,"newer-outdoor-priority","Other edit",reason);context.Expect(bool(newer),"Actual newer edit prepares.");if(!newer)return;context.Expect(f.Flush(context,std::move(newer->transaction)).status==TransactionStatus::Committed,"Actual newer edit commits first.");
			context.Expect(!gesture.Finish(f.Capture(id),"stale-outdoor-release",reason)&&f.Capture(id).authored.priority==7&&f.queue.Empty(),"Stale release retains the real newer complete value.");
		});
		registry.Add("Editor.Water.DisabledOutdoorPointEditDoesNotEnableBody",[](TestContext& context){
			Fixture f(context);std::string reason;auto creation=Authoring::BuildOutdoorCreation(f.CreateContext(),Water::WaterPreset::Lake,"disabled-lake-handle",reason);context.Expect(bool(creation),"Actual Lake defaults prepare.");if(!creation)return;const auto created=f.Flush(context,std::move(creation->transaction));if(created.status!=TransactionStatus::Committed)return;const auto id=created.createdObjects.at(creation->localObjectId);auto source=f.Capture(id);auto candidate=source.authored;candidate.active=false;
			auto disable=Authoring::BuildOutdoorEdit(source,candidate,"disable-lake","Disable Lake",reason);context.Expect(bool(disable),"Real inactive candidate prepares.");if(!disable)return;context.Expect(f.Flush(context,std::move(disable->transaction)).status==TransactionStatus::Committed,"Actual disable commits.");f.history.Clear();source=f.Capture(id);Authoring::OutdoorPointGesture gesture;context.Expect(gesture.Begin(source,{Authoring::OutdoorPointKind::LakeShoreline,0,0},reason),"Inactive authored shape remains legitimately editable.");const auto point=gesture.Point(reason);if(!point)return;const auto moved=ApplyWorldDelta(*point,{{},{.1,0,0}});context.Expect(moved.Succeeded()&&gesture.Update(source,moved.position,reason),"Inactive point preview validates.");auto edit=gesture.Finish(source,"inactive-point",reason);context.Expect(bool(edit),"Inactive release stages actual typed edit.");if(!edit)return;
			context.Expect(f.Flush(context,std::move(edit->transaction)).status==TransactionStatus::Committed&&!f.Capture(id).authored.active&&f.history.GetUndoDepth()==1,"Actual point commit preserves disabled enablement and one history record.");
		});
		registry.Add("Editor.Water.OutdoorPointUsesCanonicalWaterlineAnchor",[](TestContext& context){
			Fixture f(context);std::string reason;auto creation=Authoring::BuildOutdoorCreation(f.CreateContext(),Water::WaterPreset::River,"large-waterline-handle",reason);context.Expect(bool(creation),"Native River defaults prepare.");if(!creation)return;const auto created=f.Flush(context,std::move(creation->transaction));if(created.status!=TransactionStatus::Committed)return;const auto id=created.createdObjects.at(creation->localObjectId);auto source=f.Capture(id);auto candidate=source.authored;
			candidate.boundary.waterlineMetres=1e15;candidate.river.knots[0].elevationMetres=.03125;auto authored=Authoring::BuildOutdoorEdit(source,candidate,"canonical-river-height","Canonical waterline",reason);context.Expect(bool(authored),"Native complete authoring accepts canonical distant waterline.");if(!authored)return;context.Expect(f.Flush(context,std::move(authored->transaction)).status==TransactionStatus::Committed,"Real typed candidate commits.");source=f.Capture(id);
			const auto prepared=Water::PrepareAuthoredWaterRiver(source.authored.river,source.authored.boundary,source.target.pose.position);const auto point=Authoring::ResolveOutdoorPoint(source,source.authored,{Authoring::OutdoorPointKind::RiverKnot,0,0},reason);context.Expect(prepared.Succeeded()&&point.has_value(),"Native preparation and handle both retain legitimate canonical positions.");if(!prepared.Succeeded()||!point)return;
			const auto relative=LocalizeWorldPosition(*point,prepared.river->anchor,2*Water::kMaximumWaterBoundaryCoordinateMetres);context.Expect(relative.Succeeded()&&relative.offsetMetres.y==.03125,"Handle retains sub-ULP knot elevation relative to the real native waterline anchor.");
		});
		registry.Add("Editor.Water.OutdoorWaveControlsUseTypedCommitUndoAndReopen",[](TestContext& context){
			// Exercise the same typed candidate, actual queue, history and scene codec
			// as Inspector Apply. This does not claim a solver or rendered wave result.
			Fixture f(context);std::string reason;auto creation=Authoring::BuildOutdoorCreation(f.CreateContext(),Water::WaterPreset::Ocean,"wave-ocean",reason);
			context.Expect(bool(creation),"Native Ocean defaults prepare.");if(!creation)return;const auto created=f.Flush(context,std::move(creation->transaction));context.Expect(created.status==TransactionStatus::Committed,"Ocean creation commits through actual queue.");if(created.status!=TransactionStatus::Committed)return;const auto id=created.createdObjects.at(creation->localObjectId);f.history.Clear();
			auto source=f.Capture(id);const auto before=f.Payload(id);auto candidate=source.authored;candidate.waves.still=false;candidate.waves.swellEnabled=true;candidate.waves.windEnabled=true;candidate.waves.meanCurrentEnabled=false;candidate.waves.referenceDepthMetres=12;
			context.Expect(!candidate.waves.swell.empty()&&!candidate.waves.wind.empty(),"Explicit Ocean creation retains both deterministic authored bands.");if(candidate.waves.swell.empty()||candidate.waves.wind.empty())return;candidate.waves.swell.front().amplitudeMetres=.21;
			auto edit=Authoring::BuildOutdoorEdit(source,candidate,"wave-apply","Edit authored waves",reason);context.Expect(bool(edit),"Typed complete wave settings prepare.");if(!edit)return;
			context.Expect(edit->transaction.readSet.componentValues.size()==1&&std::all_of(edit->transaction.writeSet.operations.begin(),edit->transaction.writeSet.operations.end(),[](const auto& op){return op.kind==TransactionWriteKind::UpdateComponentProperty;}),"Wave controls retain exact authored read condition and typed properties.");
			context.Expect(f.Payload(id)==before&&f.queue.Empty()&&f.history.GetUndoDepth()==0,"Detached wave edits have no live effect.");context.Expect(f.Flush(context,std::move(edit->transaction)).status==TransactionStatus::Committed&&f.history.GetUndoDepth()==1,"Actual wave Apply commits one history entry.");const auto after=f.Payload(id);context.Expect(after!=before&&Water::SameWaterAuthoredWaves(f.Capture(id).authored.waves,candidate.waves),"Accepted durable bands equal the full typed candidate.");
			context.Expect(f.Replay(context,true).status==TransactionStatus::Committed&&f.Payload(id)==before,"Real queued undo restores all wave values.");context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&f.Payload(id)==after,"Real queued redo restores authored wave settings.");
			// Invalid dormant rows also reject; another valid property cannot leak.
			source=f.Capture(id);auto invalid=source.authored;invalid.priority=99;invalid.waves.windEnabled=false;invalid.waves.wind.front().amplitudeMetres=std::numeric_limits<double>::quiet_NaN();context.Expect(!Authoring::BuildOutdoorEdit(source,invalid,"invalid-wave","Invalid waves",reason)&&f.Payload(id)==after&&f.queue.Empty(),"Invalid dormant wave row rejects the entire detached candidate.");
			context.Expect(f.scenes.SaveScene(),"Real scene save persists authored waves.");f.history.Clear();f.scenes.UnloadAll();f.scenes.BeginLoadSession();const auto scene=f.scenes.LoadScene(f.scenePath);context.Expect(scene!=EMPTY_UUID&&f.scenes.SetActiveScene(scene),"Real scene manager reopens saved Ocean.");context.Expect(f.objects.getObject(id).has_value()&&f.Payload(id)==after,"Reopen preserves exact wave enable flags, bands, values and disabled mean current.");
		});
		registry.Add("Editor.Water.QualityCodecDefaultsAndIndependentChannels",[](TestContext& context){
			// Old scenes omit the optional quality field; complete decoding retains
			// legacy work defaults without coupling the three optical channels.
			WaterBodyComponent original;auto legacy=WaterBodyComponent::SerializeAuthored(original);legacy.erase("quality");WaterBodyComponent loaded;
			context.Expect(WaterBodyComponent::DeserializeAuthored(loaded,legacy)&&loaded.quality==Water::WaterQualitySettings{},"Missing legacy quality uses unchanged defaults.");
			for(unsigned bits=0;bits<8;++bits){Water::WaterQualitySettings expected;expected.waveTriangleBudget=2048;expected.localDisturbanceTriangleBudget=4096;expected.reflectionEnabled=(bits&1)!=0;expected.foamEnabled=(bits&2)!=0;expected.causticsEnabled=(bits&4)!=0;
				auto json=Water::WriteWaterQuality(expected);Water::WaterQualitySettings decoded;context.Expect(Water::ReadWaterQuality(decoded,json)&&decoded==expected,"Every independent channel tuple and both budgets roundtrip exactly.");
				const auto before=decoded;for(const nlohmann::json invalid:{nlohmann::json(0),nlohmann::json(-1),nlohmann::json(1.5),nlohmann::json(true),nlohmann::json(UINT64_MAX)}){auto bad=json;bad["waveTriangleBudget"]=invalid;context.Expect(!Water::ReadWaterQuality(decoded,bad)&&decoded==before,"Invalid budget leaves the whole decoded value unchanged.");}
				auto bad=json;bad["foamEnabled"]=1;context.Expect(!Water::ReadWaterQuality(decoded,bad)&&decoded==before,"Numeric enable alias cannot partially change quality.");bad=json;bad["schemaVersion"]=2;context.Expect(!Water::ReadWaterQuality(decoded,bad)&&decoded==before,"Unknown quality version retains old destination.");
			}
		});
		registry.Add("Editor.Water.QualityTypedApplyUndoAndReopen",[](TestContext& context){
			// The actual Inspector builders, queue, history and scene serializer are
			// exercised for both finite Pool and outdoor authoring paths.
			Fixture f(context);std::string reason;const auto pool=f.CreatePool(context);auto creation=Authoring::BuildOutdoorCreation(f.CreateContext(),Water::WaterPreset::Lake,"quality-lake",reason);context.Expect(bool(creation),"Lake defaults prepare.");if(!creation)return;const auto created=f.Flush(context,std::move(creation->transaction));if(created.status!=TransactionStatus::Committed)return;const auto lake=created.createdObjects.at(creation->localObjectId);
			for(const auto id:{pool,lake}){f.history.Clear();const auto source=f.Capture(id);const auto before=f.Payload(id);auto candidate=source.authored;candidate.quality.waveTriangleBudget=8192;candidate.quality.localDisturbanceTriangleBudget=16384;candidate.quality.reflectionEnabled=false;candidate.quality.foamEnabled=true;candidate.quality.causticsEnabled=false;
				auto edit=id==pool?Authoring::BuildPoolEdit(source,candidate,"pool-quality","Water quality",reason):Authoring::BuildOutdoorEdit(source,candidate,"lake-quality","Water quality",reason);context.Expect(bool(edit),"Complete typed quality prepares for this preset.");if(!edit)return;
				context.Expect(f.Payload(id)==before&&f.queue.Empty(),"Detached requested quality does not modify accepted authoring.");context.Expect(f.Flush(context,std::move(edit->transaction)).status==TransactionStatus::Committed&&f.history.GetUndoDepth()==1,"One complete quality Apply commits one history entry.");const auto after=f.Payload(id);
				context.Expect(f.Capture(id).authored.quality==candidate.quality&&f.Capture(id).authored.appearance==source.authored.appearance,"Quality channels persist independently and retain appearance strengths.");
				context.Expect(f.Replay(context,true).status==TransactionStatus::Committed&&f.Payload(id)==before,"Undo restores exact complete quality.");context.Expect(f.Replay(context,false).status==TransactionStatus::Committed&&f.Payload(id)==after,"Redo restores exact requested tuple.");}
			const auto poolPayload=f.Payload(pool),lakePayload=f.Payload(lake);context.Expect(f.scenes.SaveScene(),"Quality scene saves through native codec.");f.history.Clear();f.scenes.UnloadAll();f.scenes.BeginLoadSession();const auto scene=f.scenes.LoadScene(f.scenePath);context.Expect(scene!=EMPTY_UUID&&f.scenes.SetActiveScene(scene),"Saved quality scene reopens.");context.Expect(f.Payload(pool)==poolPayload&&f.Payload(lake)==lakePayload,"Reopen retains complete independent quality and other authored values.");
		});
		registry.Add("Editor.Water.InvalidQualityRejectsWholeTypedBatch",[](TestContext& context){
			Fixture f(context);const auto id=f.CreatePool(context);f.history.Clear();const auto before=f.Payload(id);const auto source=f.Capture(id);auto candidate=source.authored;candidate.priority=9;candidate.quality.localDisturbanceTriangleBudget=Water::kMaximumWaterQualityDisturbanceTriangles+1;std::string reason;
			context.Expect(!Authoring::BuildPoolEdit(source,candidate,"invalid-quality-ui","Invalid quality",reason)&&f.Payload(id)==before&&f.queue.Empty(),"Inspector rejects entire invalid detached candidate.");
			// Bypass the UI validator deliberately: the real protected coordinator
			// must still roll back an earlier valid write in the same typed batch.
			TransactionalMutationBuilder batch("invalid-quality-transaction",TransactionOrigin::Editor);batch.UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"priority",Reflection::Variant{std::int32_t{9}}).UpdateComponentProperty(id,std::string(WaterBodyComponent::kComponentName),"quality",Reflection::Variant{candidate.quality});
			const auto rejected=f.Flush(context,batch.Build());context.Expect(rejected.status==TransactionStatus::Rejected&&f.Payload(id)==before&&f.history.GetUndoDepth()==0,"Invalid quality atomically rejects priority and quality without history.");
		});

	}
}
