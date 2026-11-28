#pragma once

#include <cstdlib>
#include <string_view>
#include <glm/ext/matrix_clip_space.hpp>

namespace TerraEngine::TestSupport
{
	// Both normal hosts use the same frozen camera projection only in the
	// explicitly selected matrix run. The real scene camera still supplies
	// its transform, component identity, and camera lifetime.
	inline bool IsGameViewGraphicsMatrixHost(std::string_view expectedHost) noexcept
	{
		const auto* root = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT");
		const auto* nonce = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_RUN_NONCE");
		const auto* host = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_HOST_TYPE");
		return root && *root && nonce && *nonce && host && expectedHost == host;
	}

	inline glm::mat4 GameViewGraphicsMatrixProjection() noexcept
	{
		auto projection = glm::orthoRH_ZO(-320.0f, 320.0f, -180.0f, 180.0f, 0.1f, 16.0f);
		projection[1][1] *= -1.0f;
		return projection;
	}
}
