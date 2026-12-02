// Exact bounded traversal of an explicitly supplied mathematical straight
// segment. It does not assert that an arbitrary real provider followed it.
#pragma once
#include "Water/WaterPoolBoundary.h"
namespace TerraEngine::Water
{
	enum class WaterPoolSweepReason : std::uint8_t { Complete,Invalid,CoordinateFailure,Capacity,UnsupportedSkimming,NumericallyAmbiguous };
	struct WaterPoolLinearPath
	{
		Scene::WorldPosition from,to;
		double halfThicknessMetres=.1;
		std::size_t maximumIntervals=256;
	};
	struct WaterPoolSweepInterval
	{
		double begin=0,end=0;
		bool wet=false;
		double midpointSubmergedFraction=0;
	};
	struct WaterPoolSweepCrossing
	{
		double fraction=0;
		bool entering=false;
		Scene::WorldPosition position;
	};
	struct WaterPoolSweepResult
	{
		WaterPoolSweepReason reason=WaterPoolSweepReason::Invalid;
		std::vector<WaterPoolSweepInterval> intervals;
		std::vector<WaterPoolSweepCrossing> crossings; // Interior transitions; endpoints use startsWet/endsWet.
		bool startsWet=false,endsWet=false;
	};
	// Rings and all four vertical slab/volume break planes partition the full
	// segment. Collinear edge/skimming ambiguity rejects instead of sampling
	// over it or treating endpoint observations as complete coverage.
	[[nodiscard]] TERRAENGINE_API WaterPoolSweepResult SweepWaterStillPoolLinearPath(const WaterPreparedBoundary&,const WaterPoolLinearPath&);
}
