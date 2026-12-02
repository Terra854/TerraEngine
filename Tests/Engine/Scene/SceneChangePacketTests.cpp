// SceneChangePacketTests.cpp - exact immutable scene change publication tests.

#include "../TestHarness.h"

#include "Core/Object/ObjectManager.h"
#include "Core/Object/ComponentRegistry.h"
#include "Scene/SceneChangePacket.h"
#include "Scene/SceneGraphRuntime.h"
#include "Scene/TransactionalMutation.h"

namespace TerraEngine::Tests {
	namespace {
		// A local marker component lets the test exercise component revisions
		// without depending on a rendering or physics subsystem contract.
		struct PacketProbeComponent
		{
			// EnTT intentionally stores truly empty tag components without an
			// address. A value member lets ObjectManager's pointer-returning helper
			// exercise ordinary component membership for this test.
			int value = 0;
		};
	}

	void RegisterSceneChangePacketTests(TestRegistry& registry)
	{
		registry.Add("Engine.SceneChangePacket.LifetimeReplacementChains", [](TestContext& context) {
			ObjectManager& objects = ObjectManager::instance();
			// Each sequence ends at the real protected publication. Renaming a new
			// object to the retired UUID exercises ordinary deserialization's path.
			for (unsigned sequence = 0; sequence < 4; ++sequence)
			{
				objects.clear();
				const Object first = objects.createObject("First lifetime");
				const auto id = objects.getUUID(first);
				const auto firstLifetime = objects.getObjectLifetimeGeneration(first);
				const bool initiallyVisible = sequence == 1 || sequence == 2;
				if (initiallyVisible) (void)objects.PublishSceneChangePacket();
				objects.removeObject(first);
				std::optional<Object> last;
				if (sequence != 0)
				{
					last = objects.createObject("Replacement lifetime");
					objects.UpdateObjectUUID(*last, id);
					if (sequence == 2) { objects.removeObject(*last); last.reset(); }
				}
				const auto packet = objects.PublishSceneChangePacket();
				context.Expect(packet.Validate(objects.GetSceneGeneration()).valid, "Every replacement chain must publish valid immutable identities.");
				context.ExpectEqual(std::size_t(initiallyVisible ? 1 : 0), packet.Removed().size(), "Only an actually previously visible lifetime is removed.");
				context.ExpectEqual(std::size_t(last ? 1 : 0), packet.Added().size(), "Only the actual final surviving lifetime is added.");
				if (initiallyVisible)
					context.Expect(packet.Removed().front().objectId == id && packet.Removed().front().object == first
						&& packet.Removed().front().lifetimeGeneration == firstLifetime, "Removal retains the earliest old identity, never the intermediate replacement.");
				if (last)
					context.Expect(packet.Added().front().objectId == id
						&& packet.Added().front().lifetimeGeneration == objects.getObjectLifetimeGeneration(*last)
						&& packet.Added().front().lifetimeGeneration != firstLifetime, "Addition retains the exact new live identity at the same stable UUID.");
				if (sequence == 0) context.Expect(packet.Empty(), "A never-published add/remove owns no observable work.");
			}
			objects.clear();
		});
		registry.Add("Engine.SceneChangePacket.InverseReplacementPreservesJournalChronology", [](TestContext& context) {
			ComponentRegistry::RegisterAllComponents();
			ObjectManager& objects = ObjectManager::instance(); objects.clear();
			const Object old = objects.createObject("Published inverse owner");
			const auto id = objects.getUUID(old);
			const auto oldLifetime = objects.getObjectLifetimeGeneration(old);
			(void)objects.PublishSceneChangePacket();
			objects.setObjectName(old, "Edited before retirement");
			const auto removed = Scene::CommitTransaction(objects, Scene::TransactionalMutationBuilder("packet-old-remove", Scene::TransactionOrigin::Test)
				.ObserveScene(objects).ObserveObject(objects, id).DeleteObject(id).Build());
			context.Expect(removed.MutatedScene() && !removed.inverseDeltas.empty(), "Actual protected delete must retain its real inverse.");
			context.Expect(Scene::ApplyTransactionInverseDeltas(objects, removed.inverseDeltas), "The actual inverse restores the same UUID at a new lifetime.");
			const auto live = objects.getObject(id);
			context.Expect(live && objects.getObjectLifetimeGeneration(*live) != oldLifetime, "Inverse restoration creates a genuine replacement.");
			const auto packet = objects.PublishSceneChangePacket();
			context.Expect(packet.Validate().valid && packet.Removed().size() == 1 && packet.Added().size() == 1,
				"Merging separate protected commits must expose both real lifetimes.");
			context.Expect(packet.Removed().front().object == old && packet.Removed().front().lifetimeGeneration == oldLifetime,
				"The earlier protected journal owns removal evidence.");
			context.Expect(packet.Added().front().object == *live && packet.Added().front().lifetimeGeneration == objects.getObjectLifetimeGeneration(*live),
				"The later protected journal owns final addition evidence.");
			objects.clear();
		});
		registry.Add("Engine.SceneChangePacket.RejectedReplacementPreservesPendingJournal", [](TestContext& context) {
			ComponentRegistry::RegisterAllComponents();
			ObjectManager& objects = ObjectManager::instance(); objects.clear();
			const auto object = objects.createObject("Published rollback owner");
			const auto id = objects.getUUID(object);
			const auto lifetime = objects.getObjectLifetimeGeneration(object);
			(void)objects.PublishSceneChangePacket();
			objects.setObjectName(object, "Earlier pending edit");
			const auto result = Scene::CommitTransaction(objects,
				Scene::TransactionalMutationBuilder("packet-rejected-replacement", Scene::TransactionOrigin::Test)
					.ObserveScene(objects).ObserveObject(objects, id).DeleteObject(id).CreateObject(1, "Never committed")
					.InjectCommitFailureForTesting(1).Build());
			context.Expect(result.status == Scene::TransactionStatus::Rejected && objects.getObject(id) == object
				&& objects.getObjectLifetimeGeneration(object) == lifetime, "A rejected batch restores the exact original lifetime.");
			const auto packet = objects.PublishSceneChangePacket();
			context.Expect(packet.Validate().valid && packet.Added().empty() && packet.Removed().empty()
				&& packet.MetadataChanged().size() == 1 && packet.MetadataChanged().front().object == object,
				"Rollback preserves prior pending metadata and publishes no partial structural history.");
			objects.clear();
		});
		registry.Add("Engine.SceneChangePacket.PublishedUuidRenameKeepsRemovalAndRoundTrip", [](TestContext& context) {
			ObjectManager& objects = ObjectManager::instance(); objects.clear();
			const auto object = objects.createObject("Published renamed owner");
			const auto oldId = objects.getUUID(object), nextId = TerraEngine::GenerateUUID();
			const auto lifetime = objects.getObjectLifetimeGeneration(object);
			(void)objects.PublishSceneChangePacket();
			objects.setObjectName(object, "Pending metadata survives rename");
			objects.UpdateObjectUUID(object, nextId);
			const auto renamed = objects.PublishSceneChangePacket();
			context.Expect(renamed.Validate().valid && renamed.Removed().size() == 1 && renamed.Added().size() == 1
				&& renamed.Removed().front().objectId == oldId && renamed.Added().front().objectId == nextId,
				"A published UUID with pending metadata must still retire the old key and add the new one.");
			objects.UpdateObjectUUID(object, oldId);
			objects.UpdateObjectUUID(object, nextId);
			const auto roundTrip = objects.PublishSceneChangePacket();
			context.Expect(roundTrip.Validate().valid && roundTrip.Removed().empty() && roundTrip.Added().empty()
				&& objects.getObjectLifetimeGeneration(object) == lifetime, "Returning to the same published UUID/lifetime creates no false structural pair.");
			objects.clear();
		});
		registry.Add("Engine.SceneChangePacket.LiveCacheRejectsEditsAfterPublication", [](TestContext& context) {
			ObjectManager& objects = ObjectManager::instance();
			objects.clear();
			Object object = objects.createObject("Live mesh cache probe");
			const auto initial = objects.PublishSceneChangePacket();
			const auto beforeAdd = objects.PublishSceneChangePacket();
			context.Expect(objects.CanApplySceneChangePacketToLiveState(beforeAdd, initial.PublicationRevision()),
				"A consecutive publication with no later edits can patch a live cache.");

			// This is the editor failure ordering: publish an empty frame packet,
			// then add/remove a component before the renderer captures live revisions.
			objects.AddComponent<PacketProbeComponent>(object);
			context.Expect(!objects.CanApplySceneChangePacketToLiveState(beforeAdd, initial.PublicationRevision()),
				"An empty packet must not hide a component added after publication.");
			const auto added = objects.PublishSceneChangePacket();
			context.Expect(objects.CanApplySceneChangePacketToLiveState(added, beforeAdd.PublicationRevision()),
				"Publishing the pending addition restores safe incremental capture.");
			objects.RemoveComponent<PacketProbeComponent>(object);
			context.Expect(!objects.CanApplySceneChangePacketToLiveState(added, beforeAdd.PublicationRevision()),
				"Even a nonempty packet must not hide a later component removal.");
			const auto removed = objects.PublishSceneChangePacket();
			context.Expect(objects.CanApplySceneChangePacketToLiveState(removed, added.PublicationRevision()),
				"The removal is safe to apply once it reaches publication.");
			context.Expect(!objects.CanApplySceneChangePacketToLiveState(added, beforeAdd.PublicationRevision()),
				"An older retained packet cannot describe current live state.");
			context.Expect(!objects.CanApplySceneChangePacketToLiveState(removed, initial.PublicationRevision()),
				"A missed publication requires a full rebuild.");
			objects.AddComponent<PacketProbeComponent>(object);
			const auto restored = objects.PublishSceneChangePacket();
			objects.notifyObjectComponentValueChanged(object, "PacketProbeComponent");
			context.Expect(!objects.CanApplySceneChangePacketToLiveState(restored, removed.PublicationRevision()),
				"Late mesh/material value notifications also require fresh live capture.");
			const auto valueChanged = objects.PublishSceneChangePacket();
			context.Expect(objects.CanApplySceneChangePacketToLiveState(valueChanged, restored.PublicationRevision()),
				"Published value edits preserve the normal incremental path.");
			objects.clear();
			context.Expect(!objects.CanApplySceneChangePacketToLiveState(removed, added.PublicationRevision()),
				"A previous scene's packet cannot update the replacement scene.");
		});

		registry.Add("Scene.ChangePacket.InvalidationKindsCoverPublicationDependencies", [](TestContext& context) {
			using TerraEngine::Scene::SceneChangeKind;
			context.Expect(static_cast<unsigned>(SceneChangeKind::Bounds) == 6U, "Change packets expose stable bounds/hierarchy/transform/component invalidation kinds.");
		});
		registry.Add("Engine.SceneChangePacket.PublishesExactAddedMetadataComponentTransformBoundsSets", [](TestContext& context) {
			ObjectManager& objects = ObjectManager::instance();
			objects.clear();
			Object root = objects.createObject("Root");
			Object child = objects.createObject("Child");
			(void)objects.PublishSceneChangePacket();

			objects.setObjectName(child, "Renamed Child");
			objects.AddComponent<PacketProbeComponent>(child);
			objects.MarkObjectTransformDirty(child);
			objects.setObjectStatic(child, true);
			context.Expect(objects.setParent(child, root), "The fixture hierarchy mutation should succeed.");
			const TerraEngine::Scene::SceneChangePacket packet = objects.PublishSceneChangePacket();

			context.Expect(packet.Validate(objects.GetSceneGeneration()).valid, "Published exact change packet should validate for its scene generation.");
			context.ExpectEqual(static_cast<std::size_t>(0), packet.Added().size(), "Previously published objects must not be repeated as additions.");
			context.ExpectEqual(static_cast<std::size_t>(1), packet.MetadataChanged().size(), "Only the renamed/static child should carry metadata change evidence.");
			context.ExpectEqual(static_cast<std::size_t>(1), packet.ComponentChanged().size(), "Only the child component membership change should be published.");
			context.ExpectEqual(static_cast<std::size_t>(1), packet.TransformChanged().size(), "Only the marked/reparented child should be transform-dirty.");
			context.ExpectEqual(static_cast<std::size_t>(1), packet.HierarchyChanged().size(), "Only the reparented child should be in hierarchy changes.");
			context.ExpectEqual(static_cast<std::size_t>(1), packet.BoundsChanged().size(), "Only the child should require a bounds update.");
			context.Expect(packet.TransformChanged().front().isStatic, "The immutable snapshot should retain static metadata captured at publication.");
			objects.clear();
		});

		registry.Add("Engine.SceneChangePacket.CollapsesRemovedObjectsAndOrdersHierarchyDeterministically", [](TestContext& context) {
			ObjectManager& objects = ObjectManager::instance();
			objects.clear();
			Object root = objects.createObject("Root");
			Object first = objects.createObject("First");
			Object second = objects.createObject("Second");
			(void)objects.PublishSceneChangePacket();

			context.Expect(objects.setParent(second, root), "The first child hierarchy mutation should succeed.");
			context.Expect(objects.setParent(first, second), "The nested child hierarchy mutation should succeed.");
			const TerraEngine::Scene::SceneChangePacket hierarchyPacket = objects.PublishSceneChangePacket();
			context.Expect(hierarchyPacket.Validate().valid, "Hierarchy changes should be published in deterministic parent-before-child order.");
			context.ExpectEqual(static_cast<std::size_t>(2), hierarchyPacket.HierarchyChanged().size(), "Both independently reparented objects should be present exactly once.");
			context.Expect(hierarchyPacket.HierarchyChanged()[0].hierarchyDepth <= hierarchyPacket.HierarchyChanged()[1].hierarchyDepth, "Hierarchy packet entries should be ordered by depth before stable identity.");

			objects.removeObject(root);
			const TerraEngine::Scene::SceneChangePacket removalPacket = objects.PublishSceneChangePacket();
			context.ExpectEqual(static_cast<std::size_t>(3), removalPacket.Removed().size(), "Removing a branch should publish each removed object exactly once.");
			context.ExpectEqual(static_cast<std::size_t>(0), removalPacket.TransformChanged().size(), "Removed records should not also request live transform work.");
			objects.clear();
		});

		registry.Add("Engine.SceneChangePacket.RejectsStaleSceneGenerationAndPreventsPropagation", [](TestContext& context) {
			ObjectManager& objects = ObjectManager::instance();
			objects.clear();
			objects.createObject("Old Scene Object");
			const TerraEngine::Scene::SceneChangePacket oldPacket = objects.PublishSceneChangePacket();
			const std::uint64_t oldGeneration = oldPacket.SceneGeneration();
			objects.clear();

			context.Expect(objects.GetSceneGeneration() != oldGeneration, "Clearing scene state must advance the packet generation boundary.");
			context.Expect(!oldPacket.Validate(objects.GetSceneGeneration()).valid, "A packet prepared for a previous scene must be rejected.");
			TerraEngine::Scene::SceneGraph emptyGraph;
			emptyGraph.sceneGeneration = objects.GetSceneGeneration();
			const TerraEngine::Scene::SceneDirtyTransformState dirtyState = TerraEngine::Scene::BuildDirtyTransformState(emptyGraph, oldPacket);
			context.Expect(!dirtyState.valid, "A stale packet must not expand into a transform propagation request.");
		});
	}
}
