// Proposed T048 copied contact seam. No Jolt, ECS, managed ABI or publication writes.
#pragma once
#include "Water/WaterSurfaceSampling.h"
#include "Physics/PhysicsTypes.h"
#include <algorithm>
#include <cmath>
#include <span>
#include <limits>
#include <vector>
namespace TerraEngine::Water::ContactDraft
{
	struct SourceKey
	{
		UUID objectId{};
		std::uint64_t scene=0,objectGeneration=0,componentGeneration=0;
		bool operator==(const SourceKey&) const = default;
	};
	struct StepKey
	{
		Physics::PhysicsWorldHandle world;
		Physics::PhysicsFrameHandle frame;
		std::uint64_t providerTick=0,waterEpoch=0,waterTick=0;
	};
	// Optional exact cut from a certified linear/frozen-field partition. It
	// corrects event location only; it never grants sweep/provider authority.
	struct TransitionBoundary {double fraction=0;Scene::WorldPosition center;};
	struct Probe
	{
		Scene::WorldPosition center;
		glm::dvec3 velocity{0.0};
		double fraction=0.0,halfThicknessMetres=0.1;
		std::optional<TransitionBoundary> transitionBoundary;
	};
	enum class Reason { Complete,Invalid,Stale,Incomplete,SampleFailure };
	enum class Transition { Entry,Exit };
	struct Observation
	{
		bool wet=false;
		WaterStillSample surface;
		double signedBottomDistance=0,submergedFraction=0;
		glm::dvec3 relativeToSurface{0.0},relativeToFluid{0.0};
	};
	struct Event { Transition transition; double fraction; Observation observation; };
	struct History
	{
		SourceKey source;
		WaterBodyIdentity body;
		std::uint64_t bodyComponentGeneration=0;
		bool contacting=false;
	};
	struct Result
	{
		Reason reason=Reason::Invalid;
		History next;
		std::vector<Event> events;
		std::vector<Observation> observations;
	};
	// Returns only copied scalar/value data suitable for a later managed adapter.
	// This is not a blittable wire ABI or proof that C# was invoked.
	struct CopiedQuery
	{
		bool succeeded=false,wet=false;
		std::uint64_t publicationRevision=0;
		WaterTime time;
		std::optional<WaterStillSample> surface;
	};
	inline CopiedQuery CopySample(const WaterSurfaceState& state,const Scene::WorldPosition& point)
	{
		const auto sample=SampleWaterSurface(state,point);
		return {sample.Succeeded(),bool(sample.sample),state.publicationRevision,state.time,sample.sample};
	}
	inline Reason Observe(const WaterSurfaceState& state,const Probe& probe,Observation& output)
	{
		if(!std::isfinite(probe.halfThicknessMetres)||probe.halfThicknessMetres<=0) return Reason::Invalid;
		for(int axis=0;axis<3;++axis) if(!std::isfinite(probe.velocity[axis])) return Reason::Invalid;
		const auto sampled=SampleWaterSurface(state,probe.center);
		if(!sampled.Succeeded()) return Reason::SampleFailure;
		output={}; if(!sampled.sample) return Reason::Complete;
		const auto delta=Scene::LocalizeWorldPosition(probe.center,sampled.sample->surfacePosition,1000000.0);
		if(!delta.Succeeded()) return Reason::SampleFailure;
		output.wet=true;output.surface=*sampled.sample;
		// Signed height follows the sampled displaced top, never authored mean Y.
		output.signedBottomDistance=delta.offsetMetres.y-probe.halfThicknessMetres;
		output.submergedFraction=std::clamp(-output.signedBottomDistance/(2*probe.halfThicknessMetres),0.0,1.0);
		output.relativeToSurface=probe.velocity-output.surface.surfaceVelocityMetresPerSecond;
		output.relativeToFluid=output.relativeToSurface-output.surface.meanCurrentMetresPerSecond;
		return Reason::Complete;
	}
	inline Result Evaluate(const std::shared_ptr<const WaterSurfaceState>& owner,const SourceKey& captured,
		const SourceKey& protectedCurrent,const StepKey& step,const History& prior,std::span<const Probe> probes,
		bool qualifiedSweepComplete,double hysteresisMetres=0.01)
	{
		Result result;result.next=prior;
		if(!owner||captured.objectId==EMPTY_UUID||!captured.scene||!captured.objectGeneration||!captured.componentGeneration
			||!step.world.IsValid()||!step.frame.IsValid()||!step.providerTick||probes.size()<2||probes.size()>256
			||!std::isfinite(hysteresisMetres)||hysteresisMetres<0) return result;
		if(captured!=protectedCurrent||owner->sceneGeneration!=captured.scene||owner->time.epoch!=step.waterEpoch||owner->time.tick!=step.waterTick
			||(prior.contacting&&prior.source!=captured)) {result.reason=Reason::Stale;return result;}
		if(prior.contacting)
		{
			const auto body=std::find_if(owner->bodies.begin(),owner->bodies.end(),[&](const auto& b){
				return b&&b->enabled&&b->identity==prior.body&&b->componentGeneration==prior.bodyComponentGeneration;});
			if(body==owner->bodies.end()) {result.reason=Reason::Stale;return result;}
		}
		if(!qualifiedSweepComplete) {result.reason=Reason::Incomplete;return result;}
		History next=prior;next.source=captured;
		std::vector<Event> events; std::vector<Observation> observations;
		for(std::size_t i=0;i<probes.size();++i)
		{
			const auto& p=probes[i];
			if(!std::isfinite(p.fraction)||p.fraction<0||p.fraction>1||(i&&p.fraction<=probes[i-1].fraction)) return result;
			Observation observation;
			const auto reason=Observe(*owner,p,observation);
			if(reason!=Reason::Complete) {result.reason=reason;return result;}
			if(next.contacting && observation.wet && next.body!=observation.surface.identity)
			{result.reason=Reason::Stale;return result;} // body retirement/swap needs explicit requalification
			const bool contact=observation.wet && (next.contacting ? observation.signedBottomDistance<hysteresisMetres
				: observation.signedBottomDistance < -hysteresisMetres);
			if(contact!=next.contacting)
			{
				double eventFraction=p.fraction;auto eventObservation=observation;
				if(p.transitionBoundary)
				{
					if(!i)return result;const auto& before=probes[i-1];const auto& boundary=*p.transitionBoundary;
					if(!std::isfinite(boundary.fraction)||boundary.fraction<before.fraction||boundary.fraction>p.fraction
						||before.halfThicknessMetres!=p.halfThicknessMetres)return result;
					const auto segment=Scene::LocalizeWorldPosition(p.center,before.center,2*kMaximumWaterBoundaryCoordinateMetres);
					const auto at=Scene::LocalizeWorldPosition(boundary.center,before.center,2*kMaximumWaterBoundaryCoordinateMetres);
					if(!segment.Succeeded()||!at.Succeeded()){result.reason=Reason::SampleFailure;return result;}
					const double alpha=(boundary.fraction-before.fraction)/(p.fraction-before.fraction);
					double scale=1;for(int axis=0;axis<3;++axis)scale=std::max({scale,std::abs(before.center.offsetMetres[axis]),std::abs(p.center.offsetMetres[axis]),std::abs(boundary.center.offsetMetres[axis]),std::abs(segment.offsetMetres[axis])});
					const double guard=256*std::numeric_limits<double>::epsilon()*scale;
					for(int axis=0;axis<3;++axis)if(std::abs(at.offsetMetres[axis]-segment.offsetMetres[axis]*alpha)>guard)return result;
					auto exact=p;exact.center=boundary.center;exact.fraction=boundary.fraction;exact.transitionBoundary.reset();
					Observation value;const auto reason=Observe(*owner,exact,value);
					if(reason!=Reason::Complete){result.reason=reason;return result;}
					// A real signed top threshold is checked against the same retained
					// sampler. Footprint/floor transitions keep ordinary observations;
					// no linearly interpolated wave height or wet-band enlargement.
					const double threshold=contact?-hysteresisMetres:hysteresisMetres;
					if(value.wet&&observation.wet&&value.surface.identity==observation.surface.identity
						&&std::abs(value.signedBottomDistance-threshold)<=guard)
					{eventFraction=boundary.fraction;eventObservation=value;}
				}
				events.push_back({contact?Transition::Entry:Transition::Exit,eventFraction,eventObservation});
			}
			next.contacting=contact;
			if(contact)
			{
				next.body=observation.surface.identity;
				for(const auto& b:owner->bodies) if(b&&b->identity==next.body) next.bodyComponentGeneration=b->componentGeneration;
			}
			observations.push_back(observation);
		}
		result.next=next;result.events=std::move(events);result.observations=std::move(observations);result.reason=Reason::Complete;return result;
	}
}
