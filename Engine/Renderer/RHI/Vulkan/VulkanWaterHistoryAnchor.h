// Pure owner/anchor validation shared by the planner and protected camera adapter.
#pragma once
#include "VulkanWaterPass.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
namespace TerraEngine::Renderer::Vulkan
{
	// This is geometry-source coherence, not native acceptance. Callers must
	// still supply only an actual accepted predecessor from the native ledger.
	inline std::optional<Scene::WorldPosition> ReadWaterHistoryRenderedAnchor(
		const WaterSurfaceUpload &source, std::size_t index,
		const RenderReferenceFrame *expectedReference = nullptr) noexcept
	{
		const auto &state = source.publication.current;
		if (!state || !state->sceneGeneration || !state->publicationRevision || !source.token.frameId ||
			!source.token.viewId || !source.token.rendererGeneration || !source.token.backendGeneration ||
			!source.token.targetGeneration || source.token.publicationRevision != state->publicationRevision ||
			source.token.waterEpoch != state->time.epoch || source.token.waterTick != state->time.tick ||
			!state->time.epoch || !std::isfinite(state->time.seconds) || state->time.seconds < 0 ||
			index >= source.bodies.size() || source.bodies.size() != source.preparedBodyRows.size() ||
			source.bodies.size() != source.renderedRows.size())
			return {};
		const auto &row = source.renderedRows[index];
		const auto &body = source.preparedBodyRows[index];
		if (!body || row.body != body || !body->enabled || body->identity.objectId == EMPTY_UUID ||
			!body->identity.objectGeneration || !body->identity.authoredRevision || !body->componentGeneration ||
			body->identity.sceneGeneration != state->sceneGeneration ||
			std::find(state->bodies.begin(), state->bodies.end(), body) == state->bodies.end())
			return {};
		const auto canonical = [](const Scene::WorldPosition &p)
		{
			const auto n = Scene::NormalizeWorldPosition(p);
			return n.Succeeded() && n.position == p;
		};
		if (!canonical(source.currentReference))
			return {};
		if (expectedReference && (!expectedReference->IsValid() || expectedReference->frameId != source.token.frameId ||
								  expectedReference->viewId != source.token.viewId ||
								  expectedReference->canonicalOrigin != source.currentReference))
			return {};
		const auto &outdoor = body->outdoor;
		if (outdoor)
		{
			if (outdoor->identity != body->identity || outdoor->componentGeneration != body->componentGeneration ||
				outdoor->transformRevision != body->transformRevision || outdoor->boundary != body->boundary ||
				!std::isfinite(outdoor->uniformBottomDepthMetres) || outdoor->uniformBottomDepthMetres <= 0)
				return {};
			if (const auto &field = outdoor->waveField)
				if (field->identity != body->identity || field->componentGeneration != body->componentGeneration ||
					field->transformRevision != body->transformRevision || !canonical(field->anchor) ||
					!std::isfinite(field->maximumDisplacementMetres) || field->maximumDisplacementMetres < 0)
					return {};
			if (const auto &depth = outdoor->shoreDepth)
				if (depth->identity.assetId == EMPTY_UUID || !depth->identity.generation ||
					std::find(body->resources.begin(), body->resources.end(), depth->identity) == body->resources.end())
					return {};
		}
		Scene::WorldPosition anchor;
		if (const auto &ocean = row.oceanGeometry)
		{
			// The retained rendered origin can be far from the sea-level authoring
			// anchor. Use its exact immutable view/topology owner, never the newest
			// ocean or a fabricated finite boundary for previous geometry.
			if (!outdoor || outdoor->preset != Water::WaterPreset::Ocean || !outdoor->ocean ||
				outdoor->hasFiniteBounds || outdoor->boundary || outdoor->river || row.mesh || row.frame ||
				row.displaced || ocean->state != state || ocean->body != body ||
				ocean->bodyIndex >= state->bodies.size() || state->bodies[ocean->bodyIndex] != body ||
				!ocean->reference.IsValid() || ocean->reference.frameId != source.token.frameId ||
				ocean->reference.viewId != source.token.viewId ||
				ocean->reference.canonicalOrigin != source.currentReference || !ocean->topology ||
				ocean->topology->boundary != outdoor->ocean || ocean->geometryOrigin != ocean->topology->rootOrigin ||
				!canonical(ocean->geometryOrigin) || !canonical(outdoor->ocean->seaLevel))
				return {};
			if (expectedReference && (!ocean->reference.MatchesGeneration(*expectedReference) ||
									  ocean->reference.frameId != expectedReference->frameId))
				return {};
			const auto u = ocean->sourceAxes.axisU, v = ocean->sourceAxes.axisV;
			constexpr double axesTolerance = 64 * std::numeric_limits<double>::epsilon();
			if (!canonical(ocean->sourceAxes.origin) || !std::isfinite(u.x) || !std::isfinite(u.y) ||
				!std::isfinite(v.x) || !std::isfinite(v.y) || std::abs(glm::dot(u, u) - 1) > axesTolerance ||
				std::abs(glm::dot(v, v) - 1) > axesTolerance || std::abs(glm::dot(u, v)) > axesTolerance ||
				u.x * v.y - u.y * v.x <= 0 || ocean->canonicalVertices.size() != ocean->vertices.size() ||
				!std::isfinite(ocean->topology->settings.maximumDisplacementMetres) ||
				ocean->topology->settings.maximumDisplacementMetres <
					(outdoor->waveField ? outdoor->waveField->maximumDisplacementMetres : 0))
				return {};
			anchor = ocean->geometryOrigin;
			if (anchor.cell.y != outdoor->ocean->seaLevel.cell.y ||
				anchor.offsetMetres.y != outdoor->ocean->seaLevel.offsetMetres.y)
				return {};
			const auto local = Scene::LocalizeWorldPosition(anchor, source.currentReference,
															Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			if (!local.Succeeded() || glm::vec3(local.offsetMetres) != ocean->localGeometryOrigin)
				return {};
		}
		else
		{
			// Compiled finite River/wave meshes already use this same canonical
			// boundary anchor; their uploaded current positions remain authoritative.
			if (!body->boundary || !canonical(body->boundary->waterlineOrigin))
				return {};
			anchor = body->boundary->waterlineOrigin;
			if (outdoor)
			{
				if (!outdoor->hasFiniteBounds || outdoor->ocean ||
					(outdoor->preset != Water::WaterPreset::Lake && outdoor->preset != Water::WaterPreset::River))
					return {};
				if (outdoor->preset == Water::WaterPreset::Lake && outdoor->river)
					return {};
				if (outdoor->preset == Water::WaterPreset::River &&
					(!outdoor->river || outdoor->river->footprint != body->boundary ||
					 outdoor->river->anchor != anchor))
					return {};
				if (outdoor->waveMesh && outdoor->waveMesh->anchor != anchor)
					return {};
			}
		}
		const auto local = Scene::LocalizeWorldPosition(anchor, source.currentReference,
														Scene::kTransformSpaceMaximumRelativeRadiusMetres);
		if (!local.Succeeded() || source.bodies[index].currentOriginLocal !=
									  WaterDraft::Float4{float(local.offsetMetres.x), float(local.offsetMetres.y),
														 float(local.offsetMetres.z), 1})
			return {};
		return anchor;
	}
	inline bool WaterHistoryHasMovingField(const WaterRenderedSurfaceRow &row) noexcept
	{
		return row.displaced || (row.body && row.body->outdoor && row.body->outdoor->waveField &&
								 row.body->outdoor->waveField->HasDisplacement());
	}
} // namespace TerraEngine::Renderer::Vulkan
