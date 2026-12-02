#include "Renderer/Frame/WaterViewPreparation.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"

#include "Scene/SpatialBounds.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterDisturbance.h"
#include "Water/WaterOutdoorPreparation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace TerraEngine::Renderer
{
	std::optional<WaterViewVolume> PrepareWaterViewVolume(const Water::WaterSurfaceState& state,
		const RenderReferenceFrame& frame, const glm::vec3& cameraLocalPosition)
	{
		if (state.bodies.empty() || !frame.IsValid()) return std::nullopt;
		// Reconstruct the actual camera in this view's canonical origin. The
		// sampler resolves priority, dry holes and the displaced top together.
		const auto camera = Scene::ApplyWorldDelta(frame.canonicalOrigin, {{}, glm::dvec3(cameraLocalPosition)});
		if (!camera.Succeeded()) return std::nullopt;
		const auto result = Water::SampleWaterSurface(state, camera.position, Water::WaterSampleDomain::Volume);
		if (!result.sample) return std::nullopt;
		const auto body = std::find_if(state.bodies.begin(), state.bodies.end(), [&](const auto& candidate) {
			return candidate && candidate->identity == result.sample->identity;
		});
		if (body == state.bodies.end()) return std::nullopt;
		return WaterViewVolume{static_cast<std::uint32_t>(body - state.bodies.begin()), camera.position, result.sample->surfacePosition, glm::vec3(result.sample->normal), *body};
	}

	WaterPreparedView PrepareWaterView(std::shared_ptr<const Water::WaterSurfaceState> state,
		const RenderReferenceFrame& frame, const glm::mat4& viewProjection, const glm::vec3& cameraLocalPosition,
		glm::uvec2 rasterExtent)
	{
		return PrepareWaterView(std::move(state),frame,viewProjection,cameraLocalPosition,rasterExtent,{});
	}

	WaterPreparedView PrepareWaterView(std::shared_ptr<const Water::WaterSurfaceState> state,
		const RenderReferenceFrame& frame, const glm::mat4& viewProjection, const glm::vec3& cameraLocalPosition,
		glm::uvec2 rasterExtent,std::span<const WaterViewPatch> previousPatches)
	{
		WaterPreparedView output;
		if (!state || state->bodies.empty() || !frame.IsValid())
			return output;
		output.patches = PrepareWaterViewPatches(*state, frame, viewProjection, rasterExtent);
		output.volume = PrepareWaterViewVolume(*state, frame, cameraLocalPosition);
		const auto camera = Scene::ApplyWorldDelta(frame.canonicalOrigin, {{}, glm::dvec3(cameraLocalPosition)});
		if (!camera.Succeeded())
			return output;
		for (std::uint32_t index = 0; index < state->bodies.size(); ++index)
		{
			const auto& body = state->bodies[index];
			if (!body || !body->enabled || !body->outdoor || !body->outdoor->ocean)
				continue;
			const auto& ocean = *body->outdoor->ocean;
			const auto wave = body->outdoor->waveField;
			const double envelope = wave ? wave->maximumDisplacementMetres : 0.0;
			const auto reach = PrepareOceanViewReach(ocean, frame, viewProjection, camera.position, rasterExtent, envelope);
			if (reach.reason != OceanViewReason::None || !reach.surfaceInView)
				continue;
			OceanViewRequest request;
			request.state = state;
			request.bodyIndex = index;
			request.reference = frame;
			request.camera = camera.position;
			request.outputExtent = rasterExtent;
			request.requiredRadiusMetres = reach.requiredRadiusMetres;
			request.topology.maximumDisplacementMetres = envelope;
			request.limits.maximumTriangles = std::min(request.limits.maximumTriangles, body->quality.waveTriangleBudget);
			// The native view budget can exceed the topology lattice ceiling.
			// Preserve both limits: larger authored budgets never invalidate Water.
			request.topology.maximumTriangles = std::min(request.limits.maximumTriangles, Water::kMaximumWaterOceanTriangles);
			if (wave && wave->HasDisplacement() && wave->maximumSpatialWaveNumber > 0.0)
			{
				// Sample the finest ring at up to a quarter wavelength along
				// its diagonal. Binary cell sizes keep stitched/rebased keys exact.
				double diagonalLimit = std::numbers::pi / (2.0 * wave->maximumSpatialWaveNumber);
				if (wave->maximumAttenuationEdgeMetres > 0 && wave->waveAttenuation)
				{
					diagonalLimit = std::min(diagonalLimit, wave->maximumAttenuationEdgeMetres);
					request.topology.waveAttenuationRegion = Water::WaterOceanRefinementRegion{
						wave->waveAttenuation->origin, wave->waveAttenuation->maximumPosition};
				}
				const double curvature=Water::BoundWaterWaveHeightCurvature(*wave);
				// Retain the exact legacy finest ring and its physical source keys.
				// Additional visible leaves are admitted atomically within its cap.
				const auto maximumCell = std::clamp(diagonalLimit / std::numbers::sqrt2, 1.0 / 16.0, 1.0);
				if(std::isfinite(curvature)&&curvature>0)
				{
					Water::WaterOceanVisibleWaveError policy;
					policy.reference=frame.canonicalOrigin;policy.rasterExtent={rasterExtent.x,rasterExtent.y};
					policy.curvaturePerMetre=curvature;
					for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)policy.viewProjection[column*4+row]=viewProjection[column][row];
					request.topology.visibleWaveError=policy;
				}
				int exponent = 0;
				std::frexp(maximumCell, &exponent);
				request.topology.finestCellMetres = std::ldexp(1.0, exponent - 1);
				// The visible water can be far ahead of the camera's ground point.
				// Add its true center-ray wet-plane focus without moving the root,
				// reducing horizon reach, or changing the authored gameplay waves.
				request.topology.visibleRefinementFocus = PrepareOceanVisibleRefinementFocus(ocean, frame, viewProjection);
			}
			request.sourceAxes.origin = ocean.seaLevel;
			std::shared_ptr<const OceanPreparedView> prior;
			for(const auto& patch:previousPatches)if(patch.bodyIndex==index&&patch.oceanView){
				const auto& candidate=*patch.oceanView;
				if(candidate.body==body&&candidate.bodyIndex==index&&candidate.state
					&&candidate.state->sceneGeneration==state->sceneGeneration&&candidate.state->time.epoch==state->time.epoch
					&&candidate.state->time.tick<=state->time.tick&&candidate.state->time.seconds<=state->time.seconds
					&&CanReuseOceanGeometryReference(frame,candidate.reference))
					prior=patch.oceanView;
				break;
			}
			// The certificate checks full current extent/reach/topology/dry owners
			// and rebinds current Water state, without freezing gameplay wave phase.
			auto prepared = PrepareOceanView(request,prior);
			if(prepared.Succeeded()&&prepared.view->geometryReused)++output.reusedOceanGeometries;
			if (prepared.Succeeded() && !prepared.view->triangles.empty())
				output.patches.push_back({index, prepared.view->localGeometryOrigin, std::move(prepared.view)});
		}
		std::sort(output.patches.begin(), output.patches.end(), [&](const WaterViewPatch& left, const WaterViewPatch& right) {
			const auto& a = *state->bodies[left.bodyIndex];
			const auto& b = *state->bodies[right.bodyIndex];
			return a.priority != b.priority ? a.priority < b.priority : b.identity.objectId < a.identity.objectId;
		});
		return output;
	}

	std::vector<WaterViewPatch> PrepareWaterViewPatches(const Water::WaterSurfaceState& state,
		const RenderReferenceFrame& frame, glm::mat4 viewProjection, glm::uvec2 outputExtent)
	{
		std::vector<WaterViewPatch> patches;
		if (state.bodies.empty() || !frame.IsValid()) return patches;
		const bool haveExtent = outputExtent.x != 0 && outputExtent.y != 0;
		if (haveExtent)
		{
			// Keep a one-pixel guard around the base frustum. The camera can
			// jitter within that pixel after the renderer selects these patches.
			const glm::vec2 expanded = 1.0f + 2.0f / glm::vec2(outputExtent);
			for (auto column = 0; column < 4; ++column)
			{
				viewProjection[column].x /= expanded.x;
				viewProjection[column].y /= expanded.y;
			}
		}
		const Scene::SpatialFrustum frustum = Scene::ExtractFrustum(viewProjection);
		for (std::uint32_t index = 0; index < state.bodies.size(); ++index)
		{
			const auto& body = state.bodies[index];
			if (!body || !body->enabled || !body->boundary || body->boundary->triangles.empty()) continue;
			const auto& boundary = *body->boundary;
			const auto origin = LocalizeRenderPosition(boundary.waterlineOrigin, frame);
			if (!origin.Succeeded()) continue;

			// A planar cull can drop a displaced crest or a visible elevated
			// River reach. Start with the authored footprint, then use only
			// conservative elevations from the actual retained geometry/field.
			float lowestSurface = 0.0f;
			float highestSurface = 0.0f;
			if (body->outdoor && body->outdoor->river)
			{
				for (const auto& vertex : body->outdoor->river->vertices)
				{
					lowestSurface = std::min(lowestSurface, static_cast<float>(vertex.positionMetres.y));
					highestSurface = std::max(highestSurface, static_cast<float>(vertex.positionMetres.y));
				}
			}
			const auto field = std::lower_bound(state.disturbances.begin(), state.disturbances.end(),
				body->identity.objectId, [](const auto& candidate, const UUID& id) { return candidate.identity.objectId < id; });
			if (field != state.disturbances.end() && field->identity == body->identity
				&& field->componentGeneration == body->componentGeneration && field->transformRevision == body->transformRevision
				&& field->applySurfaceDisplacement && field->frame && field->frame->grid && !field->frame->tiles.empty())
			{
				const auto amplitude = static_cast<float>(field->frame->grid->settings.maximumDisplacementMetres);
				lowestSurface -= amplitude;
				highestSurface += amplitude;
			}
			if (body->outdoor && body->outdoor->waveField)
			{
				const auto amplitude = static_cast<float>(body->outdoor->waveField->maximumDisplacementMetres);
				lowestSurface -= amplitude;
				highestSurface += amplitude;
			}
			// Expand one float step to retain exact contact with an edge plane.
			Scene::SpatialAABB bounds;
			bounds.min = origin.offsetMetres + glm::vec3(boundary.minimumMetres.x, lowestSurface, boundary.minimumMetres.y);
			bounds.max = origin.offsetMetres + glm::vec3(boundary.maximumMetres.x, highestSurface, boundary.maximumMetres.y);
			constexpr float infinity = std::numeric_limits<float>::infinity();
			for (int axis = 0; axis < 3; ++axis)
			{
				bounds.min[axis] = std::nextafter(bounds.min[axis], -infinity);
				bounds.max[axis] = std::nextafter(bounds.max[axis], infinity);
			}
			bounds.state = Scene::SpatialBoundsState::Valid;
			if (!haveExtent || Scene::Intersects(frustum, bounds)) patches.push_back({index, origin.offsetMetres});
		}
		// Equal-depth surfaces are recorded with the later draw winning. Put
		// the sampler's priority and stable UUID winner last for coplanar water.
		std::sort(patches.begin(), patches.end(), [&](const WaterViewPatch& left, const WaterViewPatch& right) {
			const auto& a = *state.bodies[left.bodyIndex];
			const auto& b = *state.bodies[right.bodyIndex];
			if (a.priority != b.priority) return a.priority < b.priority;
			return b.identity.objectId < a.identity.objectId;
		});
		return patches;
	}
}
