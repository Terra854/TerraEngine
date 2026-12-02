// Adapter for completed native operator-split translation, not a smooth
// invented arc between pre/post body poses or position corrections.
#pragma once
#include "Water/WaterPiecewiseContact.h"
namespace TerraEngine::Water
{
	struct WaterDynamicContactResult
	{
		WaterKinematicContactReason reason=WaterKinematicContactReason::Invalid;
		std::shared_ptr<const WaterInteractionContactFrame> contact;
		bool historyReset=false;
	};
	TERRAENGINE_API WaterDynamicContactResult PrepareWaterDynamicContact(
		const Physics::Backend::PhysicsDynamicTranslation&,std::shared_ptr<const WaterSurfaceState>,
		const ContactDraft::SourceKey&,const ContactDraft::SourceKey& protectedCurrent,
		const ContactDraft::History&,const Scene::WorldPosition& canonicalFrameOrigin,
		glm::dvec3 localPoint={0,0,0},double halfThicknessMetres=.1,
		const Physics::Backend::PhysicsDynamicTranslation* previous=nullptr,
		const WaterSurfaceState* previousWater=nullptr);
}
