#pragma once
#include "WaterContactDraft.h"
namespace TerraEngine::Water
{
	struct WaterNativeContactRecipe {
		ContactDraft::SourceKey source;
		std::uint64_t authoredRevision=0,rigidComponentGeneration=0;
		Physics::PhysicsFrameHandle frame;
		std::vector<glm::dvec3> points;
		bool operator==(const WaterNativeContactRecipe&) const = default;
	};
}
