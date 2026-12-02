#pragma once
#include "Physics/Backend/PhysicsKinematicTranslation.h"
#include "Water/WaterInteraction.h"
#include "Water/WaterStillPoolSweep.h"
namespace TerraEngine::Water
{
	enum class WaterKinematicContactReason : std::uint8_t { Ready,Invalid,Stale,Unsupported,Skimming,Capacity };
	struct WaterKinematicContactResult
	{
		WaterKinematicContactReason reason=WaterKinematicContactReason::Invalid;
		WaterPoolSweepResult sweep;
		std::shared_ptr<const Physics::Backend::PhysicsKinematicTranslation> trajectory;
		std::shared_ptr<const WaterInteractionContactFrame> contact;
	};
	// Only an actual completed provider target/update receipt may enter here.
	// Exact crossings remain in sweep. Interior probes establish signs; checked
	// signed-threshold cuts may locate events without claiming moving-Water time.
	TERRAENGINE_API WaterKinematicContactResult PrepareWaterKinematicContact(
		const Physics::Backend::PhysicsKinematicTranslation&,std::shared_ptr<const WaterSurfaceState>,
		const ContactDraft::SourceKey& source,const ContactDraft::SourceKey& protectedCurrent,
		const ContactDraft::History&,const Scene::WorldPosition& canonicalFrameOrigin,
		glm::dvec3 localPoint={0,0,0},double halfThickness=.1,double hysteresis=.01,
		const Physics::Backend::PhysicsKinematicTranslation* previous=nullptr);
}
