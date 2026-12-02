// Engine-owned source batch. Only the Physics worker advances it, and the
// protected Water boundary adopts its output once exact steps have completed.
#pragma once
#include "Water/WaterSourceProviderQuery.h"

namespace TerraEngine::Water
{
	struct WaterSourceFrameRecipe
	{
		std::shared_ptr<const WaterSourceRecipe> recipe;
		Physics::PhysicsFrameHandle frame;
	};

	struct WaterSourceStepRow
	{
		SourceTraversal::SourceKey source;
		Physics::PhysicsFrameHandle frame;
		WaterSourceRuntimeReason status = WaterSourceRuntimeReason::Incomplete;
		std::shared_ptr<const WaterSourceRuntimeState> state;
		// Impacts are dated by the actual sampled Water root. The next Water
		// preparation step may apply their impulse only to its matching body.
		std::vector<WaterSourceImpact> impacts;
		std::uint32_t blocked = 0, missed = 0, expired = 0;
		std::uint64_t nextSequence = 1;
	};

	struct WaterSourceFrameState
	{
		std::shared_ptr<const WaterSurfaceState> water;
		std::vector<WaterSourceStepRow> rows;
	};

	class WaterSourceRuntime
	{
	public:
		static constexpr std::size_t kMaximumSources = 32;
		explicit WaterSourceRuntime(std::span<const WaterSourceFrameRecipe>,
			const std::shared_ptr<const WaterSourceFrameState>& previous);

		// The caller has already completed this exact provider step. Source
		// queries never use live ECS or alter the completed provider transaction.
		void Record(const WaterPhysicsDispatch&, const Physics::PhysicsFrameDescriptor&,
			const Physics::Backend::IPhysicsBackend&, const Physics::Backend::PhysicsBackendResult&,
			glm::dvec3 gravity, std::span<const std::optional<Physics::PhysicsBodyHandle>> exclusions,
			double nextWaterDeltaSeconds) noexcept;

		[[nodiscard]] std::span<const WaterSourceFrameRecipe> Recipes() const noexcept { return recipes; }
		[[nodiscard]] std::span<const WaterSourceStepRow> ReadRows() const noexcept { return rows; }
		[[nodiscard]] std::shared_ptr<const WaterSourceFrameState> PreparePublication(
			const std::shared_ptr<const WaterSurfaceState>&, const std::shared_ptr<const WaterSourceFrameState>&) const;

	private:
		std::vector<WaterSourceFrameRecipe> recipes;
		std::vector<WaterSourceStepRow> rows;
		std::vector<std::shared_ptr<const WaterSurfaceState>> sampledRoots;
	};
}
