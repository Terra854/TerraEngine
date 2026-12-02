#include "Water/WaterSourceProviderQuery.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <glm/geometric.hpp>

namespace TerraEngine::Water
{
	namespace
	{
		using namespace Physics::Backend;

		Physics::PhysicsVector3 NativeVector(const glm::dvec3& value)
		{
			return {static_cast<float>(value.x), static_cast<float>(value.y), static_cast<float>(value.z)};
		}

		bool SameAuthority(const WaterSourceProviderQueryScope& scope, const WaterSourceSweep& sweep)
		{
			const auto& token = scope.dispatch.token;
			return scope.actualStep.status == Physics::PhysicsResultStatus::Success
				&& scope.actualStep.error == PhysicsBackendErrorCode::None
				&& token.scheduleId && token.request.tick && scope.dispatch.water == sweep.water
				&& token.request.world == sweep.key.world && token.frame == sweep.key.frame
				&& token.request.tick == sweep.key.providerTick && token.waterTime.tick == sweep.key.waterTick
				&& token.waterTime.epoch == sweep.key.waterEpoch
				&& scope.frame.world == token.request.world && scope.frame.frame == token.frame
				&& scope.frame.canonicalOrigin == token.canonicalOrigin
				&& scope.frame.maximumLocalMagnitudeMetres == token.maximumLocalMagnitudeMetres;
		}

		bool ExactHit(const PhysicsBackendQueryHit& hit, Physics::PhysicsWorldHandle world)
		{
			return hit.body.IsValid() && hit.body.worldId == world.worldId
				&& hit.body.worldGeneration == world.worldGeneration && hit.objectId != EMPTY_UUID
				&& hit.objectGeneration && hit.componentGeneration && !hit.sensor
				&& std::isfinite(hit.fraction) && hit.fraction >= 0.0f && hit.fraction <= 1.0f;
		}
	}

	WaterSourceSolidReceipt QueryWaterSourceSolids(const Physics::Backend::IPhysicsBackend& provider,
		const WaterSourceProviderQueryScope& scope, const WaterSourceSweep& sweep)
	{
		using namespace Physics;
		using namespace Physics::Backend;
		WaterSourceSolidReceipt output;
		output.sweep = sweep;
		output.receipt.segment = sweep.key;
		output.receipt.excludedSourceBody = scope.excludedSourceBody;
		if (!sweep.emission || !sweep.water || !SameAuthority(scope, sweep))
			return output;

		const auto& emission = *sweep.emission;
		const double interval = sweep.endAgeSeconds - sweep.beginAgeSeconds;
		if(!std::isfinite(interval) || interval <= 0.0 || interval > 0.05)
			return output;
		const auto& frame = scope.frame;
		const auto start = Scene::LocalizeWorldPosition(sweep.start, frame.canonicalOrigin, frame.maximumLocalMagnitudeMetres);
		const auto end = Scene::LocalizeWorldPosition(sweep.end, frame.canonicalOrigin, frame.maximumLocalMagnitudeMetres);
		if (!start.Succeeded() || !end.Succeeded())
			return output;
		const auto chord = end.offsetMetres - start.offsetMetres;
		const double chordLength = glm::length(chord);
		if (!std::isfinite(chordLength) || chordLength <= 0.0)
			return output;
		const auto direction = chord / chordLength;
		const auto velocity = emission.initialVelocity + emission.gravity * sweep.beginAgeSeconds;
		const auto exitVelocity = emission.initialVelocity + emission.gravity * sweep.endAgeSeconds;
		// An axis-aligned monotone path has the same spatial locus as the
		// ray, even though gravity makes its distance nonlinear in time.
		const bool straight = glm::cross(velocity, emission.gravity) == glm::dvec3(0.0)
			&& glm::dot(velocity, direction) >= 0.0 && glm::dot(exitVelocity, direction) >= 0.0;

		PhysicsBackendQueryRequest request;
		request.world = frame.world;
		request.frame = frame.frame;
		request.pose.position = NativeVector(start.offsetMetres);
		request.direction = NativeVector(direction);
		request.distance = std::nextafter(static_cast<float>(chordLength), std::numeric_limits<float>::infinity());
		request.filter.excludedObjectId = sweep.key.source.objectId;
		request.filter.excludedObjectGeneration = sweep.key.source.objectGeneration;
		if (scope.excludedSourceBody)
		{
			const auto& handle = *scope.excludedSourceBody;
			if (!handle.IsValid() || handle.worldId != frame.world.worldId || handle.worldGeneration != frame.world.worldGeneration)
				return output;
			request.filter.excludedBody = handle;
		}
		if (!request.pose.position.IsFinite() || !request.direction.IsFinite() || !std::isfinite(request.distance))
			return output;

		if (!straight)
		{
			// A quadratic deviates from its endpoint chord by at most |g| dt²/8.
			// Use a generous enclosing box with room for native float rounding.
			// Only a clear sweep certifies the curved path. A box hit cannot
			// establish a hit against the narrower actual water parcel.
			const auto localMagnitude = std::max(glm::length(start.offsetMetres), glm::length(end.offsetMetres));
			const auto rounding = 16.0 * std::numeric_limits<float>::epsilon() * std::max(1.0, localMagnitude);
			const auto halfExtent = std::max(0.01, 2.0 * (glm::length(emission.gravity) * interval * interval / 8.0 + rounding));
			if (!std::isfinite(halfExtent))
				return output;
			request.shapeExtent = NativeVector(glm::dvec3(halfExtent));
		}

		// Check the starting point explicitly before either swept query.
		request.kind = straight ? PhysicsQueryKind::Point : PhysicsQueryKind::Overlap;
		const auto initial = provider.Query(request);
		if (!initial.result.Succeeded() || initial.truncated)
		{
			if (initial.truncated) output.receipt.status = SourceTraversal::SolidStatus::Truncated;
			return output;
		}
		if (!initial.hits.empty())
		{
			if (straight && ExactHit(initial.hits.front(), frame.world))
				output.receipt.status = SourceTraversal::SolidStatus::ResolvedHit;
			return output;
		}

		request.kind = straight ? PhysicsQueryKind::RayCast : PhysicsQueryKind::ShapeCast;
		const auto hit = provider.Query(request);
		if (!hit.result.Succeeded() || hit.truncated)
		{
			if (hit.truncated) output.receipt.status = SourceTraversal::SolidStatus::Truncated;
			return output;
		}
		if (hit.hits.empty())
		{
			output.receipt.status = SourceTraversal::SolidStatus::ResolvedNoHit;
			return output;
		}
		if (!straight || hit.hits.size() != 1 || !ExactHit(hit.hits.front(), frame.world))
			return output;

		// Convert the real ray distance to elapsed trajectory time. A direct
		// use of the spatial hit fraction misorders water and solid as speed
		// changes during the ballistic interval.
		const double distance = static_cast<double>(hit.hits.front().fraction) * request.distance;
		if (distance > chordLength)
		{
			output.receipt.status = SourceTraversal::SolidStatus::ResolvedNoHit;
			return output;
		}
		const auto speed = glm::dot(velocity, direction);
		const auto acceleration = glm::dot(emission.gravity, direction);
		double lower = 0.0, upper = interval;
		for (unsigned iteration = 0; iteration < 48; ++iteration)
		{
			const auto middle = (lower + upper) * 0.5;
			if ((speed + 0.5 * acceleration * middle) * middle < distance)
				lower = middle;
			else
				upper = middle;
		}
		output.receipt.status = SourceTraversal::SolidStatus::ResolvedHit;
		output.receipt.fraction = upper / interval;
		return output;
	}
}

