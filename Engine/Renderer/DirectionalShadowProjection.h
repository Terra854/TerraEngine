#pragma once

#include "Scene/WorldCoordinate.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace TerraEngine::Renderer
{
	// Fade the subject's influence as it leaves the camera ray. Picking a hard
	// cutoff here can move the shadow footprint tens of metres in one frame.
	inline float ResolveDirectionalShadowFocusDepth(const glm::vec3& offset, const glm::vec3& forward)
	{
		const float depth = glm::dot(offset, forward);
		if (!std::isfinite(depth) || depth <= 0.0f) return 0.0f;
		const float lateral = glm::length(offset - forward * depth);
		return depth * (1.0f - glm::smoothstep(0.5f, 0.8f, lateral / depth));
	}

	// The square light-space footprint stays fixed, preserving the existing
	// texel density. When the editor dollies out, move the footprint toward
	// the subject instead of letting it retreat with the camera.
	inline glm::vec3 ResolveSceneDirectionalShadowAnchor(const glm::vec3& cameraPosition,
		const glm::mat4& viewMatrix, float focusDistanceMetres)
	{
		constexpr float shiftStartMetres = 28.0f;
		constexpr float shiftEndMetres = 52.0f;
		if (!std::isfinite(focusDistanceMetres) || focusDistanceMetres <= shiftStartMetres)
			return cameraPosition;

		// The third row of the right-handed view rotation is camera backward.
		const glm::vec3 forward(-viewMatrix[0][2], -viewMatrix[1][2], -viewMatrix[2][2]);
		const float weight = glm::smoothstep(shiftStartMetres, shiftEndMetres, focusDistanceMetres);
		return cameraPosition + forward * (focusDistanceMetres * weight);
	}

	struct DirectionalShadowProjection
	{
		glm::vec3 center;
		glm::mat4 viewProjection;
	};

	inline constexpr std::uint32_t kDirectionalShadowBaseResolution = 1024u;
	inline constexpr std::uint32_t kDirectionalShadowMaximumSceneResolution = 4096u;
	inline constexpr float kDirectionalShadowBaseHalfExtent = 40.0f;
	inline constexpr float kDirectionalShadowBaseFarPlane = 180.0f;
	inline constexpr float kDirectionalShadowNearPlane = 0.1f;

	// Only these tiers preserve the intended footprint and texel density. The
	// backend checks again before replacing its physical image allocation.
	inline constexpr bool IsValidSceneDirectionalShadowResolution(std::uint32_t resolution)
	{
		return resolution >= kDirectionalShadowBaseResolution
			&& resolution <= kDirectionalShadowMaximumSceneResolution
			&& (resolution & (resolution - 1u)) == 0u;
	}

	inline float SceneDirectionalShadowFarPlane(std::uint32_t resolution)
	{
		const float extent = kDirectionalShadowBaseHalfExtent * resolution / kDirectionalShadowBaseResolution;
		return std::max(kDirectionalShadowBaseFarPlane, 2.0f * extent + 40.0f);
	}

	// A bounding sphere fits the same map as the sun rotates. Each larger tier
	// preserves the base world-space texel size and leaves room for filtering.
	inline std::uint32_t ResolveSceneDirectionalShadowResolution(const glm::vec3& halfSize)
	{
		const float radius = glm::length(halfSize) + 2.0f;
		for (auto resolution = kDirectionalShadowBaseResolution;
			resolution <= kDirectionalShadowMaximumSceneResolution; resolution *= 2u)
		{
			if (radius <= kDirectionalShadowBaseHalfExtent * resolution / kDirectionalShadowBaseResolution)
				return resolution;
		}
		return 0u;
	}

	// Multiply a signed integer cell by its projected cell step modulo one texel.
	// Every intermediate stays bounded: even INT64_MIN never becomes a giant
	// floating world coordinate or passes through an overflowing signed negate.
	inline double DirectionalShadowCellPhase(std::int64_t cell, double projectedCellStep, double texelWorldSize)
	{
		const bool negative = cell < 0;
		std::uint64_t magnitude = negative ? std::uint64_t{0} - static_cast<std::uint64_t>(cell)
			: static_cast<std::uint64_t>(cell);
		double step = std::fmod(projectedCellStep, texelWorldSize);
		double phase = 0.0;
		// This bounded scalar dependency is intentional: each bit doubles the
		// previous modular step. The ordinary zero-cell path skips this work.
		while (magnitude != 0u)
		{
			if ((magnitude & 1u) != 0u) phase = std::fmod(phase + step, texelWorldSize);
			magnitude >>= 1u;
			if (magnitude != 0u) step = std::fmod(step * 2.0, texelWorldSize);
		}
		return negative ? -phase : phase;
	}

	// Apply one canonical grid correction in whichever local frame consumes the
	// projection. Cell phase survives normalization at a world-cell boundary;
	// camera-local translation never determines the grid's phase.
	inline DirectionalShadowProjection BuildDirectionalShadowProjection(const glm::vec3& lightDirection,
		const glm::vec3& anchor, const glm::dvec3& anchorInWorldCell,
		std::uint32_t resolution = kDirectionalShadowBaseResolution, bool sceneCoverage = false,
		const Scene::WorldCell& canonicalCell = {})
	{
		const float extent = kDirectionalShadowBaseHalfExtent * resolution / kDirectionalShadowBaseResolution;
		const float lightOffset = sceneCoverage ? extent + 20.0f : 60.0f;
		const float farPlane = sceneCoverage ? SceneDirectionalShadowFarPlane(resolution) : kDirectionalShadowBaseFarPlane;
		constexpr double texelWorldSize = (kDirectionalShadowBaseHalfExtent * 2.0) / kDirectionalShadowBaseResolution;
		const float length = glm::length(lightDirection);
		// Light transforms point along their emitted rays. Start upstream and
		// record depth along those rays, just as the lighting shader expects.
		const glm::vec3 direction = std::isfinite(length) && length > 0.00001f
			? lightDirection / length : glm::vec3(0.0f, -1.0f, 0.0f);
		const glm::vec3 worldUp = std::abs(direction.y) > 0.95f
			? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 1.0f, 0.0f);

		// Build rotation at the origin so subtracting large local eye/target
		// coordinates cannot perturb the light axes when the view origin moves.
		const glm::mat4 rotation = glm::lookAtRH(glm::vec3(0.0f), direction, worldUp);
		const glm::dvec3 right(rotation[0][0], rotation[1][0], rotation[2][0]);
		const glm::dvec3 up(rotation[0][1], rotation[1][1], rotation[2][1]);
		const auto snapCorrection = [&](const glm::dvec3& axis) {
			const double position = glm::dot(axis, anchorInWorldCell);
			// Preserve existing zero-cell rounding and its fast path exactly.
			if (canonicalCell == Scene::WorldCell{})
				return std::round(position / texelWorldSize) * texelWorldSize - position;
			double phase = std::fmod(position, texelWorldSize);
			const std::int64_t cells[]{canonicalCell.x, canonicalCell.y, canonicalCell.z};
			for (glm::length_t i = 0; i < 3; ++i)
				if (cells[i] != 0)
					phase = std::fmod(phase + DirectionalShadowCellPhase(cells[i],
						axis[i] * Scene::kWorldCellEdgeMetres, texelWorldSize), texelWorldSize);
			return std::round(phase / texelWorldSize) * texelWorldSize - phase;
		};
		const glm::vec3 center = anchor + glm::vec3(right * snapCorrection(right) + up * snapCorrection(up));
		const glm::mat4 view = glm::translate(rotation, direction * lightOffset - center);
		glm::mat4 projection = glm::orthoRH_ZO(-extent, extent, -extent, extent, kDirectionalShadowNearPlane, farPlane);
		projection[1][1] *= -1.0f;
		return {center, projection * view};
	}

	// This overload accepts an already normalized canonical anchor, including
	// its exact integer cell, for Scene coverage shared by caster and receiver.
	inline DirectionalShadowProjection BuildDirectionalShadowProjection(const glm::vec3& lightDirection,
		const glm::vec3& anchor, const Scene::WorldPosition& canonicalAnchor,
		std::uint32_t resolution, bool sceneCoverage)
	{
		return BuildDirectionalShadowProjection(lightDirection, anchor, canonicalAnchor.offsetMetres,
			resolution, sceneCoverage, canonicalAnchor.cell);
	}

	inline DirectionalShadowProjection BuildDirectionalShadowProjection(const glm::vec3& lightDirection,
		const glm::vec3& anchor, const Scene::WorldPosition& referenceOrigin = {})
	{
		const auto canonical = Scene::ApplyWorldDelta(referenceOrigin, {{}, glm::dvec3(anchor)});
		return canonical.Succeeded()
			? BuildDirectionalShadowProjection(lightDirection, anchor, canonical.position,
				kDirectionalShadowBaseResolution, false)
			: BuildDirectionalShadowProjection(lightDirection, anchor, glm::dvec3(anchor));
	}
}
