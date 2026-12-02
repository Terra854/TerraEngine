// Bind one ballistic segment to the actual completed provider frame.
#pragma once
#include "Water/WaterSource.h"
#include "Water/WaterPhysicsStep.h"

namespace TerraEngine::Water
{
	struct WaterSourceProviderQueryScope
	{
		const WaterPhysicsDispatch& dispatch;
		const Physics::PhysicsFrameDescriptor& frame;
		const Physics::Backend::PhysicsBackendResult& actualStep;
		std::optional<Physics::PhysicsBodyHandle> excludedSourceBody;
	};

	// Vertical ballistic paths use the provider ray's exact spatial fraction,
	// mapped back to the elapsed interval. Curved paths can prove clearance
	// from a swept enclosing box. An ambiguous curved obstruction stays
	// unavailable for the caller to retain its previous complete state.
	[[nodiscard]] WaterSourceSolidReceipt QueryWaterSourceSolids(
		const Physics::Backend::IPhysicsBackend&, const WaterSourceProviderQueryScope&, const WaterSourceSweep&);
}

