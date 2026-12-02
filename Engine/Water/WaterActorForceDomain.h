// Internal force-domain admission only. A sampled force at an exact provider
// pre-state is not continuous motion/contact authority.
#pragma once
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterDisturbance.h"
#include <cmath>
namespace TerraEngine::Water
{
	inline std::shared_ptr<const WaterPreparedBody> SelectRiverForceBody(const WaterSurfaceState& root) noexcept
	{
		if(!root.sceneGeneration||!root.publicationRevision||!root.time.epoch||!std::isfinite(root.time.seconds)||root.time.seconds<0||!root.disturbances.empty())return {};
		std::shared_ptr<const WaterPreparedBody> river;
		for(const auto& body:root.bodies) {
			if(!body)return {};
			if(!body->enabled)continue;
			if(river||body->identity.sceneGeneration!=root.sceneGeneration||!body->identity.objectGeneration||!body->identity.authoredRevision
				||!body->componentGeneration||!body->transformRevision||!body->resources.empty()||!MatchesWaterOutdoorBody(*body)
				||body->outdoor->preset!=WaterPreset::River||!body->outdoor->river)return {};
			river=body;
		}
		return river;
	}
	// This is only copied contact consumer admission. It creates no Dynamic
	// trajectory proof; the native kinematic classifier still owns full sweep
	// validation, including finite grid values/convexity and ambiguous cuts.
	inline bool IsDisplacedPoolContactDomain(const WaterSurfaceState& root) noexcept
	{
		if(!root.sceneGeneration||!root.publicationRevision||!root.time.epoch||!std::isfinite(root.time.seconds)
			||root.time.seconds<0||root.disturbances.size()!=1)return false;
		const WaterPreparedBody* selected=nullptr;
		for(const auto& body:root.bodies){
			if(!body)return false;
			if(!body->enabled)continue;
			if(selected||body->outdoor||!body->boundary||!body->resources.empty()||body->identity.sceneGeneration!=root.sceneGeneration
				||!body->identity.objectGeneration||!body->identity.authoredRevision||!body->componentGeneration||!body->transformRevision)return false;
			selected=body.get();
		}
		if(!selected)return false;
		const auto& field=root.disturbances.front();
		const auto& resource=field.preparedResources;
		return field.identity==selected->identity&&field.componentGeneration==selected->componentGeneration&&field.transformRevision==selected->transformRevision
			&&field.frame&&field.frame->time.epoch==root.time.epoch&&field.frame->time.tick==root.time.tick&&field.frame->time.seconds==root.time.seconds
			&&resource&&resource->identity==selected->identity&&resource->componentGeneration==selected->componentGeneration&&resource->transformRevision==selected->transformRevision
			&&resource->controls&&resource->grid&&field.frame->grid==resource->grid&&resource->grid->identity==selected->identity&&resource->grid->boundary==selected->boundary
			&&resource->grid->settings==resource->controls->settings&&field.controls==resource->controls&&MatchesWaterPoolPreparedMesh(field)
			&&field.simulationEnabled==resource->controls->simulationEnabled&&field.applySurfaceDisplacement==resource->controls->applySurfaceDisplacement;
	}

	// Force terms use the latest sampled surface of one exact body. Contact
	// trajectories and their crossing authority are evaluated separately.
	inline std::shared_ptr<const WaterPreparedBody> SelectSampledForceBody(const WaterSurfaceState &root) noexcept
	{
		if (!root.sceneGeneration || !root.publicationRevision || !root.time.epoch ||
			!std::isfinite(root.time.seconds) || root.time.seconds < 0) return {};
		const bool displacedPool = !root.disturbances.empty() && IsDisplacedPoolContactDomain(root);
		if (!root.disturbances.empty() && !displacedPool) return {};
		std::shared_ptr<const WaterPreparedBody> selected;
		for (const auto &body : root.bodies)
		{
			if (!body) return {};
			if (!body->enabled) continue;
			if (selected || body->identity.sceneGeneration != root.sceneGeneration || !body->componentGeneration ||
				!body->transformRevision || (!displacedPool && (!MatchesWaterOutdoorBody(*body) ||
				body->outdoor->preset == WaterPreset::River))) return {};
			selected = body;
		}
		return selected;
	}

}
