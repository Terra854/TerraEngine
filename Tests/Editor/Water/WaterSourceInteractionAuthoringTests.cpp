// Real typed editor queue/history regression. Setup has no renderer or GPU;
// Apply, rollback and undo finish only through actual protected queue receipts.
#include "TestHarness.h"
#include "Tests/Engine/Runtime/CorrectnessTestSupport.h"
#include "Editor/TerraEngine-Editor/Windows/WaterInteractionSourceControls.h"
#include "Editor/TerraEngine-Editor/Subsystems/UndoRedoSystem.h"
#include "Core/Object/ComponentRegistry.h"
#include "Core/Object/ObjectManager.h"
#include "Scene/SceneManager.h"
#include "Scene/Serializer.h"
#include "Scripting/ScriptingSystem.h"
#include <fstream>
#include <limits>
namespace TerraEngine::EditorTests
{
	namespace
	{
		using namespace Scene;
		namespace Controls = Editor::WaterControlAuthoring;
		struct Fixture
		{
			Tests::Correctness::DisposableFixturePath paths;
			ObjectManager& objects = ObjectManager::instance();
			SceneMutationQueue& queue = SceneMutationQueue::Instance();
			UndoRedoSystem& history = UndoRedoSystem::Instance();
			SceneManager& scenes = SceneManager::Instance();
			std::filesystem::path previousRoot = scenes.GetSceneRoot(), scenePath;
			explicit Fixture(TestContext& t)
			{
				ComponentRegistry::RegisterAllComponents();
				ScriptingSystem::Instance().SetRunning(false);
				queue.Clear();
				history.Clear();
				scenes.UnloadAll();
				scenes.BeginLoadSession();
				objects.clear();
				auto assets = paths.Child("Assets");
				std::filesystem::create_directories(assets / "Scenes");
				scenes.SetSceneRoot(assets);
				scenePath = assets / "Scenes/Controls.tescene";
				{
					std::ofstream file(scenePath);
					file << nlohmann::json{{"format", "TerraSceneUnboundedV1"},
										   {"name", "Water Controls"},
										   {"objects", nlohmann::json::array()}}
								.dump();
				}
				const auto scene = scenes.LoadScene(scenePath);
				t.Expect(scene != EMPTY_UUID && scenes.SetActiveScene(scene),
						 "Actual disposable scene must become active.");
			}
			~Fixture()
			{
				history.Clear();
				queue.Clear();
				scenes.UnloadAll();
				objects.clear();
				scenes.SetSceneRoot(previousRoot);
			}
			TransactionResult Flush(TestContext& t, Transaction tx, bool record = true,
									Controls::Pending* pending = nullptr)
			{
				queue.EnqueueTransaction(std::move(tx));
				return Apply(t, record, pending);
			}
			TransactionResult Apply(TestContext& t, bool record = true, Controls::Pending* pending = nullptr)
			{
				auto batch = queue.Apply(objects, "Water control protected test flush");
				auto completions = queue.DrainCompletedEditorTransactions();
				t.Expect(batch.transactionResults.size() == 1, "One queued transaction must have one real result.");
				for (const auto& c : completions)
				{
					if (pending)
						t.Expect(pending->Observe(c).has_value(),
								 "Exact real editor receipt settles pending control feedback.");
					if (record && c.result.status == TransactionStatus::Committed)
						t.Expect(history.RecordCommittedTransaction(c.transaction, c.result),
								 "One committed edit enters history exactly once.");
				}
				return batch.transactionResults.front();
			}
			UUID Create(TestContext& t, Controls::Kind kind, std::string tx)
			{
				const auto object = objects.createObject("Control");
				const auto id = objects.getUUID(object);
				std::string why;
				auto add = Controls::BuildMembership(objects, id, kind, true, std::move(tx), why);
				t.Expect(bool(add), "Actual typed Water control registration allows Add.");
				t.Expect(Flush(t, std::move(add->transaction), false).status == TransactionStatus::Committed,
						 "Actual component Add must commit.");
				history.Clear();
				return id;
			}
			TransactionResult Replay(TestContext& t, bool undo)
			{
				if (undo)
					history.Undo();
				else
					history.Redo();
				t.Expect(!queue.Empty(), "History queues actual replay.");
				const auto batch = queue.Apply(objects, "Water control history boundary");
				const auto completed = queue.DrainCompletedEditorTransactions();
				t.Expect(batch.transactionResults.size() == 1 && completed.size() == 1 &&
							 history.CompleteDeferredReplay(completed.front().result),
						 "Only actual receipt settles history cursor.");
				return completed.front().result;
			}
			nlohmann::json Source(UUID id)
			{
				auto* c = objects.GetComponent<WaterSourceComponent>(*objects.getObject(id));
				auto lock = c->acquireReadLock();
				return WaterSourceComponent::SerializeAuthored(*c);
			}
			nlohmann::json Interaction(UUID id)
			{
				auto* c = objects.GetComponent<WaterInteractionComponent>(*objects.getObject(id));
				auto lock = c->acquireReadLock();
				return WaterInteractionComponent::SerializeAuthored(*c);
			}
		};
	} // namespace
	void RegisterWaterSourceInteractionAuthoringTests(TestRegistry& registry)
	{
		registry.Add(
			"Editor.Water.InteractionApplyUndoRedoUsesRealReceipts",
			[](TestContext& t)
			{
				Fixture f(t);
				const auto id = f.Create(t, Controls::Kind::Interaction, "add-interaction");
				const auto before = f.Interaction(id);
				std::string why;
				auto source = Controls::CaptureInteraction(f.objects, id, why);
				t.Expect(bool(source), "Capture actual Interaction.");
				auto c = source->authored;
				c.active = false;
				c.surfaceContactEnabled = true;
				c.physicsForcesEnabled = true;
				c.samplePointsMetres = {{.1, -.2, .3}};
				auto edit = Controls::BuildEdit(*source, c, "interaction-apply", why);
				t.Expect(bool(edit) && edit->transaction.readSet.componentValues.size() == 1,
						 "All fields include active under one exact authored guard.");
				Controls::Pending pending;
				t.Expect(pending.Enqueue(std::move(*edit), f.queue, why) && pending.IsPending(source->target),
						 "One actual edit is queued pending.");
				t.Expect(f.Interaction(id) == before && f.history.GetUndoDepth() == 0,
						 "Admission changes no live values/history.");
				t.Expect(f.Apply(t, true, &pending).status == TransactionStatus::Committed &&
							 !pending.IsPending(source->target) && f.history.GetUndoDepth() == 1,
						 "Actual accepted flush commits once.");
				const auto after = f.Interaction(id);
				t.Expect(after == WaterInteractionComponent::SerializeAuthored(c),
						 "Committed active/opt-ins/points equal complete candidate.");
				t.Expect(f.Replay(t, true).status == TransactionStatus::Committed && f.Interaction(id) == before,
						 "Undo restores complete Interaction.");
				t.Expect(f.Replay(t, false).status == TransactionStatus::Committed && f.Interaction(id) == after,
						 "Redo restores inactive authored candidate.");
			});
		registry.Add("Editor.Water.SourceApplyUndoRedoPreservesCoupledValues",
					 [](TestContext& t)
					 {
						 Fixture f(t);
						 const auto id = f.Create(t, Controls::Kind::Source, "add-source");
						 const auto before = f.Source(id);
						 std::string why;
						 auto source = Controls::CaptureSource(f.objects, id, why);
						 auto c = source->authored;
						 c.active = false;
						 c.enabled = true;
						 c.localOutletMetres = {1, -2, 3};
						 c.localDirection = {1, 0, 0};
						 c.volumeFlowCubicMetresPerSecond = .002;
						 c.speedMetresPerSecond = 2;
						 auto edit = Controls::BuildEdit(*source, c, "source-apply", why);
						 t.Expect(bool(edit), "Complete valid source candidate prepares.");
						 t.Expect(f.Source(id) == before && f.queue.Empty(), "Detached fields do not mutate scene.");
						 t.Expect(f.Flush(t, std::move(edit->transaction)).status == TransactionStatus::Committed &&
									  f.history.GetUndoDepth() == 1,
								  "One source Apply commits one history entry.");
						 const auto after = f.Source(id);
						 t.Expect(after == WaterSourceComponent::SerializeAuthored(c),
								  "All coupled source values persisted.");
						 t.Expect(f.Replay(t, true).status == TransactionStatus::Committed && f.Source(id) == before,
								  "Undo restores full source baseline.");
						 t.Expect(f.Replay(t, false).status == TransactionStatus::Committed && f.Source(id) == after,
								  "Redo restores source without claiming emission.");
						 auto unknown = after;
						 unknown["appearanceResource"] = "e6500000000000000000000000000001";
						 auto destination = c;
						 t.Expect(!WaterSourceComponent::DeserializeAuthored(destination, unknown) &&
									  WaterSourceComponent::MatchesAuthoredValues(destination, c),
								  "Unknown Source asset field is rejected atomically rather than advertised.");
						 t.Expect(f.scenes.SaveScene(), "Save real coupled Source values.");
						 f.history.Clear();
						 f.scenes.UnloadAll();
						 f.scenes.BeginLoadSession();
						 const auto scene = f.scenes.LoadScene(f.scenePath);
						 t.Expect(scene != EMPTY_UUID && f.scenes.SetActiveScene(scene) && f.objects.getObject(id) &&
									  f.Source(id) == after,
								  "Actual scene reload preserves source outlet/direction/flow/speed/enabled/active.");
					 });
		registry.Add(
			"Editor.Water.ControlInvalidCandidatesRejectAtomically",
			[](TestContext& t)
			{
				Fixture f(t);
				const auto sourceId = f.Create(t, Controls::Kind::Source, "source-invalid-add"),
						   interactionId = f.Create(t, Controls::Kind::Interaction, "interaction-invalid-add");
				const auto sourceBefore = f.Source(sourceId), interactionBefore = f.Interaction(interactionId);
				std::string why;
				auto source = Controls::CaptureSource(f.objects, sourceId, why);
				auto bad = source->authored;
				bad.enabled = true;
				bad.volumeFlowCubicMetresPerSecond = .1;
				bad.speedMetresPerSecond = 0;
				t.Expect(!Controls::BuildEdit(*source, bad, "invalid-source-detached", why) && !why.empty() &&
							 f.queue.Empty(),
						 "Cross-field invalid source is rejected before queue admission.");
				TransactionalMutationBuilder raw("invalid-source-native", TransactionOrigin::Editor);
				raw.ObserveScene(f.objects)
					.ObserveObject(f.objects, sourceId)
					.SetUndoGroup("Invalid source")
					.UpdateComponentProperty(sourceId, "WaterSourceComponent", "enabled", Reflection::Variant{true})
					.UpdateComponentProperty(sourceId, "WaterSourceComponent", "speedMetresPerSecond",
											 Reflection::Variant{0.0});
				t.Expect(f.Flush(t, raw.Build()).status != TransactionStatus::Committed &&
							 f.Source(sourceId) == sourceBefore && f.history.GetUndoDepth() == 0,
						 "Native complete validation rolls back sibling enabled write.");
				auto interaction = Controls::CaptureInteraction(f.objects, interactionId, why);
				auto invalid = interaction->authored;
				invalid.surfaceContactEnabled = true;
				invalid.samplePointsMetres.clear();
				t.Expect(!Controls::BuildEdit(*interaction, invalid, "invalid-interaction-detached", why),
						 "Empty contact stencil rejects detached candidate.");
				TransactionalMutationBuilder iraw("invalid-interaction-native", TransactionOrigin::Editor);
				iraw.ObserveScene(f.objects)
					.ObserveObject(f.objects, interactionId)
					.SetUndoGroup("Invalid interaction")
					.UpdateComponentProperty(interactionId, "WaterInteractionComponent", "surfaceContactEnabled",
											 Reflection::Variant{true})
					.UpdateComponentProperty(interactionId, "WaterInteractionComponent", "samplePointsMetres",
											 Reflection::Variant{std::vector<glm::dvec3>{}});
				t.Expect(f.Flush(t, iraw.Build()).status != TransactionStatus::Committed &&
							 f.Interaction(interactionId) == interactionBefore && f.history.GetUndoDepth() == 0,
						 "Native invalid stencil cannot leak sibling opt-in.");
			});
		registry.Add("Editor.Water.SourceLateFailureRestoresExactAuthoring",
					 [](TestContext& t)
					 {
						 Fixture f(t);
						 const auto id = f.Create(t, Controls::Kind::Source, "source-fault-add");
						 const auto before = f.Source(id);
						 std::string why;
						 auto source = Controls::CaptureSource(f.objects, id, why);
						 auto c = source->authored;
						 c.enabled = true;
						 c.speedMetresPerSecond = 2;
						 auto edit = Controls::BuildEdit(*source, c, "source-late-fault", why);
						 t.Expect(bool(edit), "Valid source prepares before injected downstream failure.");
						 auto tx = std::move(edit->transaction);
						 tx.origin = TransactionOrigin::Test;
						 tx.injectedFailureOperationIndex = 1;
						 t.Expect(f.Flush(t, std::move(tx), false).status != TransactionStatus::Committed &&
									  f.Source(id) == before && f.history.GetUndoDepth() == 0,
								  "Actual late native failure restores prior source with no history success.");
					 });
		registry.Add(
			"Editor.Water.ControlSameBodyGuardRejectsStaleButAllowsUnrelatedEdit",
			[](TestContext& t)
			{
				Fixture f(t);
				const auto a = f.Create(t, Controls::Kind::Source, "guard-add-a"),
						   b = f.Create(t, Controls::Kind::Source, "guard-add-b");
				std::string why;
				auto as = Controls::CaptureSource(f.objects, a, why);
				auto ac = as->authored;
				ac.enabled = true;
				auto pending = Controls::BuildEdit(*as, ac, "guard-a", why);
				auto bs = Controls::CaptureSource(f.objects, b, why);
				auto bc = bs->authored;
				bc.speedMetresPerSecond = 2;
				auto other = Controls::BuildEdit(*bs, bc, "guard-b", why);
				t.Expect(f.Flush(t, std::move(other->transaction), false).status == TransactionStatus::Committed &&
							 f.Flush(t, std::move(pending->transaction), false).status == TransactionStatus::Committed,
						 "Unrelated source value changes do not invalidate exact A baseline.");
				auto old = Controls::CaptureSource(f.objects, a, why);
				auto oc = old->authored;
				oc.speedMetresPerSecond = 3;
				auto stale = Controls::BuildEdit(*old, oc, "guard-stale", why);
				auto fresh = old->authored;
				fresh.volumeFlowCubicMetresPerSecond = .003;
				auto newer = Controls::BuildEdit(*old, fresh, "guard-new", why);
				t.Expect(f.Flush(t, std::move(newer->transaction), false).status == TransactionStatus::Committed,
						 "New same-body value commits first.");
				const auto saved = f.Source(a);
				t.Expect(f.Flush(t, std::move(stale->transaction), false).status != TransactionStatus::Committed &&
							 f.Source(a) == saved,
						 "Protected authored guard rejects stale same-body candidate atomically.");
			});
		registry.Add(
			"Editor.Water.InactiveInteractionRemoveUndoAndSaveReload",
			[](TestContext& t)
			{
				Fixture f(t);
				const auto id = f.Create(t, Controls::Kind::Interaction, "inactive-add");
				std::string why;
				auto source = Controls::CaptureInteraction(f.objects, id, why);
				auto c = source->authored;
				c.active = false;
				c.surfaceContactEnabled = true;
				auto edit = Controls::BuildEdit(*source, c, "inactive-values", why);
				t.Expect(bool(edit) &&
							 f.Flush(t, std::move(edit->transaction), false).status == TransactionStatus::Committed,
						 "Native codec supports inactive Interaction authoring.");
				const auto before = f.Interaction(id);
				auto remove = Controls::BuildMembership(f.objects, id, Controls::Kind::Interaction, false,
														"inactive-remove", why);
				t.Expect(bool(remove) &&
							 f.Flush(t, std::move(remove->transaction)).status == TransactionStatus::Committed &&
							 !f.objects.GetComponent<WaterInteractionComponent>(*f.objects.getObject(id)),
						 "Inactive Interaction removes transactionally.");
				t.Expect(f.Replay(t, true).status == TransactionStatus::Committed && f.Interaction(id) == before,
						 "Undo restores inactive component and opt-in values exactly.");
				t.Expect(f.scenes.SaveScene(), "Save real inactive Interaction scene.");
				f.history.Clear();
				f.scenes.UnloadAll();
				f.scenes.BeginLoadSession();
				const auto scene = f.scenes.LoadScene(f.scenePath);
				t.Expect(scene != EMPTY_UUID && f.scenes.SetActiveScene(scene) && f.objects.getObject(id) &&
							 f.Interaction(id) == before,
						 "Actual scene reopen preserves inactive control without fake runtime status.");
			});
	}
} // namespace TerraEngine::EditorTests
