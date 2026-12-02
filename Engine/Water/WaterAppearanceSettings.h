// Durable optical controls in linear color and metric world units.
#pragma once

#include <glm/vec3.hpp>

namespace TerraEngine::Water
{
	struct WaterAppearanceSettings
	{
		glm::vec3 surfaceColorLinear{0.02f, 0.16f, 0.20f};
		float surfaceOpacity = 0.95f;
		glm::vec3 absorptionPerMetre{0.22f, 0.09f, 0.04f};
		float indexOfRefraction = 1.333f;
		float smoothness = 0.96f;
		float reflectionStrength = 1.0f;
		float refractionStrength = 1.0f;
		float causticsStrength = 0.35f;
		glm::vec3 underwaterColorLinear{0.02f, 0.12f, 0.16f};
		float visibilityMetres = 25.0f;

		bool operator==(const WaterAppearanceSettings&) const = default;
	};
}

