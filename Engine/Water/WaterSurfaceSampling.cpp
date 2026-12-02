// Still-water authority: shared footprint plus authored vertical extent.
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterDisturbance.h"
#include "Water/WaterOutdoorPreparation.h"
#include <algorithm>
#include <glm/geometric.hpp>
#include <cmath>

namespace TerraEngine::Water
{
	namespace
	{
		int CompareY(const Scene::WorldPosition& a,const Scene::WorldPosition& b) noexcept
		{
			return a.cell.y < b.cell.y ? -1 : (a.cell.y > b.cell.y ? 1 : (a.offsetMetres.y < b.offsetMetres.y ? -1 : (a.offsetMetres.y > b.offsetMetres.y ? 1 : 0)));
		}
	}
	static WaterSampleResult SampleStillWaterFiltered(const WaterSurfaceState& state,const Scene::WorldPosition& position,WaterSampleDomain domain,const WaterBodyIdentity* ownerFilter) noexcept
	{
		WaterSampleResult result;
		if(state.sceneGeneration == 0 || state.publicationRevision == 0 || state.time.epoch == 0 || !std::isfinite(state.time.seconds) || state.time.seconds < 0.0 || (domain != WaterSampleDomain::Surface && domain != WaterSampleDomain::Volume)) { result.reason = WaterGeometryReason::InvalidSurfaceState; return result; }
		const auto point = Scene::NormalizeWorldPosition(position);
		if(!point.Succeeded()) { result.reason = WaterGeometryReason::WorldCoordinateFailure; result.worldError = point.error; return result; }
		const WaterPreparedBody* selected = nullptr;
		for(const auto& owner : state.bodies)
		{
			if(!owner) { result.reason = WaterGeometryReason::InvalidSurfaceState; return result; }
			const auto& body = *owner;
			if(!body.enabled || (ownerFilter && body.identity != *ownerFilter)) continue;
			if(body.outdoor) { result.reason = WaterGeometryReason::InvalidSurfaceState; return result; }
			if(!body.boundary || body.identity.objectId == EMPTY_UUID || body.identity.sceneGeneration != state.sceneGeneration || !body.identity.objectGeneration || !body.identity.authoredRevision || !std::isfinite(body.boundary->bottomDepthMetres) || body.boundary->bottomDepthMetres <= 0.0) { result.reason = WaterGeometryReason::InvalidSurfaceState; return result; }
			const auto footprint = ClassifyWaterFootprint(*body.boundary,point.position);
			if(!footprint.Succeeded()) { result.reason = footprint.reason; result.worldError = footprint.worldError; return result; }
			if(!footprint.wet) continue;
			const auto bottom = Scene::ApplyWorldDelta(body.boundary->waterlineOrigin,{{},{0.0,-body.boundary->bottomDepthMetres,0.0}});
			if(!bottom.Succeeded()) { result.reason = WaterGeometryReason::WorldCoordinateFailure; result.worldError = bottom.error; return result; }
			if(CompareY(point.position,bottom.position)<0 || (domain == WaterSampleDomain::Volume && CompareY(point.position,body.boundary->waterlineOrigin)>0)) continue;
			if(!selected || body.priority > selected->priority || (body.priority == selected->priority && body.identity.objectId < selected->identity.objectId)) selected = &body;
		}
		if(selected)
		{
			WaterStillSample sample; sample.identity = selected->identity; sample.time = state.time;
			sample.surfacePosition = point.position;
			sample.surfacePosition.cell.y = selected->boundary->waterlineOrigin.cell.y;
			sample.surfacePosition.offsetMetres.y = selected->boundary->waterlineOrigin.offsetMetres.y;
			sample.bottomDepthMetres = selected->boundary->bottomDepthMetres;
			result.sample = sample;
		}
		return result;
	}
	WaterSampleResult SampleStillWater(const WaterSurfaceState& state,const Scene::WorldPosition& position,WaterSampleDomain domain) noexcept
	{
		return SampleStillWaterFiltered(state, position, domain, nullptr);
	}
	static WaterSampleResult SampleWaterSurfaceFiltered(const WaterSurfaceState& state,const Scene::WorldPosition& position,
		WaterSampleDomain domain, const WaterBodyIdentity* ownerFilter, std::optional<WaveSample>* evaluatedWave=nullptr) noexcept
	{
		if(evaluatedWave)evaluatedWave->reset();
		std::optional<WaveSample> chosenWave;
		// Preserve the exact no-disturbance baseline, including existing errors.
		const bool hasOutdoor=std::any_of(state.bodies.begin(),state.bodies.end(),[](const auto& body){return body&&body->outdoor;});
		if(state.disturbances.empty()&&!hasOutdoor) return SampleStillWaterFiltered(state,position,domain,ownerFilter);
		WaterSampleResult result;
		if(!state.sceneGeneration||!state.publicationRevision||!state.time.epoch||!std::isfinite(state.time.seconds)||state.time.seconds<0
			||(domain!=WaterSampleDomain::Surface&&domain!=WaterSampleDomain::Volume)) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
		const auto point=Scene::NormalizeWorldPosition(position);
		if(!point.Succeeded()) { result.reason=WaterGeometryReason::WorldCoordinateFailure;result.worldError=point.error;return result; }
		const WaterPreparedBody* selected=nullptr;std::optional<WaterStillSample> chosen;
		for(const auto& owner:state.bodies)
		{
			if(!owner) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }const auto& body = *owner;
			if (!body.enabled || (ownerFilter && body.identity != *ownerFilter)) continue;
			if(body.outdoor)
			{
				// An outdoor body owns its true River triangles or Ocean exclusions.
				// Never apply Pool fields or flatten that owner through its projection.
				if(body.identity.sceneGeneration!=state.sceneGeneration) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
				const auto row=std::lower_bound(state.disturbances.begin(),state.disturbances.end(),body.identity.objectId,[](const auto& a,const UUID& id){return a.identity.objectId<id;});
				if(row!=state.disturbances.end()&&row->identity.objectId==body.identity.objectId
					&&(row->identity!=body.identity||row->componentGeneration!=body.componentGeneration||row->transformRevision!=body.transformRevision||row->frame))
				{ result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
				std::optional<WaveSample> wave;
				const auto outdoor=SampleWaterOutdoorBody(body,state.time,point.position,domain,evaluatedWave?&wave:nullptr);
				if(!outdoor.Succeeded()) return outdoor;
				if(outdoor.sample&&(!selected||body.priority>selected->priority||(body.priority==selected->priority&&body.identity.objectId<selected->identity.objectId))) { selected=&body;chosen=outdoor.sample;if(evaluatedWave)chosenWave=wave; }
				continue;
			}
			if(!body.boundary||body.identity.objectId==EMPTY_UUID||body.identity.sceneGeneration!=state.sceneGeneration||!body.identity.objectGeneration||!body.identity.authoredRevision
				||!std::isfinite(body.boundary->bottomDepthMetres)||body.boundary->bottomDepthMetres<=0) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
			const auto footprint=ClassifyWaterFootprint(*body.boundary,point.position);
			if(!footprint.Succeeded()) { result.reason=footprint.reason;result.worldError=footprint.worldError;return result; }if(!footprint.wet) continue;
			WaterStillSample sample;sample.identity=body.identity;sample.time=state.time;sample.surfacePosition=point.position;sample.surfacePosition.cell.y=body.boundary->waterlineOrigin.cell.y;sample.surfacePosition.offsetMetres.y=body.boundary->waterlineOrigin.offsetMetres.y;sample.bottomDepthMetres=body.boundary->bottomDepthMetres;
			const auto row=std::lower_bound(state.disturbances.begin(),state.disturbances.end(),body.identity.objectId,[](const auto& a,const UUID& id){return a.identity.objectId<id;});
			if(row!=state.disturbances.end()&&row->identity.objectId==body.identity.objectId)
			{
				if(row->identity!=body.identity||row->componentGeneration!=body.componentGeneration||row->transformRevision!=body.transformRevision) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
				if(row->frame)
				{
					if(!row->frame->grid||row->frame->grid->identity!=body.identity||row->frame->grid->boundary!=body.boundary||row->frame->time.epoch!=state.time.epoch||row->frame->time.tick!=state.time.tick||row->frame->time.seconds!=state.time.seconds) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
					if(row->applySurfaceDisplacement&&!row->frame->tiles.empty())
					{
						if(!row->mesh||row->mesh->grid!=row->frame->grid) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
						const auto displaced=SampleWaterRipple(*row->frame,point.position);
						if(displaced.reason!=WaterRippleReason::None||!displaced.sample.wet) { result.reason=WaterGeometryReason::InvalidSurfaceState;result.disturbanceReason=displaced.reason;result.worldError=displaced.worldError;return result; }
						const auto surface=Scene::ApplyWorldDelta(sample.surfacePosition,{{},{0,displaced.sample.displacementMetres,0}});
						if(!surface.Succeeded()) { result.reason=WaterGeometryReason::WorldCoordinateFailure;result.worldError=surface.error;return result; }sample.surfacePosition=surface.position;
						sample.normal=glm::normalize(glm::dvec3{-displaced.sample.gradient.x,1,-displaced.sample.gradient.y});sample.surfaceVelocityMetresPerSecond={0,displaced.sample.verticalVelocityMetresPerSecond,0};
					}
				}
			}
			const auto bottom=Scene::ApplyWorldDelta(body.boundary->waterlineOrigin,{{},{0,-body.boundary->bottomDepthMetres,0}});
			if(!bottom.Succeeded()) { result.reason=WaterGeometryReason::WorldCoordinateFailure;result.worldError=bottom.error;return result; }
			if(CompareY(point.position,bottom.position)<0||(domain==WaterSampleDomain::Volume&&CompareY(point.position,sample.surfacePosition)>0)) continue;
			if(!selected||body.priority>selected->priority||(body.priority==selected->priority&&body.identity.objectId<selected->identity.objectId)) { selected=&body;chosen=sample;if(evaluatedWave)chosenWave.reset(); }
		}
		result.sample=chosen;if(evaluatedWave)*evaluatedWave=chosenWave;return result;
	}
	WaterSampleResult SampleWaterSurface(const WaterSurfaceState& state,const Scene::WorldPosition& position,WaterSampleDomain domain) noexcept
	{
		return SampleWaterSurfaceFiltered(state, position, domain, nullptr);
	}
	WaterSampleResult SampleWaterSurfaceBody(const WaterSurfaceState& state,const WaterBodyIdentity& identity,
		const Scene::WorldPosition& position,WaterSampleDomain domain) noexcept
	{
		return SampleWaterSurfaceFiltered(state, position, domain, &identity);
	}
	WaterSampleResult SampleWaterSurfaceBody(const WaterSurfaceState& state,const WaterBodyIdentity& identity,
		const Scene::WorldPosition& position,WaterSampleDomain domain,std::optional<WaveSample>* evaluatedWave) noexcept
	{
		return SampleWaterSurfaceFiltered(state,position,domain,&identity,evaluatedWave);
	}

}
