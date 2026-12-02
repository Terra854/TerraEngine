#include "Water/WaterSourceRuntime.h"
#include "Water/WaterSourceFrozenPool.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace TerraEngine::Water
{
	WaterSourceRuntime::WaterSourceRuntime(std::span<const WaterSourceFrameRecipe> copied,
		const std::shared_ptr<const WaterSourceFrameState>& previous)
	{
		if (copied.size() > kMaximumSources)
			throw std::invalid_argument("Water source batch exceeds its source limit.");

		recipes.assign(copied.begin(), copied.end());
		rows.resize(recipes.size());
		sampledRoots.resize(recipes.size());
		for (std::size_t index = 0; index < recipes.size(); ++index)
		{
			const auto& retained = recipes[index];
			if (!retained.recipe || !retained.frame.IsValid()
				|| (index != 0 && recipes[index - 1].recipe->source.objectId >= retained.recipe->source.objectId))
				throw std::invalid_argument("Water source recipes need exact frames and unique sorted identities.");

			auto& row = rows[index];
			row.source = retained.recipe->source;
			row.frame = retained.frame;
			if (!previous || !previous->water || previous->water->sceneGeneration != row.source.scene)
				continue;
			const auto prior = std::lower_bound(previous->rows.begin(), previous->rows.end(), row.source.objectId,
				[](const auto& candidate, const UUID& id) { return candidate.source.objectId < id; });
			if (prior != previous->rows.end() && prior->source.objectId == row.source.objectId)
				row.nextSequence = prior->nextSequence;
			if (prior != previous->rows.end() && prior->source == row.source && prior->frame == row.frame)
			{
				row.status = prior->status;
				row.state = prior->state;
				// Copy the most recent step's impacts only for the immediately
				// following logical Water tick. The kernel checks that target.
				row.impacts = prior->impacts;
			}
		}
	}

	void WaterSourceRuntime::Record(const WaterPhysicsDispatch& dispatch, const Physics::PhysicsFrameDescriptor& frame,
		const Physics::Backend::IPhysicsBackend& backend, const Physics::Backend::PhysicsBackendResult& result,
		glm::dvec3 gravity, std::span<const std::optional<Physics::PhysicsBodyHandle>> exclusions,
		double nextWaterDeltaSeconds) noexcept
	{
		if (!dispatch.water || exclusions.size() != recipes.size()
			|| dispatch.token.waterTime.tick == std::numeric_limits<std::uint64_t>::max()
			|| !std::isfinite(nextWaterDeltaSeconds) || nextWaterDeltaSeconds <= 0.0
			|| !result.Succeeded() || dispatch.token.frame != frame.frame || dispatch.token.request.world != frame.world)
			return;

		const auto& time = dispatch.water->time;
		// Shared once per completed frame, only when the exact vertical/still
		// classifier declines a tilted arc over an active retained Pool field.
		std::shared_ptr<const FrozenPoolSourceTraversal> frozenPool;
		bool attemptedFrozenPool = false;
		for (std::size_t index = 0; index < recipes.size(); ++index)
		{
			const auto& retained = recipes[index];
			if (retained.frame != frame.frame)
				continue;

			auto& row = rows[index];
			const auto& prior = row.state;
			// Wait for the first real frame after an epoch change. A gap means
			// the old arcs can no longer be swept through actual provider steps.
			const bool contiguous = prior && prior->lastStep.waterEpoch == time.epoch
				&& prior->lastStep.world == frame.world && prior->lastStep.providerTick != std::numeric_limits<std::uint64_t>::max()
				&& prior->lastStep.providerTick + 1 == dispatch.token.request.tick;
			const auto compatible = contiguous ? prior : nullptr;
			const double begin = compatible ? compatible->endProviderSeconds : 0.0;
			const WaterSourceRuntimeStep step{
				{row.source, frame.world, frame.frame, dispatch.token.request.tick, time.epoch, time.tick, 0},
				begin, begin + dispatch.token.request.deltaTime,
				{time.epoch, time.tick + 1, time.seconds + nextWaterDeltaSeconds}, exclusions[index]};

			WaterSourceRuntimeResult candidate;
			try
			{
				const WaterSourceProviderQueryScope scope{dispatch, frame, result, exclusions[index]};
				const auto queryWet = [&](const WaterSourceSweep& sweep) {
					auto receipt = TraceWaterSourceColumn(sweep);
					if (receipt.status != WaterSourceWetStatus::Unsupported)
						return receipt;
					if (!attemptedFrozenPool)
					{
						attemptedFrozenPool = true;
						frozenPool = PrepareFrozenPoolSourceTraversal(dispatch.water).value;
					}
					return frozenPool ? TraceFrozenPoolSource(*frozenPool, sweep) : receipt;
				};
				const WaterSourceQueries queries{queryWet,
					[&](const auto& sweep) { return QueryWaterSourceSolids(backend, scope, sweep); }};
				WaterSourceRuntimeSettings settings;
				settings.gravityMetresPerSecondSquared = gravity;
				settings.firstSequence = row.nextSequence;
				candidate = AdvanceWaterSource(compatible, retained.recipe, dispatch.water, row.source, step,
					queries, settings);
			}
			catch (...)
			{
				// Optional source work cannot fail a step that has already
				// updated Jolt. No skipped interval becomes a later wet receipt.
				candidate.reason = WaterSourceRuntimeReason::QueryFailure;
			}
			row.status = candidate.reason;
			row.state = candidate.reason == WaterSourceRuntimeReason::None ? std::move(candidate.state) : nullptr;
			if (row.state) row.nextSequence = row.state->nextSequence;
			row.impacts = std::move(candidate.impacts);
			row.blocked = candidate.blocked;
			row.missed = candidate.missed;
			row.expired = candidate.expired;
			sampledRoots[index] = dispatch.water;
		}
	}

	std::shared_ptr<const WaterSourceFrameState> WaterSourceRuntime::PreparePublication(
		const std::shared_ptr<const WaterSurfaceState>& accepted,
		const std::shared_ptr<const WaterSourceFrameState>& previous) const
	{
		if (!accepted || recipes.empty())
			return {};
		auto output = std::make_shared<WaterSourceFrameState>();
		output->water = accepted;
		output->rows.reserve(rows.size());
		for (std::size_t index = 0; index < rows.size(); ++index)
		{
			const auto& root = sampledRoots[index];
			if (root == accepted)
				output->rows.push_back(rows[index]);
			else if (!root && previous && previous->water == accepted)
				output->rows.push_back(rows[index]); // paused frame with the same retained owner
			else
			{
				// An authoring change without a step cannot authorize samples or
				// impacts for a new root. Keep this owner visible as pending.
				WaterSourceStepRow pending;
				pending.source = rows[index].source;
				pending.frame = rows[index].frame;
				pending.nextSequence = rows[index].nextSequence;
				// A different frame cadence may leave a valid existing emitter
				// without a consumer on this particular logical slot. Retain
				// its parcels privately, with zero accepted output for this slot.
				if (rows[index].state && rows[index].state->lastStep.waterEpoch == accepted->time.epoch)
					pending.state = rows[index].state;
				output->rows.push_back(std::move(pending));
			}
		}
		return output;
	}
}
