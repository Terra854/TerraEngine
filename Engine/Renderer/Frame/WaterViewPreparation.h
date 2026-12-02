// Select visible still-water work from one sealed frame and one camera.
#pragma once

#include "Renderer/RenderTypes.h"
#include "Water/WaterTypes.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace TerraEngine::Renderer
{
	struct OceanPreparedView;
	struct WaterViewPatch
	{
		// Index into the exact frame-owned WaterSurfaceState. The backend can
		// use the retained body for its geometry and identity without a lookup.
		std::uint32_t bodyIndex = 0;
		glm::vec3 localWaterlineOrigin{0.0f};
		// Ocean rows retain the actual immutable camera-dependent mesh.
		std::shared_ptr<const OceanPreparedView> oceanView;
	};

	// An underwater camera can face away from the surface. The selected
	// retained finite volume is an independent reason for Water staging.
	struct WaterViewVolume
	{
		std::uint32_t bodyIndex = 0;
		Scene::WorldPosition cameraPosition{};
		Scene::WorldPosition surfacePosition{};
		glm::vec3 localSurfaceNormal{0.0f, 1.0f, 0.0f};
		// Exact classified owner lets a volume-only camera choose the same
		// shader family as the corresponding surface renderer.
		std::shared_ptr<const Water::WaterPreparedBody> body;
	};

	[[nodiscard]] std::optional<WaterViewVolume> PrepareWaterViewVolume(
		const Water::WaterSurfaceState& state, const RenderReferenceFrame& frame,
		const glm::vec3& cameraLocalPosition);

	struct WaterPreparedView
	{
		std::vector<WaterViewPatch> patches;
		std::optional<WaterViewVolume> volume;
		// Only current Ocean preparation certificates contribute to this count.
		std::uint32_t reusedOceanGeometries = 0;
	};
	// Pure view job. Frozen body and camera owners remain valid through
	// preparation, and returned geometry is kept through native completion.
	[[nodiscard]] WaterPreparedView PrepareWaterView(
		std::shared_ptr<const Water::WaterSurfaceState> state, const RenderReferenceFrame& frame,
		const glm::mat4& viewProjection, const glm::vec3& cameraLocalPosition, glm::uvec2 rasterExtent);
	// Prior geometry is owned by a retained matching render publication, never
	// a previous simulation phase or an accepted native history substitute.
	[[nodiscard]] WaterPreparedView PrepareWaterView(
		std::shared_ptr<const Water::WaterSurfaceState> state, const RenderReferenceFrame& frame,
		const glm::mat4& viewProjection, const glm::vec3& cameraLocalPosition, glm::uvec2 rasterExtent,
		std::span<const WaterViewPatch> previousPatches);

	[[nodiscard]] std::vector<WaterViewPatch> PrepareWaterViewPatches(
		const Water::WaterSurfaceState& state, const RenderReferenceFrame& frame,
		glm::mat4 viewProjection, glm::uvec2 outputExtent);
}
