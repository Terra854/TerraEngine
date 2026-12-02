// WaterPublicationTests.cpp - early real scheduler and sealed owner regressions.
// No replacement water publisher is simulated here. Adoption/rollback cases will
// bind the production WaterSystem seam when that owner becomes available.
#include "TestHarness.h"
#include "Core/Scheduling/SystemScheduler.h"
#include "Renderer/Graph/RenderFrameSnapshot.h"

#include <algorithm>
#include <memory>
#include <type_traits>

#if __has_include("Water/WaterSystem.h") && __has_include("Components/WaterBodyComponent.h")
#include "Water/WaterSystem.h"
#include "Components/WaterBodyComponent.h"
#include "Core/Object/ComponentRegistry.h"
#include "Core/Object/ObjectManager.h"
#include "Core/Scheduling/JobGraph.h"
#include "Scene/SceneManager.h"
#include "Scene/SceneMutationQueue.h"
#include "Scene/Serializer.h"
#define TERRA_WATER_TEST_HAS_RUNTIME 1
#else
#define TERRA_WATER_TEST_HAS_RUNTIME 0
#endif

namespace TerraEngine::Tests
{
	namespace
	{
		template<class Snapshot>
		void CheckRetainedPublication(TestContext& context)
		{
			// Dependent detection turns the existing omission into an executable
			// assertion, so this red source does not require nonexistent headers.
			if constexpr(requires(Snapshot value) { value.waterPublication.current; value.waterPublication.previous; })
			{
				using Owner = decltype(Snapshot{}.waterPublication.current);
				using State = std::remove_const_t<typename Owner::element_type>;
				static_assert(std::is_const_v<typename Owner::element_type>);
				auto state = std::make_shared<State>();
				state->sceneGeneration = 7u;
				state->publicationRevision = 11u;
				state->time = {3u, 9u, 0.15};
				Snapshot captured;
				captured.waterPublication.current = state;
				const auto retained = captured;
				captured.waterPublication.current.reset();
				state.reset();
				context.Expect(retained.waterPublication.current != nullptr,
					"A copied sealed frame must retain its actual immutable water state.");
				context.Expect(retained.waterPublication.current->publicationRevision == 11u
					&& retained.waterPublication.current->time.tick == 9u,
					"Clearing another frame owner must not alter the retained water revision or tick.");
			}
			else context.Expect(false, "RenderFrameSnapshot must retain WaterPublication.current and .previous.");
		}
	}

#if TERRA_WATER_TEST_HAS_RUNTIME
	namespace
	{
		// This fixture owns real ECS state and invokes the actual declared jobs.
		// Sequential callback control exposes the protected visibility boundaries;
		// it neither replaces the Water coordinator nor simulates its decisions.
		struct WaterRuntimeFixture
		{
			ObjectManager& objects = ObjectManager::instance();
			Object object;
			UUID id = EMPTY_UUID;
			Water::WaterSystem water;
			WaterRuntimeFixture()
			{
				ComponentRegistry::RegisterAllComponents();
				objects.clear();
				object = objects.createObject("PublicationPool");
				id = objects.getUUID(object);
				objects.AddComponent<WaterBodyComponent>(object);
				water.Initialize();
			}
			~WaterRuntimeFixture() { water.Shutdown(); objects.clear(); }
			WaterBodyComponent& Body() { return *objects.GetComponent<WaterBodyComponent>(object); }
			Scene::Transaction Width(double width)
			{
				return Scene::TransactionalMutationBuilder("water-width", Scene::TransactionOrigin::Test)
					.ObserveScene(objects).ObserveObject(objects, id)
					.UpdateComponentProperty(id, std::string(WaterBodyComponent::kComponentName),
						"widthMetres", Reflection::Variant{width}).Build();
			}
			void ApplyWidth(TestContext& context, double width)
			{
				Scene::SceneMutationQueue queue;
				queue.EnqueueTransaction(Width(width));
				const auto result = queue.Apply(objects, "Water test protected flush");
				context.Expect(result.transactionResults.size() == 1u
					&& result.transactionResults.front().status == Scene::TransactionStatus::Committed,
					"A valid Water property must commit through the real mutation queue.");
			}
			static void Run(TestContext& context, std::vector<Scheduling::FrameWorkloadDeclaration>& work,
				std::string_view suffix)
			{
				const auto found = std::find_if(work.begin(), work.end(), [&](const auto& item) {
					return item.stableDescriptorId.ends_with(suffix);
				});
				context.Expect(found != work.end() && bool(found->work), "A required actual Water workload is missing.");
				Scheduling::JobGraphContext job;
				found->work(job);
			}
			static void Prepare(TestContext& context, std::vector<Scheduling::FrameWorkloadDeclaration>& work)
			{
				Run(context, work, "/Capture");
				for(auto& item : work)
					if(item.workerEligible) { Scheduling::JobGraphContext job; item.work(job); }
			}
			void Publish(TestContext& context)
			{
				auto work = water.DeclareFrameWorkloads(0.0f);
				Prepare(context, work); Run(context, work, "/Commit"); Run(context, work, "/Publish");
				const auto current = water.AcquirePublication().current;
				context.Expect(current && current->bodies.size() == 1u, "The real coordinator must publish the authored pool.");
			}
		};

		void CheckRuntimeCase(TestContext& context, unsigned scenario)
		{
			WaterRuntimeFixture fixture;
			fixture.Publish(context);
			const auto before = fixture.water.AcquirePublication();
			const auto retainedRevision = before.current->publicationRevision;
			const auto retainedTick = before.current->time.tick;
			const auto retainedBoundary = before.current->bodies.front()->boundary;
			if(scenario == 0u)
			{
				auto work = fixture.water.DeclareFrameWorkloads(0.0f);
				const auto declaration = fixture.water.SchedulerDeclaration();
				context.Expect(!declaration.usesDefaultMetadata && !declaration.safeSubwork.empty()
					&& !declaration.protectedCommit.empty(), "Water must expose real worker/protected ownership diagnostics.");
				std::size_t workerCount = 0u;
				for(const auto& item : work)
				{
					context.Expect(!item.reads.empty() && !item.writes.empty(), "Each actual Water job declares its resource hazards.");
					if(item.workerEligible)
					{
						++workerCount;
						context.Expect(!item.mainThreadRequired && item.phase == "WaterPrepare"
							&& std::find(item.reads.begin(), item.reads.end(), "WaterCapture") != item.reads.end()
							&& std::find(item.writes.begin(), item.writes.end(), "ObjectManager") == item.writes.end(),
							"Workers consume copied WaterCapture and never write live ECS.");
					}
					else context.Expect(item.mainThreadRequired && !item.protectedReason.empty(),
						"Capture/adoption/publication must remain protected with an explicit reason.");
				}
				context.Expect(workerCount > 0u, "Real detached boundary preparation must have worker jobs.");
			}
			else if(scenario == 1u)
			{
				Scene::SceneMutationQueue queue;
				queue.EnqueueTransaction(fixture.Width(4.0));
				context.Expect(fixture.Body().GetWidthMetres() == 2.0
					&& fixture.water.AcquirePublication().current == before.current,
					"Queue admission must not expose authored or published state.");
				const auto applied = queue.Apply(fixture.objects, "Water test protected flush");
				context.Expect(applied.transactionResults.size() == 1u
					&& applied.transactionResults.front().status == Scene::TransactionStatus::Committed,
					"The queued Water edit must commit at its actual protected mutation boundary.");
				auto work = fixture.water.DeclareFrameWorkloads(0.0f);
				WaterRuntimeFixture::Prepare(context, work); WaterRuntimeFixture::Run(context, work, "/Commit");
				context.Expect(fixture.Body().GetWidthMetres() == 4.0 && fixture.water.AcquirePublication().current == before.current,
					"Accepted preparation remains invisible until the completed publication boundary.");
				WaterRuntimeFixture::Run(context, work, "/Publish");
				const auto after = fixture.water.AcquirePublication();
				context.Expect(after.current != before.current && after.previous == before.current,
					"Publishing adopts the whole new revision while retaining the exact previous owner.");
				context.Expect(before.current->publicationRevision == retainedRevision
					&& before.current->time.tick == retainedTick
					&& before.current->bodies.front()->boundary == retainedBoundary
					&& before.current->bodies.front()->boundary->maximumMetres.x
						- before.current->bodies.front()->boundary->minimumMetres.x == 2.0,
					"A new accepted publication must not mutate the old retained root or boundary.");
				context.Expect(after.current->time.epoch == before.current->time.epoch,
					"Normal protected publish must keep the same timeline epoch; no Physics tick advancement is assumed.");
			}
			else if(scenario == 2u)
			{
				const auto serialized = Serializer::SerializeObject(fixture.object.EntityId());
				Scene::SceneMutationQueue queue;
				auto invalid = Scene::TransactionalMutationBuilder("water-atomic-late-invalid", Scene::TransactionOrigin::Test)
					.ObserveScene(fixture.objects).ObserveObject(fixture.objects, fixture.id)
					.SetName(fixture.id, "MustNotPublish")
					.UpdateComponentProperty(fixture.id, std::string(WaterBodyComponent::kComponentName), "widthMetres", Reflection::Variant{4.0})
					.UpdateComponentProperty(fixture.id, std::string(WaterBodyComponent::kComponentName), "bottomDepthMetres", Reflection::Variant{-1.0}).Build();
				queue.EnqueueTransaction(std::move(invalid));
				const auto result = queue.Apply(fixture.objects, "Water test protected flush");
				context.Expect(result.transactionResults.size() == 1u
					&& result.transactionResults.front().status != Scene::TransactionStatus::Committed,
					"A late invalid physical field must reject the complete real transaction.");
				context.Expect(Serializer::SerializeObject(fixture.object.EntityId()) == serialized
					&& fixture.water.AcquirePublication().current == before.current,
					"Rejected candidate must roll back valid name/width prefixes and retain published state.");
			}
			else
			{
				auto work = fixture.water.DeclareFrameWorkloads(0.0f);
				WaterRuntimeFixture::Prepare(context, work);
				fixture.ApplyWidth(context, 5.0);
				WaterRuntimeFixture::Run(context, work, "/Commit"); WaterRuntimeFixture::Run(context, work, "/Publish");
				context.Expect(fixture.water.AcquirePublication().current == before.current,
					"An authored mutation after capture must reject stale prepared work without partial publication.");
				fixture.Publish(context);
				context.Expect(fixture.water.AcquirePublication().current != before.current,
					"A later fresh capture must still adopt current authored data after stale work was rejected.");
			}
		}

		void CheckLoadedScenePublication(TestContext& context)
		{
			WaterRuntimeFixture fixture;
			SceneManager& scenes = SceneManager::Instance();
			struct UnloadSceneAtExit
			{
				SceneManager& scenes;
				~UnloadSceneAtExit() { scenes.UnloadAll(); }
			} unload{scenes};
			// Go through the real scene-loading boundary. It restores the pose
			// values and assigns new authoritative object mutation generations.
			const nlohmann::json document = {
				{"format", "TerraSceneUnboundedV1"}, {"name", "Water publication reload"},
				{"objects", nlohmann::json::array({Serializer::SerializeObjectShallow(fixture.object.EntityId())})}};
			const auto scene = scenes.LoadPreparedScene("WaterPublicationReload.tescene", document,
				Serializer::PrepareSceneDecode(document));
			context.Expect(scene != EMPTY_UUID && scenes.SetActiveScene(scene), "The authored Water scene must load and activate.");
			const auto loaded = fixture.objects.getObject(fixture.id);
			context.Expect(loaded && fixture.objects.GetObjectTransformRevision(*loaded) != 0u,
				"The loaded body must have an authoritative transform generation.");
			fixture.Publish(context);
			context.Expect(fixture.water.AcquirePublication().current->bodies.front()->transformRevision ==
				fixture.objects.GetObjectTransformRevision(*loaded), "The published body must carry the active object's transform generation.");
		}
	}
#else
	namespace { void CheckRuntimeCase(TestContext& context, unsigned) {
		context.Expect(false, "Required production WaterSystem/WaterBodyComponent publication owner is not implemented.");
	}
	void CheckLoadedScenePublication(TestContext& context) { CheckRuntimeCase(context, 0u); } }
#endif

	void RegisterWaterPublicationTests(TestRegistry& registry)
	{
		registry.Add("Water.Publication.ActualDeclaredResources", [](TestContext& context) { CheckRuntimeCase(context, 0u); });
		registry.Add("Water.Publication.VisibleOnlyAtCompletedPublish", [](TestContext& context) { CheckRuntimeCase(context, 1u); });
		registry.Add("Water.Publication.LateInvalidFieldRollsBackValidPrefix", [](TestContext& context) { CheckRuntimeCase(context, 2u); });
		registry.Add("Water.Publication.StalePreparedCandidateRetainsLastOwner", [](TestContext& context) { CheckRuntimeCase(context, 3u); });
		registry.Add("Water.Publication.LoadedSceneUsesCurrentTransformGeneration", CheckLoadedScenePublication);
#if TERRA_WATER_TEST_HAS_RUNTIME
		registry.Add("Water.Publication.ManagedReadRejectsPreviewAndRevokedRuntime", [](TestContext& context) {
			WaterRuntimeFixture fixture;
			fixture.water.SetClockMode(Water::WaterClockMode::EditPreview);
			fixture.water.Update(1.0f / 60.0f);
			const auto preview = fixture.water.AcquirePublication().current;
			context.Expect(preview && !fixture.water.AcquireRuntimePublication(),
				"The editor can render a Preview root with managed runtime access unavailable.");
			fixture.water.SetClockMode(Water::WaterClockMode::Runtime);
			context.Expect(!fixture.water.AcquireRuntimePublication(),
				"Setting the Play clock must not make the previous Preview root accessible.");
			fixture.water.Update(0.0f);
			const auto firstRuntime = fixture.water.AcquireRuntimePublication();
			context.Expect(firstRuntime && preview && firstRuntime->time.epoch != preview->time.epoch,
				"The first managed root must be a newly published Runtime owner.");
			fixture.water.RevokeRuntimePublication();
			context.Expect(!fixture.water.AcquireRuntimePublication()
				&& fixture.water.AcquirePublication().current == firstRuntime,
				"Retiring runtime access preserves the last renderer-owned immutable surface.");
			fixture.water.Update(0.0f);
			const auto replacement = fixture.water.AcquireRuntimePublication();
			context.Expect(replacement && firstRuntime && replacement->time.epoch != firstRuntime->time.epoch,
				"Restarting Play requires a new Water epoch even before an editor preview runs.");
		});
		registry.Add("Water.Publication.UnchangedPreviewRetainsDistinctPredecessor", [](TestContext& context) {
			WaterRuntimeFixture fixture;
			auto& body = fixture.Body();
			body.SetPreset(static_cast<std::uint32_t>(Water::WaterPreset::Lake));
			body.boundary.outer.vertices = {{-1,-1},{1,-1},{1,1},{-1,1}};
			body.waves = Water::MakeDefaultWaterAuthoredWaves(Water::WaterPreset::Lake);
			// Lake defaults to still water. Enable the authored swell and publish
			// seam tick zero before testing an advancing and then paused preview.
			body.waves.still = false;
			body.waves.swellEnabled = true;
			// Existing projects can have this flag set. It cannot enable live foam or crest ribbons.
			body.quality.foamEnabled = true;
			fixture.water.SetClockMode(Water::WaterClockMode::EditPreview);
			fixture.water.Update(0.0f);
			fixture.water.Update(1.0f / 60.0f);
			fixture.water.Update(1.0f / 60.0f);
			const auto active = fixture.water.AcquirePublication();
			context.Expect(active.current && active.previous && active.current->time.tick > active.previous->time.tick,
				"An advancing preview publishes distinct current and previous wave steps.");
			fixture.water.Update(0.0f);
			const auto held = fixture.water.AcquirePublication();
			context.Expect(held.current == active.current && held.previous == active.previous && held.current != held.previous,
				"A no-step frame must reuse its current root and keep the last distinct renderable predecessor.");
			context.Expect(!active.effects && !held.effects,
				"Live preview publishes no foam or spill owner even when the saved foam flag is set.");
		});
#endif
		registry.Add("Water.Publication.SchedulerOrdersProtectedWaterBoundaries", [](TestContext& context) {
			const auto phases = Scheduling::DefaultSchedulerPhases();
			auto find = [&](const char* name) {
				return std::find_if(phases.begin(), phases.end(), [&](const auto& phase) { return phase.name == name; });
			};
			const auto prepare = find("WaterPrepare"), publish = find("WaterPublication");
			context.Expect(prepare != phases.end() && publish != phases.end(),
				"The actual scheduler must expose WaterPrepare and WaterPublication.");
			const auto scripting = find("Scripting"), physics = find("Physics"), render = find("Render");
			context.Expect(scripting != phases.end() && physics != phases.end() && render != phases.end(),
				"Water ordering requires the real existing scripting/physics/render phases.");
			context.Expect(scripting->order < prepare->order && prepare->order < physics->order
				&& physics->order < publish->order && publish->order < render->order,
				"Water captures flushed authored inputs before Physics and publishes completed state before Render.");
			context.Expect(prepare->mainThreadCompatible && publish->mainThreadCompatible,
				"Both phases must permit protected owner work; detached preparation may use jobs.");
			context.Expect(!prepare->flushAfter && !publish->flushAfter,
				"Water must not introduce unconditional ECS flushes without a declared same-frame consumer.");
		});
		registry.Add("Water.Publication.SealedFrameRetainsImmutableRevision", [](TestContext& context) {
			CheckRetainedPublication<Renderer::RenderFrameSnapshot>(context);
		});
	}
}
