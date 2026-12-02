// CPU protocol and real transactional-operation checks. These do not certify
// an installed provider candidate, rendering, forces, or a GPU completion.
#include "TestHarness.h"
#include "Core/Object/ComponentRegistry.h"
#include "Components/Physics/RigidBodyComponent.h"
#include "Components/Physics/ColliderSetComponent.h"
#include "Tests/Support/Water/WaterInteractionRetirement.h"

namespace TerraEngine::Tests
{
	void RegisterWaterInteractionRetirementTests(TestRegistry& registry)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		using namespace TestSupport::WaterInteractionRetirement;
		registry.Add("Water.ThreadedLifecycle.RetirementProtocolBindsExactCandidate", [](TestContext& context) {
			Session session;
			session.nonce = "00000000000000000000000000000001";
			session.candidateId = "7-1234";
			session.arm = {{"requestId", "00000000000000000000000000000002"},
				{"caseId", "retire-scene"}, {"mode", "ExternalHold"}};
			Json release{{"schema", "water-interaction-retirement-release-v1"}, {"runNonce", session.nonce},
				{"requestId", session.arm.at("requestId")}, {"caseId", "retire-scene"}, {"candidateId", session.candidateId}};
			context.Expect(ReleaseMatches(release, session), "Exact independent release selects the actual held candidate.");
			release["candidateId"] = "first-matching-generation";
			context.Expect(!ReleaseMatches(release, session), "External hold cannot accept a guessed candidate selector.");
			session.arm["mode"] = "NativeInline";
			context.Expect(ReleaseMatches(release, session), "Native inline may preauthorize only the separately armed exact generation tuple.");
			release["runNonce"] = "00000000000000000000000000000003";
			context.Expect(!ReleaseMatches(release, session), "A different process campaign cannot release a candidate.");
			context.Expect(!HexId("0000000000000000000000000000000A") && HexId(session.nonce), "Protocol UUIDs are exact lowercase 32-hex.");
			bool rejected = false;
			try { (void)Number(Json{{"generation", "18446744073709551616"}}, "generation"); }
			catch (...) { rejected = true; }
			context.Expect(rejected, "Overflow cannot alias a genuine generation.");
			context.Expect(Id(session.nonce)[15] == 1, "UUID bytes preserve canonical byte order.");
			context.Expect(!Qualifies(Candidate{}, session.arm, ObjectManager::instance()),
				"No manifest or arm can replace a genuine completed native candidate.");
		});
		// Each operation uses the exact helper called by the installed protected
		// hook. No scene, object or component storage is changed by a worker.
		const auto mutationCase = [&registry](std::string name, std::string action) {
			registry.Add(std::move(name), [action = std::move(action)](TestContext& context) {
				ComponentRegistry::RegisterAllComponents();
				auto& objects = ObjectManager::instance(); objects.clear();
				struct Clear { ObjectManager& objects; ~Clear() { objects.clear(); } } cleanup{objects};
				const auto source = objects.createObject("Retirement Actor");
				const auto water = objects.createObject("Retirement Pool");
				// Match the real native actor's component count. Its inverse may
				// restore the same numeric attachment counter on a new lifetime.
				objects.AddComponent<RigidBodyComponent>(source);
				objects.AddComponent<ColliderSetComponent>(source);
				objects.AddComponent<WaterInteractionComponent>(source);
				objects.AddComponent<WaterBodyComponent>(water);
				const auto sourceId = objects.getUUID(source), waterId = objects.getUUID(water);
				Scene::TransactionalMutationBuilder enable("retirement-test-enable", Scene::TransactionOrigin::Test);
				enable.ObserveScene(objects).ObserveObject(objects, sourceId)
					.UpdateComponentProperty(sourceId, std::string(WaterInteractionComponent::kComponentName), "surfaceContactEnabled", true)
					.UpdateComponentProperty(sourceId, std::string(WaterInteractionComponent::kComponentName), "physicsForcesEnabled", true);
				context.Expect(Scene::CommitTransaction(objects, enable.Build()).MutatedScene(), "Actual authored independent flags are enabled transactionally.");
				Json arm{{"requestId", "00000000000000000000000000000002"}, {"caseId", action},
					{"sourceObjectId", TestSupport::WaterRuntimeReceipts::Detail::Id(sourceId)}, {"waterObjectId", TestSupport::WaterRuntimeReceipts::Detail::Id(waterId)}};
				const auto beforeSource = ObjectIdentity(objects, sourceId), beforeWater = ObjectIdentity(objects, waterId);
				const auto result = Mutate(objects, arm);
				context.Expect(result.value("committed", false), "The installed helper commits a real typed transaction.");
				const auto afterSource = ObjectIdentity(objects, sourceId), afterWater = ObjectIdentity(objects, waterId);
				if (action == "retire-interactor")
				{
					context.Expect(result.value("inverseApplied", false) && afterSource.at("present").get<bool>(), "Actual inverse restores the original UUID.");
					context.Expect(afterSource.at("objectGeneration") != beforeSource.at("objectGeneration")
						&& afterSource.at("componentGeneration") != beforeSource.at("componentGeneration"), "Restoring authored bytes cannot reuse retired actor lifetime tokens.");
					if (result.contains("interactionReattachInverseApplied"))
						context.Expect(result.at("interactionReattachInverseApplied").get<bool>()
							&& result.value("sameInteractionAuthoring", false), "Real restored attachment retirement preserves every authored interaction setting.");
					context.Expect(afterWater == beforeWater, "Unrelated Water owner identity stays unchanged.");
				}
				else if (action == "retire-water")
				{
					context.Expect(result.value("inverseApplied", false) && afterWater.value("hasWaterComponent", false), "Actual inverse restores the Water component.");
					context.Expect(afterWater.at("objectGeneration") == beforeWater.at("objectGeneration")
						&& afterWater.at("componentGeneration") != beforeWater.at("componentGeneration"), "Water attachment retires independently of its object lifetime.");
					context.Expect(afterSource == beforeSource, "Unrelated actor authoring identity stays unchanged.");
				}
				else if (action == "disable-contact")
					context.Expect(!afterSource.at("surfaceContactEnabled").get<bool>()
						&& afterSource.at("physicsForcesEnabled").get<bool>(), "Disabling contacts preserves the independent force opt-in.");
				else
					context.Expect(afterSource.at("position") != beforeSource.at("position")
						&& afterSource.at("transformRevision") != beforeSource.at("transformRevision"), "Teleport has an actual new canonical pose and transform revision.");
			});
		};
		mutationCase("Water.ThreadedLifecycle.RetirementRealActorInverseLifetime", "retire-interactor");
		mutationCase("Water.ThreadedLifecycle.RetirementRealWaterInverseAttachment", "retire-water");
		mutationCase("Water.ThreadedLifecycle.RetirementIndependentContactToggle", "disable-contact");
		mutationCase("Water.ThreadedLifecycle.RetirementRealTeleportRevision", "teleport-reset");
#else
		(void)registry;
#endif
	}
}
