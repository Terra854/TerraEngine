// Drive the real protected preview clock while detached preparation runs.
#include "TestHarness.h"
#include "Components/WaterBodyComponent.h"
#include "Core/Object/ObjectManager.h"
#include "ThreadPool/ThreadPool.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterSystem.h"

#include <chrono>
#include <thread>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;
		struct PreviewFixture
		{
			ObjectManager& objects = ObjectManager::instance();
			WaterSystem system;
			Object pool;

			PreviewFixture()
			{
				objects.clear();
				ThreadPool::instance().initialize(2);
				pool = objects.createObject("Preview Pool");
				objects.AddComponent<WaterBodyComponent>(pool);
				system.Initialize();
				system.SetClockMode(WaterClockMode::EditPreview);
				system.Update(1.0f / 60.0f);
			}
			~PreviewFixture()
			{
				system.Shutdown();
				ThreadPool::instance().shutdown();
				objects.clear();
			}
			WaterPreviewImpulse Preview(TestContext& context) const
			{
				const auto publication = system.AcquirePublication();
				context.Expect(publication.current && publication.current->bodies.size() == 1,
					"Protected capture must publish the real authored pool.");
				const auto& state = *publication.current;
				const auto& body = *state.bodies.front();
				return {body.identity, body.componentGeneration, body.transformRevision,
					state.time.epoch, body.boundary->waterlineOrigin};
			}
		};
	}

	void RegisterWaterPreviewTests(TestRegistry& registry)
	{
		registry.Add("Water.Preview.AppliedReceiptFollowsQualifiedFutureStep", [](TestContext& context)
		{
			PreviewFixture fixture;
			const auto request = fixture.Preview(context);
			const auto before = fixture.system.AcquirePublication().current;
			context.Expect(before->disturbances.empty(), "Undisturbed pools must not allocate simulation fields.");
			const auto id = fixture.system.QueuePreviewImpulse(request);
			context.Expect(id != 0, "Exact active preview input must enter the bounded queue.");
			fixture.system.Update(0.0f);
			const auto pending = fixture.system.ReadPreviewImpulse(id);
			context.Expect(pending && pending->status == WaterPreviewImpulseStatus::Pending,
				"Preparation without a new fixed tick cannot make preview visible.");
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			std::optional<WaterPreviewImpulseReceipt> applied;
			do
			{
				fixture.system.Update(1.0f / 60.0f);
				applied = fixture.system.ReadPreviewImpulse(id);
				if (applied && applied->status != WaterPreviewImpulseStatus::Pending) break;
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			} while (std::chrono::steady_clock::now() < deadline);
			const auto state = fixture.system.AcquirePublication().current;
			context.Expect(applied && applied->status == WaterPreviewImpulseStatus::Applied,
				"A real prepared pool must publish the requested local impulse.");
			context.Expect(applied->appliedAt.epoch == request.epoch && applied->appliedAt.tick > before->time.tick
				&& applied->publicationRevision == state->publicationRevision,
				"Completion must identify the actual future tick and accepted surface.");
			const auto sample = SampleWaterSurface(*state, request.position);
			context.Expect(sample.sample && sample.sample->surfacePosition != request.position,
				"The same immutable accepted state must give displaced gameplay height.");
			context.Expect(before->disturbances.empty(),
				"Later work must leave previously published owners immutable.");
		});
		registry.Add("Water.Preview.ClockChangeCannotApplyOldPendingEvent", [](TestContext& context)
		{
			PreviewFixture fixture;
			const auto request = fixture.Preview(context);
			const auto id = fixture.system.QueuePreviewImpulse(request);
			context.Expect(id != 0, "The old epoch must first accept this preview request.");
			fixture.system.Update(0.0f);
			fixture.system.SetClockMode(WaterClockMode::Runtime);
			fixture.system.Update(1.0f);
			const auto state = fixture.system.AcquirePublication().current;
			const auto receipt = fixture.system.ReadPreviewImpulse(id);
			context.Expect(state->time.epoch != request.epoch && state->time.tick == 0 && state->disturbances.empty(),
				"Switching from preview cannot invent runtime physics ticks or retain the old wave field.");
			context.Expect(receipt && receipt->status == WaterPreviewImpulseStatus::Stale,
				"A previously queued command cannot cross the new clock owner.");
		});
	}
}

