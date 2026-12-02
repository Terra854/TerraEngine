// Focused contracts for retained pour ownership and exact wet/solid ordering.
#include "TestHarness.h"
#include "Water/WaterRuntimeOwner.h"
#include "Water/WaterSource.h"
#include "Water/WaterSourceRenderDemand.h"
#include <algorithm>
#include <cmath>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Water;

		std::shared_ptr<WaterSurfaceState> PoolAt(double height, std::uint8_t id)
		{
			Scene::WorldPosition origin;
			origin.offsetMetres.y = height;
			auto body = std::make_shared<WaterPreparedBody>();
			body->identity = {{id}, 1, 1, 1};
			body->componentGeneration = body->transformRevision = 1;
			body->boundary = PrepareWaterBoundary({}, origin).boundary;
			auto water = std::make_shared<WaterSurfaceState>();
			water->sceneGeneration = 1;
			water->publicationRevision = 3;
			water->time = {2, 4, 0.1};
			water->bodies = {std::move(body)};
			return water;
		}

		std::shared_ptr<const WaterSourceRecipe> Source(const SourceTraversal::SourceKey& key, bool active)
		{
			WaterSourceComponent authored;
			authored.enabled = active;
			authored.localOutletMetres = {0, 0, 0};
			Scene::WorldPose pose;
			pose.transformRevision = 1;
			pose.position.offsetMetres.y = 0.06;
			return PrepareWaterSourceRecipe(authored, pose, key, active ? 1 : 2);
		}

		WaterSourceRuntimeStep Step(const SourceTraversal::SourceKey& key, std::uint64_t tick)
		{
			return {{key, {{7},1}, {{1},1}, tick, 2, 4, 0},
				0.02 * static_cast<double>(tick - 1), 0.02 * static_cast<double>(tick), {2, 5, 0.1 + 1.0/60.0}, {}};
		}

		WaterSourceQueries Queries(SourceTraversal::SolidStatus solid = SourceTraversal::SolidStatus::ResolvedNoHit)
		{
			// This test supplies exact-scope replies to exercise ordering and
			// retention. The provider adapter is tested against Jolt separately.
			return {TraceWaterSourceColumn, [=](const WaterSourceSweep& sweep) {
				return WaterSourceSolidReceipt{sweep, {sweep.key, solid, 0.3, {}}};
			}};
		}

		// This test exercises adoption with no provider job. It cannot authorize
		// a completed tick or a native query through this copied boundary guard.
		struct CopiedSourceGuard final : WaterPhysicsInputValidity
		{
			WaterPhysicsGuard value;
			std::optional<WaterPhysicsGuard> ReadCurrentGuard() const noexcept override { return value; }
		};
	}

	void RegisterWaterSourceTests(TestRegistry& registry)
	{
		registry.Add("Water.Source.NoStepRetainsEligibleInFlightParcel", [](TestContext& context) {
			const SourceTraversal::SourceKey key{{2}, 1, 1, 1};
			const auto pool = PoolAt(-1.0, 1);
			const auto recipe = Source(key, true);
			const auto step = Step(key, 1);
			const auto first = AdvanceWaterSource({}, recipe, pool, key, step, Queries());
			context.Expect(first.state && first.state->parcels.size() == 1,
				"An ordinary source step leaves a real in-flight parcel above the pool.");
			if (!first.state || first.state->parcels.empty()) return;
			auto sources = std::make_shared<WaterSourceFrameState>();
			sources->water = pool;
			WaterSourceStepRow row;
			row.source = key;
			row.frame = step.key.frame;
			row.status = WaterSourceRuntimeReason::None;
			row.state = first.state;
			row.nextSequence = first.state->nextSequence;
			sources->rows.push_back(row);
			WaterPublication published;
			published.current = pool;
			published.sources = sources;

			auto validity = std::make_shared<CopiedSourceGuard>();
			validity->value = {1, 2, 1, 1};
			WaterPhysicsFrameBinding clock;
			clock.frame = step.key.frame;
			clock.world = step.key.world;
			clock.fixedDeltaSeconds = .02f;
			clock.waterDeltaSeconds = .02;
			clock.providerTickOrigin = 1;
			clock.waterTickOrigin = pool->time.tick;
			const std::array recipes{WaterSourceFrameRecipe{recipe, clock.frame}};
			const WaterRuntimeSourcePreparation sourceInput{std::make_shared<WaterSourceRuntime>(recipes, sources), {}};
			const auto stage = PrepareWaterRuntimeOwner(pool, published, validity->value, {&clock, 1}, {}, {}, validity,
				1, {4, 4, 4, 4}, sourceInput);
			const auto held = PrepareWaterRuntimeAdoption(stage, {}, validity->value);
			context.Expect(held.reason == WaterRuntimeOwnerReason::PendingPhysics && held.publication.current == pool
				&& held.publication.sources && held.receipts.empty(), "A skipped provider step holds the accepted source without new receipts.");
			if (held.publication.sources && !held.publication.sources->rows.empty())
			{
				const auto& retained = held.publication.sources->rows.front();
				const auto resumed = AdvanceWaterSource(retained.state, recipe, pool, key, Step(key, 2), Queries());
				context.Expect(retained.state == first.state && resumed.state && resumed.state->parcels.size() == 2
					&& resumed.state->parcels.front().emission == first.state->parcels.front().emission
					&& resumed.state->parcels.front().headAgeSeconds > first.state->parcels.front().headAgeSeconds,
					"The next real step advances the original parcel and its sequence.");
			}

			// Detached source membership or a different authoring root must not
			// resurrect old parcels merely because no provider step ran.
			const auto removed = PrepareWaterRuntimeOwner(pool, published, validity->value, {&clock, 1}, {}, {}, validity,
				1, {4, 4, 4, 4});
			context.Expect(!PrepareWaterRuntimeAdoption(removed, {}, validity->value).publication.sources,
				"Removing the source retires its pending draw owner.");
			auto changed = std::make_shared<WaterSurfaceState>(*pool);
			++changed->authoredValueMutationRevision;
			const auto replaced = PrepareWaterRuntimeOwner(changed, published, validity->value, {&clock, 1}, {}, {}, validity,
				1, {4, 4, 4, 4}, sourceInput);
			context.Expect(!PrepareWaterRuntimeAdoption(replaced, {}, validity->value).publication.sources,
				"A changed Water root cannot relabel old accepted parcels.");
		});

		registry.Add("Water.Source.SealedRenderDemandUsesCompletedOwner", [](TestContext& context) {
			const SourceTraversal::SourceKey key{{2}, 1, 1, 1};
			const auto dry = PoolAt(0.0, 1);
			dry->bodies.clear();
			const auto launched = AdvanceWaterSource({}, Source(key, true), dry, key, Step(key, 1), Queries());
			context.Expect(launched.state && !launched.state->parcels.empty(), "A real source step can emit above dry terrain.");
			if (!launched.state || launched.state->parcels.empty()) return;

			auto sources = std::make_shared<WaterSourceFrameState>();
			sources->water = dry;
			WaterSourceStepRow row;
			row.source = key;
			row.frame = launched.state->lastStep.frame;
			row.state = launched.state;
			row.status = WaterSourceRuntimeReason::None;
			sources->rows.push_back(row);
			WaterPublication publication;
			publication.current = dry;
			publication.sources = sources;
			context.Expect(HasWaterSourceRenderDemand(publication), "A qualified parcel commissions staging without a water body.");

			// A different retained pointer with the same numbers cannot commission
			// a native draw. Pending rows can hold traversal state for a later step.
			publication.current = std::make_shared<WaterSurfaceState>(*dry);
			context.Expect(!HasWaterSourceRenderDemand(publication), "A copied lookalike is a different surface owner.");
			publication.current = dry;
			sources->rows.front().status = WaterSourceRuntimeReason::Incomplete;
			context.Expect(!HasWaterSourceRenderDemand(publication), "Pending traversal parcels are invisible.");
		});

		registry.Add("Water.Source.DisabledEmitterKeepsEligibleParcels", [](TestContext& context) {
			const SourceTraversal::SourceKey key{{2}, 1, 1, 1};
			const auto pool = PoolAt(0.0, 1);
			const auto on = Source(key, true);
			const auto off = Source(key, false);
			const auto launched = AdvanceWaterSource({}, on, pool, key, Step(key, 1), Queries());
			context.Expect(launched.reason == WaterSourceRuntimeReason::None && launched.state
				&& launched.state->parcels.size() == 1, "The source emits one bounded parcel.");
			if (!launched.state || launched.state->parcels.empty()) return;
			const auto draining = AdvanceWaterSource(launched.state, off, pool, key, Step(key, 2), Queries());
			context.Expect(draining.reason == WaterSourceRuntimeReason::None && draining.state
				&& draining.state->parcels.size() == 1
				&& draining.state->parcels[0].emission == launched.state->parcels[0].emission,
				"Stopping new emission retains the original eligible parcel.");
			const auto received = AdvanceWaterSource(draining.state, off, pool, key, Step(key, 3), Queries());
			context.Expect(received.reason == WaterSourceRuntimeReason::None && received.impacts.size() == 1
				&& received.impacts.front().surface.surfacePosition.offsetMetres.y == 0.0
				&& pool->bodies.front()->boundary->waterlineOrigin.offsetMetres.y == 0.0,
				"The trailing parcel deposits locally without moving the authored waterline.");
		});

		registry.Add("Water.Source.EarlySolidConsumesTheParcel", [](TestContext& context) {
			const SourceTraversal::SourceKey key{{2}, 1, 1, 1};
			const auto pool = PoolAt(0.0, 1);
			const auto blocked = AdvanceWaterSource({}, Source(key, true), pool, key, Step(key, 1),
				Queries(SourceTraversal::SolidStatus::ResolvedHit));
			context.Expect(blocked.reason == WaterSourceRuntimeReason::None && blocked.state
				&& blocked.blocked == 1 && blocked.impacts.empty() && blocked.state->parcels.empty(),
				"A real scoped earlier solid reply consumes a parcel even before a wet candidate exists.");
		});

		registry.Add("Water.Source.GeometricOrderPrecedesWaterPriority", [](TestContext& context) {
			const SourceTraversal::SourceKey key{{2}, 1, 1, 1};
			auto layered = PoolAt(0.0, 1);
			auto upper = std::make_shared<WaterPreparedBody>(*PoolAt(0.009, 3)->bodies.front());
			upper->priority = -1;
			layered->bodies.push_back(upper);
			const auto on = Source(key, true);
			const auto off = Source(key, false);
			const auto beginning = AdvanceWaterSource({}, on, layered, key, Step(key, 1), Queries());
			const auto middle = AdvanceWaterSource(beginning.state, off, layered, key, Step(key, 2), Queries());
			const auto result = AdvanceWaterSource(middle.state, off, layered, key, Step(key, 3), Queries());
			context.Expect(result.reason == WaterSourceRuntimeReason::None && result.impacts.size() == 1
				&& result.impacts.front().surface.identity == upper->identity,
				"The physical first surface wins before priority breaks a coincident tie.");
		});

		registry.Add("Water.Source.CoincidentBodiesHaveStableReceiver", [](TestContext& context) {
			const SourceTraversal::SourceKey key{{2}, 1, 1, 1};
			const auto pool = PoolAt(0.0, 1);
			const auto other = PoolAt(0.0, 3)->bodies.front();
			pool->bodies.insert(pool->bodies.begin(), other);
			const auto on = Source(key, true);
			const auto off = Source(key, false);
			const auto beginning = AdvanceWaterSource({}, on, pool, key, Step(key, 1), Queries());
			const auto middle = AdvanceWaterSource(beginning.state, off, pool, key, Step(key, 2), Queries());
			const auto first = AdvanceWaterSource(middle.state, off, pool, key, Step(key, 3), Queries());
			// Reverse the input table before replaying the same interval. Equal
			// fractions and priorities must still resolve by stable body identity.
			const auto reversed = std::make_shared<WaterSurfaceState>(*pool);
			std::reverse(reversed->bodies.begin(), reversed->bodies.end());
			const auto second = AdvanceWaterSource(middle.state, off, reversed, key, Step(key, 3), Queries());
			context.Expect(first.impacts.size() == 1 && second.impacts.size() == 1
				&& first.impacts.front().surface.identity == pool->bodies.back()->identity
				&& second.impacts.front().surface.identity == first.impacts.front().surface.identity,
				"Coincident equally ranked bodies select the same stable receiver in either input order.");
		});

		registry.Add("Water.Source.StaleSolidReceiptPreservesTheAcceptedParcel", [](TestContext& context) {
			const SourceTraversal::SourceKey key{{2}, 1, 1, 1};
			const auto pool = PoolAt(0.0, 1);
			const auto launched = AdvanceWaterSource({}, Source(key, true), pool, key, Step(key, 1), Queries());
			context.Expect(launched.state && launched.state->parcels.size() == 1, "The accepted predecessor owns one parcel.");
			if (!launched.state || launched.state->parcels.empty()) return;
			const auto acceptedEmission = launched.state->parcels.front().emission;
			const auto acceptedAge = launched.state->parcels.front().headAgeSeconds;
			auto wrongStep = Queries();
			wrongStep.solid = [](const WaterSourceSweep& requested) {
				auto stale = requested;
				++stale.key.providerTick;
				return WaterSourceSolidReceipt{stale, {stale.key, SourceTraversal::SolidStatus::ResolvedNoHit, 0, {}}};
			};
			const auto rejected = AdvanceWaterSource(launched.state, Source(key, false), pool, key, Step(key, 2), wrongStep);
			context.Expect(rejected.reason == WaterSourceRuntimeReason::Stale && rejected.impacts.empty()
				&& launched.state->parcels.front().emission == acceptedEmission
				&& launched.state->parcels.front().headAgeSeconds == acceptedAge,
				"A reply for another provider tick cannot consume or re-age the accepted parcel.");
		});
	}
}
