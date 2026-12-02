#pragma once
#include "Water/WaterNativeContactRecipe.h"
#include "Water/WaterDisturbance.h"
namespace TerraEngine::Water
{
	struct WaterNativeContactPublication;
	class WaterContactSubcellScatter;
	enum class WaterContactImpulseStatus : std::uint8_t
	{ Prepared,Applied,Dry,StaleSource,StaleWater,Unsupported,NoResources,Capacity,Duplicate,SolverRejected,NoTouch };
	struct WaterContactImpulseReceipt {
		ContactDraft::SourceKey source;
		WaterBodyIdentity body;
		std::uint64_t sequence=0,providerTick=0,commandId=0,rejectedCount=0;
		// Solver completion authority is distinct from an accepted queued command.
		std::uint64_t nativeAuthoritySerial=0;
		WaterTime sourceTime,targetTime;
		WaterContactImpulseStatus status=WaterContactImpulseStatus::Unsupported;
		WaterRippleReason solverReason=WaterRippleReason::None;
		// Prepared ownership is not completion. Only protected runtime adoption
		// can promote it after the exact same root completed real provider slots.
		std::shared_ptr<const WaterSurfaceState> preparedTarget;
	};
	struct WaterContactImpulseSelection {
		std::vector<WaterRippleImpulse> impulses;
		// Small native contacts use a distinct immutable scatter, never both paths.
		std::vector<std::shared_ptr<const WaterContactSubcellScatter>> subcell;
		std::vector<WaterContactImpulseReceipt> receipts;
		bool truncated=false;
	};
	inline constexpr std::size_t kMaximumWaterContactImpulseReceipts=2048;
	// No live source/provider lookup or resource creation. Current recipes and
	// provider handles have already passed the protected observer admission.
	TERRAENGINE_API WaterContactImpulseSelection SelectWaterContactImpulses(
		const std::shared_ptr<const WaterNativeContactPublication>&,
		std::span<const WaterNativeContactRecipe> currentRecipes,const std::shared_ptr<const WaterSurfaceState>& previous,
		WaterTime target,const WaterPreparedBody& body,const std::shared_ptr<const WaterPoolPreparedResources>& resources,
		const WaterBodyDisturbanceState* previousField,std::size_t remainingImpulseCapacity);
	TERRAENGINE_API bool HasPendingWaterContactConsumption(const std::shared_ptr<const WaterNativeContactPublication>&,
		std::span<const WaterNativeContactRecipe>,const std::shared_ptr<const WaterSurfaceState>&,Physics::PhysicsFrameHandle);
}
