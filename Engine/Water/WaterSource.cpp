#include "Water/WaterSource.h"
#include "Water/WaterSurfaceSampling.h"
#include "Water/WaterOutdoorPreparation.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
namespace TerraEngine::Water
{
	namespace
	{
		bool Finite(glm::dvec3 v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
		bool SameSweep(const WaterSourceSweep& a,const WaterSourceSweep& b)
		{return a.emission==b.emission&&a.water==b.water&&a.key==b.key&&a.beginAgeSeconds==b.beginAgeSeconds&&a.endAgeSeconds==b.endAgeSeconds&&a.start==b.start&&a.end==b.end;}
		bool Time(WaterTime t){return t.epoch&&std::isfinite(t.seconds)&&t.seconds>=0;}
	}
	std::shared_ptr<const WaterSourceRecipe> PrepareWaterSourceRecipe(const WaterSourceComponent& authored,const Scene::WorldPose& pose,
		const SourceTraversal::SourceKey& key,std::uint64_t revision)
	{
		std::string reason;if(!WaterSourceComponent::ValidateCompleteAuthored(authored,reason)||!revision||key.objectId==EMPTY_UUID||!key.scene||!key.objectGeneration||!key.componentGeneration||!pose.transformRevision)return {};
		const auto outlet=ResolveWaterSourceOutlet(authored,pose);if(outlet.reason!=WaterSourceOutletReason::Ready)return {};
		auto result=std::make_shared<WaterSourceRecipe>();result->source=key;result->authoredRevision=revision;result->outlet=outlet;
		result->enabled=authored.active&&authored.enabled;result->flowCubicMetresPerSecond=authored.volumeFlowCubicMetresPerSecond;result->speedMetresPerSecond=authored.speedMetresPerSecond;return result;
	}
	Scene::WorldCoordinateResult SampleWaterSourceBallistic(const WaterSourceEmission& emission,double age)
	{
		if(!emission.recipe||!std::isfinite(age)||age<0||!Finite(emission.initialVelocity)||!Finite(emission.gravity))return {{},Scene::WorldCoordinateError::NonFiniteOffset};
		return Scene::ApplyWorldDelta(emission.recipe->outlet.position,{{},emission.initialVelocity*age+emission.gravity*(.5*age*age)});
	}
	static WaterSourceWetReceipt TraceSourcePlanes(const WaterSourceSweep& sweep, bool allowConstantColumn)
	{
		WaterSourceWetReceipt out;out.sweep=sweep;
		if(!sweep.emission||!sweep.water||!std::isfinite(sweep.beginAgeSeconds)||!std::isfinite(sweep.endAgeSeconds)||sweep.beginAgeSeconds<0||sweep.endAgeSeconds<=sweep.beginAgeSeconds){out.status=WaterSourceWetStatus::Invalid;return out;}
		const auto& water = *sweep.water;
		const auto& emission = *sweep.emission;
		if (!emission.recipe) { out.status = WaterSourceWetStatus::Invalid; return out; }
		const bool constantColumn = allowConstantColumn && emission.initialVelocity.x == 0.0
			&& emission.initialVelocity.z == 0.0 && emission.gravity.x == 0.0 && emission.gravity.z == 0.0;
		if (!constantColumn && !water.disturbances.empty())
		{
			out.status = WaterSourceWetStatus::Unsupported;
			return out;
		}
		// A vertical segment samples one exact column on the immutable current
		// tick. A tilted segment can solve the still horizontal plane exactly.
		// Neither route infers a moving height from the trajectory endpoints.
		for(const auto& body:sweep.water->bodies)
		{
			if (!body) { out.status = WaterSourceWetStatus::Invalid; return out; }
			if (!body->enabled) continue;
			if (body->outdoor && !constantColumn) { out.status = WaterSourceWetStatus::Unsupported; return out; }

			if (!body->outdoor && !body->boundary)
			{
				out.status = WaterSourceWetStatus::Invalid;
				return out;
			}
			Scene::WorldPosition surface;
			if (constantColumn)
			{
				// Query X/Z at the exact retained time. Set the probe's Y to
				// the known upper reference so authored bottom rejection
				// cannot hide a surface above a low outlet.
				const auto upper = body->outdoor ? (body->outdoor->ocean
					? body->outdoor->ocean->seaLevel : body->outdoor->boundsMaximum)
					: body->boundary->waterlineOrigin;
				auto probe = emission.recipe->outlet.position;
				probe.cell.y = upper.cell.y;
				probe.offsetMetres.y = upper.offsetMetres.y;
				const auto sample = SampleWaterSurfaceBody(water, body->identity, probe);
				if (!sample.Succeeded()) { out.status = WaterSourceWetStatus::Invalid; return out; }
				if (!sample.sample) continue;
				surface = sample.sample->surfacePosition;
			}
			else surface = body->boundary->waterlineOrigin;

			const auto delta=Scene::LocalizeWorldPosition(sweep.emission->recipe->outlet.position,surface,1000000);
			if(!delta.Succeeded()){out.status=WaterSourceWetStatus::Invalid;return out;}
			const double a=.5*sweep.emission->gravity.y,b=sweep.emission->initialVelocity.y,c=delta.offsetMetres.y;
			std::array<double,2> roots{};unsigned count=0;
			if(a==0){if(b==0){if(c==0){out.status=WaterSourceWetStatus::Unsupported;return out;}}else roots[count++]=-c/b;}
			else
			{
				const double discriminant=b*b-4*a*c;if(!std::isfinite(discriminant)){out.status=WaterSourceWetStatus::Invalid;return out;}
				if(discriminant>=0){const double q=-.5*(b+std::copysign(std::sqrt(discriminant),b));if(q==0)roots[count++]=-b/(2*a);else{roots[count++]=q/a;roots[count++]=c/q;}}
			}
			for(unsigned i=0;i<count;++i)
			{
				const double age = roots[i];
				// A pour deposits on entering a receiving surface. An outlet
				// pointing up may leave the water before its falling arc returns.
				if (!std::isfinite(age) || age < sweep.beginAgeSeconds || age > sweep.endAgeSeconds
					|| emission.initialVelocity.y + emission.gravity.y * age >= 0.0) continue;
				const auto point=SampleWaterSourceBallistic(*sweep.emission,age);if(!point.Succeeded()){out.status=WaterSourceWetStatus::Invalid;return out;}
				if (!constantColumn)
				{
					const auto wet=ClassifyWaterFootprint(*body->boundary,point.position);
					if (!wet.Succeeded()) { out.status=WaterSourceWetStatus::Invalid; return out; }
					if (!wet.wet) continue;
				}
				// Exact priority/UUID resolution remains the shared decision kernel.
				if(out.candidates.size()>=256){out.status=WaterSourceWetStatus::Incomplete;out.candidates.clear();return out;}
				out.candidates.push_back({body->identity,body->componentGeneration,(age-sweep.beginAgeSeconds)/(sweep.endAgeSeconds-sweep.beginAgeSeconds),point.position});
			}
		}
		out.status=WaterSourceWetStatus::Complete;return out;
	}
	WaterSourceWetReceipt TraceStillWaterSource(const WaterSourceSweep& sweep)
	{
		return TraceSourcePlanes(sweep, false);
	}
	WaterSourceWetReceipt TraceWaterSourceColumn(const WaterSourceSweep& sweep)
	{
		return TraceSourcePlanes(sweep, true);
	}

	WaterSourceRuntimeResult AdvanceWaterSource(std::shared_ptr<const WaterSourceRuntimeState> prior,std::shared_ptr<const WaterSourceRecipe> recipe,
		std::shared_ptr<const WaterSurfaceState> water,const SourceTraversal::SourceKey& current,const WaterSourceRuntimeStep& step,
		const WaterSourceQueries& queries,const WaterSourceRuntimeSettings& settings)
	{
		WaterSourceRuntimeResult out;out.state=prior;
		const double elapsed=step.endProviderSeconds-step.beginProviderSeconds;
		if(!recipe||!water||recipe->source!=current||step.key.source!=current||water->sceneGeneration!=current.scene||!step.key.world.IsValid()||!step.key.frame.IsValid()
			||!recipe->authoredRevision||recipe->outlet.reason!=WaterSourceOutletReason::Ready||!recipe->outlet.transformRevision
			||!Finite(recipe->outlet.direction)||std::abs(glm::dot(recipe->outlet.direction,recipe->outlet.direction)-1)>1e-6||!Scene::NormalizeWorldPosition(recipe->outlet.position).Succeeded()
			||!std::isfinite(recipe->flowCubicMetresPerSecond)||recipe->flowCubicMetresPerSecond<0||recipe->flowCubicMetresPerSecond>WaterSourceComponent::kMaximumFlowCubicMetresPerSecond
			||!std::isfinite(recipe->speedMetresPerSecond)||recipe->speedMetresPerSecond<0||recipe->speedMetresPerSecond>WaterSourceComponent::kMaximumSpeedMetresPerSecond||(recipe->flowCubicMetresPerSecond>0&&recipe->speedMetresPerSecond<=0)
			||!step.key.providerTick||step.key.waterEpoch!=water->time.epoch||step.key.waterTick!=water->time.tick||!Time(water->time)||!Time(step.dispatchTarget)
			||step.dispatchTarget.epoch!=water->time.epoch||water->time.tick==std::numeric_limits<std::uint64_t>::max()||step.dispatchTarget.tick!=water->time.tick+1||step.dispatchTarget.seconds<=water->time.seconds
			||!std::isfinite(step.beginProviderSeconds)||step.beginProviderSeconds<0||!std::isfinite(elapsed)||elapsed<=0
			||!std::isfinite(settings.maximumStepSeconds)||settings.maximumStepSeconds<=0||settings.maximumStepSeconds>.25||elapsed>settings.maximumStepSeconds
			||!std::isfinite(settings.maximumLifetimeSeconds)||settings.maximumLifetimeSeconds<=0||settings.maximumLifetimeSeconds>30
			||!settings.maximumParcels||settings.maximumParcels>1024||!settings.maximumWetCandidates||settings.maximumWetCandidates>256
			||!settings.firstSequence||!Finite(settings.gravityMetresPerSecondSquared))return out;
		if(prior&&prior->recipe)
		{
			if(prior->recipe->source!=current||prior->lastStep.world!=step.key.world||prior->lastStep.waterEpoch!=step.key.waterEpoch)
			{
				auto retired=std::make_shared<WaterSourceRuntimeState>();retired->recipe=recipe;retired->lastStep=step.key;retired->endProviderSeconds=step.endProviderSeconds;retired->previousParcels=prior->parcels;retired->nextSequence=prior->nextSequence;out.reason=WaterSourceRuntimeReason::Retired;out.state=retired;return out;
			}
			if(step.key.providerTick<=prior->lastStep.providerTick||step.key.providerTick-prior->lastStep.providerTick!=1||step.beginProviderSeconds!=prior->endProviderSeconds||step.key.waterTick<prior->lastStep.waterTick){out.reason=WaterSourceRuntimeReason::Stale;return out;}
		}
		auto next=std::make_shared<WaterSourceRuntimeState>();next->recipe=recipe;next->lastStep=step.key;next->endProviderSeconds=step.endProviderSeconds;next->nextSequence=prior?prior->nextSequence:settings.firstSequence;
		if(prior&&prior->parcels.size()>settings.maximumParcels){out.reason=WaterSourceRuntimeReason::Capacity;return out;}
		if(prior){next->parcels=prior->parcels;next->previousParcels=prior->parcels;}
		if(recipe->enabled&&recipe->flowCubicMetresPerSecond>0)
		{
			if(!next->nextSequence||next->nextSequence==std::numeric_limits<std::uint64_t>::max()||next->parcels.size()>=settings.maximumParcels){out.reason=WaterSourceRuntimeReason::Capacity;return out;}
			auto emission=std::make_shared<WaterSourceEmission>();emission->recipe=recipe;emission->sequence=next->nextSequence++;emission->providerBirthSeconds=step.beginProviderSeconds;
			emission->durationSeconds=elapsed;emission->volumeCubicMetres=recipe->flowCubicMetresPerSecond*elapsed;emission->initialVelocity=recipe->outlet.direction*recipe->speedMetresPerSecond;emission->gravity=settings.gravityMetresPerSecondSquared;
			next->parcels.push_back({emission,0,recipe->outlet.position,recipe->outlet.position});
		}
		if(!next->parcels.empty()&&(!queries.wet||!queries.solid)){out.reason=WaterSourceRuntimeReason::Incomplete;return out;}
		std::vector<WaterSourceImpact> impacts;std::uint32_t blocked=0,missed=0,expired=0;
		std::vector<WaterSourceParcel> surviving;surviving.reserve(next->parcels.size());
		try
		{
			for(const auto& parcel:next->parcels)
			{
				if(!parcel.emission||!parcel.emission->recipe||parcel.emission->recipe->source!=current){out.reason=WaterSourceRuntimeReason::Stale;return out;}
				if(!std::isfinite(parcel.headAgeSeconds)||parcel.headAgeSeconds<0||!std::isfinite(parcel.emission->providerBirthSeconds)||std::abs(step.beginProviderSeconds-parcel.emission->providerBirthSeconds-parcel.headAgeSeconds)>1e-10){out.reason=WaterSourceRuntimeReason::Stale;return out;}
				const double endAge=std::min(settings.maximumLifetimeSeconds,step.endProviderSeconds-parcel.emission->providerBirthSeconds);
				if(endAge<=parcel.headAgeSeconds){++expired;continue;}
				WaterSourceSweep sweep; sweep.emission=parcel.emission;sweep.water=water;sweep.key=step.key;sweep.key.segmentSequence=parcel.emission->sequence;sweep.beginAgeSeconds=parcel.headAgeSeconds;sweep.endAgeSeconds=endAge;
				const auto start=SampleWaterSourceBallistic(*parcel.emission,sweep.beginAgeSeconds),end=SampleWaterSourceBallistic(*parcel.emission,endAge);
				if(!start.Succeeded()||!end.Succeeded()){out.reason=WaterSourceRuntimeReason::Invalid;return out;}sweep.start=start.position;sweep.end=end.position;
				const auto wet=queries.wet(sweep);const auto solid=queries.solid(sweep);
				if(!SameSweep(wet.sweep,sweep)||!SameSweep(solid.sweep,sweep)){out.reason=WaterSourceRuntimeReason::Stale;return out;}
				if(wet.status!=WaterSourceWetStatus::Complete){out.reason=wet.status==WaterSourceWetStatus::Unsupported?WaterSourceRuntimeReason::Unsupported:WaterSourceRuntimeReason::Incomplete;return out;}
				const auto decision=SourceTraversal::Decide(*water,sweep.key,current,wet.candidates,true,settings.maximumWetCandidates,solid.receipt,step.sourceBodyExclusion,recipe->enabled,true);
				if(decision.decision==SourceTraversal::Decision::Blocked){++blocked;continue;}
				if(decision.decision==SourceTraversal::Decision::WetHit)
				{
					const auto& hit=*decision.selected;const double age=sweep.beginAgeSeconds+hit.fraction*(sweep.endAgeSeconds-sweep.beginAgeSeconds);
					const auto actual=SampleWaterSourceBallistic(*parcel.emission,age);const auto delta=Scene::LocalizeWorldPosition(hit.hitPosition,actual.position,.01);
					const auto sample=SampleWaterSurfaceBody(*water,hit.body,hit.hitPosition);
					if(!actual.Succeeded()||!delta.Succeeded()||glm::length(delta.offsetMetres)>1e-6||!sample.Succeeded()||!sample.sample||sample.sample->identity!=hit.body){out.reason=WaterSourceRuntimeReason::QueryFailure;return out;}
					const auto height=Scene::LocalizeWorldPosition(hit.hitPosition,sample.sample->surfacePosition,.01);
					if(!height.Succeeded()||std::abs(height.offsetMetres.y)>1e-6){out.reason=WaterSourceRuntimeReason::QueryFailure;return out;}
					const auto velocity=parcel.emission->initialVelocity+parcel.emission->gravity*age-sample.sample->surfaceVelocityMetresPerSecond-sample.sample->meanCurrentMetresPerSecond;
					const double normalSpeed=glm::dot(velocity,sample.sample->normal);
					WaterRippleImpulse impulse;impulse.body=hit.body;impulse.sourceId=current.objectId;impulse.sequence=parcel.emission->sequence;impulse.epoch=step.dispatchTarget.epoch;impulse.targetTick=step.dispatchTarget.tick;impulse.position=sample.sample->surfacePosition;
					impulse.radiusMetres=std::clamp(std::sqrt(parcel.emission->recipe->flowCubicMetresPerSecond/(3.141592653589793*std::max(.01,parcel.emission->recipe->speedMetresPerSecond))),.01,.5);
					// Local ripple only: empirical bounded momentum proxy; volume is
					// retained for effect accounting and never raises an authored level.
					impulse.velocityImpulseMetresPerSecond=std::clamp(normalSpeed*parcel.emission->volumeCubicMetres*100,-1.0,1.0);
					impacts.push_back({sweep.key,parcel.emission,*sample.sample,water->publicationRevision,hit.componentGeneration,velocity,hit.fraction,impulse});continue;
				}
				if(decision.decision!=SourceTraversal::Decision::Miss){out.reason=decision.decision==SourceTraversal::Decision::Stale?WaterSourceRuntimeReason::Stale:decision.decision==SourceTraversal::Decision::Capacity?WaterSourceRuntimeReason::Capacity:WaterSourceRuntimeReason::Incomplete;return out;}
				const auto tail=SampleWaterSourceBallistic(*parcel.emission,std::max(0.0,endAge-parcel.emission->durationSeconds));if(!tail.Succeeded()){out.reason=WaterSourceRuntimeReason::Invalid;return out;}
				if(endAge>=settings.maximumLifetimeSeconds)++expired;else{surviving.push_back({parcel.emission,endAge,end.position,tail.position});++missed;}
			}
		}
		catch(...){out.impacts.clear();out.reason=WaterSourceRuntimeReason::QueryFailure;return out;}
		if(impacts.size()>kMaximumWaterRippleImpulses){out.reason=WaterSourceRuntimeReason::Capacity;return out;}
		next->parcels=std::move(surviving);out.impacts=std::move(impacts);out.blocked=blocked;out.missed=missed;out.expired=expired;out.state=next;out.reason=WaterSourceRuntimeReason::None;return out;
	}
}
