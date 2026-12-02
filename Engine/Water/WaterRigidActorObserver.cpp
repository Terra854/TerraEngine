#include "WaterRigidActorObserver.h"
#include "Water/WaterActorForceDomain.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <glm/gtc/quaternion.hpp>

namespace TerraEngine::Water
{
	using namespace Physics;
	using namespace Physics::Backend;
	namespace
	{
		bool Finite(glm::dvec3 value) noexcept
		{ return std::isfinite(value.x)&&std::isfinite(value.y)&&std::isfinite(value.z); }
		glm::dvec3 Vector(PhysicsVector3 value) noexcept { return {value.x,value.y,value.z}; }
		bool Same(const WaterRigidActorBinding& a,const WaterRigidActorBinding& b) noexcept
		{
			return a.participant.body==b.participant.body&&a.participant.objectId==b.participant.objectId
				&&a.participant.objectGeneration==b.participant.objectGeneration&&a.participant.componentGeneration==b.participant.componentGeneration
				&&a.frame==b.frame&&a.sceneGeneration==b.sceneGeneration&&a.interactionGeneration==b.interactionGeneration
				&&a.providerKind==b.providerKind&&a.localSamplePoints==b.localSamplePoints&&a.forcesEnabled==b.forcesEnabled;
		}
		bool Valid(const WaterRigidActorBinding& actor) noexcept
		{
			if(actor.participant.objectId==EMPTY_UUID||!actor.participant.body.IsValid()||!actor.participant.objectGeneration
				||!actor.participant.componentGeneration||!actor.frame.IsValid()||!actor.sceneGeneration||!actor.interactionGeneration
				||actor.localSamplePoints.empty()||actor.localSamplePoints.size()>256)return false;
			return std::all_of(actor.localSamplePoints.begin(),actor.localSamplePoints.end(),[](auto point){return Finite(point)&&glm::length(point)<=8192;});
		}
		bool Valid(const WaterRigidForceSettings& settings) noexcept
		{
			const double positive[]{settings.densityKilogramsPerCubicMetre,
				settings.gravityMetresPerSecondSquared,settings.maximumPointForceNewtons};
			for(double value:positive)if(!std::isfinite(value)||value<=0)return false;
			return std::isfinite(settings.linearDragNewtonsPerMetrePerSecond)&&settings.linearDragNewtonsPerMetrePerSecond>=0;
		}
		bool State(const PhysicsBackendBodyState& state,const WaterRigidActorBinding& actor) noexcept
		{
			constexpr auto fields=PhysicsBodyStateFieldMask::Pose|PhysicsBodyStateFieldMask::LinearVelocity|PhysicsBodyStateFieldMask::AngularVelocity|PhysicsBodyStateFieldMask::Mass;
			return state.handle==actor.participant.body&&state.objectId==actor.participant.objectId&&state.objectGeneration==actor.participant.objectGeneration
				&&state.componentGeneration==actor.participant.componentGeneration&&HasPhysicsBodyStateFields(state.fields,fields)
				&&state.pose.IsFinite()&&state.linearVelocity.IsFinite()&&state.angularVelocity.IsFinite()&&std::isfinite(state.mass)&&state.mass>0;
		}
		std::shared_ptr<const WaterPreparedBody> StillPool(const WaterSurfaceState& root) noexcept
		{
			if(!root.disturbances.empty())return {};
			std::shared_ptr<const WaterPreparedBody> selected;
			for(const auto& body:root.bodies)if(body&&body->enabled) {
				if(selected||body->identity.objectId==EMPTY_UUID||body->identity.sceneGeneration!=root.sceneGeneration||!body->identity.objectGeneration
					||!body->identity.authoredRevision||!body->componentGeneration||!body->transformRevision
					||body->outdoor||!body->boundary||!body->resources.empty()||!std::isfinite(body->boundary->bottomDepthMetres)
					||body->boundary->bottomDepthMetres<=0)return {};
				selected=body;
			}
			return selected;
		}
		bool Point(const PhysicsBackendBodyState& state,glm::dvec3 sample,glm::dvec3& localPoint,glm::dvec3& offset) noexcept
		{
			const auto& q=state.pose.rotation;
			const glm::dquat rotation{q.w,q.x,q.y,q.z};
			const double norm=glm::dot(rotation,rotation);
			if(!std::isfinite(norm)||std::abs(norm-1)>1e-5)return false;
			offset=rotation*sample;localPoint=Vector(state.pose.position)+offset;
			return Finite(localPoint)&&Finite(offset);
		}
		// Clip the supported height interval before finding its fraction inside a sampled water column.
		// Offsets are relative to the force point so the same interval can be used in any canonical cell.
		struct ForceSlab
		{
			double lowerOffsetMetres,upperOffsetMetres,nominalHalfThickness;
			double HeightMetres() const noexcept { return upperOffsetMetres-lowerOffsetMetres; }
			double FractionBelow(double heightFromProbe) const noexcept
			{
				if(heightFromProbe<=lowerOffsetMetres)return 0.0;
				if(heightFromProbe>=upperOffsetMetres)return 1.0;
				if(lowerOffsetMetres>=0||upperOffsetMetres<=0)
					return (heightFromProbe-lowerOffsetMetres)/HeightMetres();
				// An in-collider probe still measures half immersion at its own height.
				// The quadratic reaches zero at the clipped end while keeping the
				// original slope at the probe. A linear renormalization weakens the
				// restoring torque and makes a float over-tilt on wave faces.
				const bool lower=heightFromProbe<0;
				const double half=lower?-lowerOffsetMetres:upperOffsetMetres;
				const double distanceFromEnd=1-std::abs(heightFromProbe)/half;
				const double fraction=.5*distanceFromEnd*(1+(1-half/nominalHalfThickness)*(1-distanceFromEnd));
				return lower?fraction:1-fraction;
			}
			double SubmergedFraction(double pointY,double bottomY,double surfaceY) const noexcept
			{
				return std::max(0.0,FractionBelow(surfaceY-pointY)-FractionBelow(bottomY-pointY));
			}
		};
		class RigidObserver final : public WaterPhysicsBoundObserver
		{
		public:
			RigidObserver(WaterRigidActorBinding actor,WaterRigidForceSettings settings):actor(std::move(actor)),settings(settings){}
			bool Bind(const WaterPhysicsDispatch& value) noexcept override
			{
				bound=false;pool.reset();river.reset();sampledBody.reset();dispatch={};
				const auto& token=value.token;
				if(!value.water||value.water->sceneGeneration!=actor.sceneGeneration||value.water->time.epoch!=token.waterTime.epoch
					||value.water->time.tick!=token.waterTime.tick||value.water->time.seconds!=token.waterTime.seconds
					||token.frame!=actor.frame||token.request.world.worldId!=actor.participant.body.worldId
					||token.request.world.worldGeneration!=actor.participant.body.worldGeneration||!token.request.IsValid()
					||!std::isfinite(token.maximumLocalMagnitudeMetres)||token.maximumLocalMagnitudeMetres<=0||token.maximumLocalMagnitudeMetres>8192)return false;
				pool=StillPool(*value.water);
				if(!pool&&actor.forcesEnabled)river=SelectRiverForceBody(*value.water);
				if(!pool&&!river&&actor.forcesEnabled)sampledBody=SelectSampledForceBody(*value.water);
				if(!pool&&!river&&!sampledBody)return false;
				if(river) {
					// Surface-mode queries must be above the fixed authored bed,
					// even when the actual body center is below it. This Y probe
					// comes from accepted River geometry, never a guessed flat top.
					const auto& geometry=*river->outdoor->river;
					if(geometry.vertices.empty())return false;
					double highest=geometry.vertices.front().positionMetres.y;
					for(const auto& vertex:geometry.vertices){if(!std::isfinite(vertex.positionMetres.y))return false;highest=std::max(highest,vertex.positionMetres.y);}
					const auto height=Scene::ApplyWorldDelta(geometry.anchor,{{},{0,highest,0}});
					if(!height.Succeeded())return false;
					riverProbeHeight=height.position;
				}
				dispatch=value;bound=true;return true;
			}
			PhysicsStepForcePreparation Prepare(const PhysicsBackendStepRequest& request,std::span<const PhysicsBackendBodyState> pre,
				std::span<PhysicsStepForceAtPoint> output,std::size_t& count) noexcept override
			{
				count=0;
				if(!bound||pre.size()!=1||!State(pre[0],actor)||pre[0].motionType!=PhysicsMotionType::Dynamic
					||request.world!=dispatch.token.request.world||request.tick!=dispatch.token.request.tick
					||request.deltaTime!=dispatch.token.request.deltaTime||request.collisionSteps!=1)return PhysicsStepForcePreparation::Rejected;
				if(!actor.forcesEnabled)return PhysicsStepForcePreparation::Ready;
				if(!pre[0].waterForcesSupported||!pre[0].waterCenterOfMassValid||!pre[0].waterVolumeValid||!pre[0].waterCenterOfMassPosition.IsFinite()
					||!std::isfinite(pre[0].waterDisplacedVolumeCubicMetres)||pre[0].waterDisplacedVolumeCubicMetres<=0
					||!std::isfinite(pre[0].waterColliderMinYMetres)||!std::isfinite(pre[0].waterColliderMaxYMetres)
					||pre[0].waterColliderMinYMetres>=pre[0].waterColliderMaxYMetres)return PhysicsStepForcePreparation::Rejected;
				const double colliderMinY=pre[0].waterColliderMinYMetres,colliderMaxY=pre[0].waterColliderMaxYMetres;
				const double halfThickness=(colliderMaxY-colliderMinY)*.5,volume=pre[0].waterDisplacedVolumeCubicMetres;
				if(output.size()<actor.localSamplePoints.size())return PhysicsStepForcePreparation::Capacity;
				std::size_t staged=0;
				for(const auto sample:actor.localSamplePoints)
				{
					glm::dvec3 point,offset;
					if(!Point(pre[0],sample,point,offset)||glm::length(point)>dispatch.token.maximumLocalMagnitudeMetres)return PhysicsStepForcePreparation::Rejected;
					// Offset probes must not extend buoyancy or drag past the collider after it leaves the water.
					const ForceSlab slab{std::max(-halfThickness,colliderMinY-point.y),
						std::min(halfThickness,colliderMaxY-point.y),halfThickness};
					if(slab.HeightMetres()<=0)continue;
					const auto canonical=Scene::ApplyWorldDelta(dispatch.token.canonicalOrigin,{{},point});
					if(!canonical.Succeeded())return PhysicsStepForcePreparation::Rejected;
					if(river) {
						PhysicsStepForceAtPoint term;bool wet=false;
						if(!PrepareRiverForce(pre[0],canonical.position,point,slab,volume,term,wet))return PhysicsStepForcePreparation::Rejected;
						if(wet)output[staged++]=term;
						continue;
					}
					if (sampledBody)
					{
						PhysicsStepForceAtPoint term;
						bool wet = false;
						if (!PrepareSampledForce(pre[0], canonical.position, point, slab, volume, term, wet))
							return PhysicsStepForcePreparation::Rejected;
						if (wet) output[staged++] = term;
						continue;
					}
					const auto footprint=ClassifyWaterFootprint(*pool->boundary,canonical.position);
					if(!footprint.Succeeded())return PhysicsStepForcePreparation::Rejected;
					if(!footprint.wet)continue; // exact far-cell/cutout dry proof before any localization
					const auto lower=Scene::ApplyWorldDelta(canonical.position,{{},{0,slab.lowerOffsetMetres,0}}),upper=Scene::ApplyWorldDelta(canonical.position,{{},{0,slab.upperOffsetMetres,0}});
					const auto floor=Scene::ApplyWorldDelta(pool->boundary->waterlineOrigin,{{},{0,-pool->boundary->bottomDepthMetres,0}});
					if(!lower.Succeeded()||!upper.Succeeded()||!floor.Succeeded())return PhysicsStepForcePreparation::Rejected;
					const auto compareY=[](const Scene::WorldPosition& a,const Scene::WorldPosition& b){return a.cell.y<b.cell.y?-1:a.cell.y>b.cell.y?1:a.offsetMetres.y<b.offsetMetres.y?-1:a.offsetMetres.y>b.offsetMetres.y?1:0;};
					if(compareY(upper.position,floor.position)<=0||compareY(lower.position,pool->boundary->waterlineOrigin)>=0)continue;
					const auto local=Scene::LocalizeWorldPosition(canonical.position,pool->boundary->waterlineOrigin,std::max(1e6,pool->boundary->bottomDepthMetres+slab.HeightMetres()+1));
					if(!local.Succeeded())return PhysicsStepForcePreparation::Rejected;
					const auto surface=Scene::ApplyWorldDelta(pool->boundary->waterlineOrigin,{{},{local.offsetMetres.x,0,local.offsetMetres.z}});
					if(!surface.Succeeded())return PhysicsStepForcePreparation::Rejected;
					const auto sampled=SampleWaterSurface(*dispatch.water,surface.position);
					if(!sampled.Succeeded())return PhysicsStepForcePreparation::Rejected;
					if(!sampled.sample)continue; // cutouts and finite outer exclusions contribute exactly zero
					if(sampled.sample->identity!=pool->identity||sampled.sample->surfaceVelocityMetresPerSecond!=glm::dvec3(0)
						||sampled.sample->meanCurrentMetresPerSecond!=glm::dvec3(0))return PhysicsStepForcePreparation::Rejected;
					const double fraction=slab.SubmergedFraction(local.offsetMetres.y,-pool->boundary->bottomDepthMetres,0.0);
					if(fraction==0)continue;
					const auto velocity=Vector(pre[0].linearVelocity)+glm::cross(Vector(pre[0].angularVelocity),point-Vector(pre[0].waterCenterOfMassPosition));
					auto force=-velocity*(settings.linearDragNewtonsPerMetrePerSecond*fraction/double(actor.localSamplePoints.size()));
					force.y+=settings.densityKilogramsPerCubicMetre*volume*settings.gravityMetresPerSecondSquared
						*fraction/double(actor.localSamplePoints.size());
					if(!Finite(force)||glm::length(force)>settings.maximumPointForceNewtons)return PhysicsStepForcePreparation::Rejected;
					PhysicsVector3 nativeForce{float(force.x),float(force.y),float(force.z)},nativePoint{float(point.x),float(point.y),float(point.z)};
					if(!nativeForce.IsFinite()||!nativePoint.IsFinite())return PhysicsStepForcePreparation::Rejected;
					output[staged++]={0,nativeForce,nativePoint,true};
				}
				// Only the final count admits these private terms. A rejected later
				// sample cannot leave a partial native batch or an Applied receipt.
				count=staged;return PhysicsStepForcePreparation::Ready;
			}
		private:
			bool PrepareSampledForce(const PhysicsBackendBodyState &state, const Scene::WorldPosition &point,
				glm::dvec3 nativePoint, const ForceSlab &slab, double volume, PhysicsStepForceAtPoint &term, bool &wet) const noexcept
			{
				const auto &outdoor = sampledBody->outdoor;
				const auto &waterline = outdoor && outdoor->ocean ? outdoor->ocean->seaLevel : sampledBody->boundary->waterlineOrigin;
				auto probe = point;
				probe.cell.y = waterline.cell.y;
				probe.offsetMetres.y = waterline.offsetMetres.y;
				// Query the column at its authored waterline even when the actor's
				// center is below the bed. The actual wetted interval is clipped below.
				const auto sampled = SampleWaterSurfaceBody(*dispatch.water, sampledBody->identity, probe);
				if (!sampled.Succeeded()) return false;
				if (!sampled.sample) return true;
				const auto &surface = *sampled.sample;
				const double depth = surface.bottomDepthMetres;
				const auto floor = Scene::ApplyWorldDelta(probe, {{}, {0, -depth, 0}});
				const auto lower = Scene::ApplyWorldDelta(point, {{}, {0, slab.lowerOffsetMetres, 0}});
				const auto upper = Scene::ApplyWorldDelta(point, {{}, {0, slab.upperOffsetMetres, 0}});
				if (!floor.Succeeded() || !lower.Succeeded() || !upper.Succeeded() || !std::isfinite(depth) || depth <= 0)
					return false;
				const auto compareY = [](const auto &a, const auto &b) {
					return a.cell.y < b.cell.y ? -1 : a.cell.y > b.cell.y ? 1 : a.offsetMetres.y < b.offsetMetres.y ? -1 : a.offsetMetres.y > b.offsetMetres.y ? 1 : 0;
				};
				if (compareY(upper.position, floor.position) <= 0 || compareY(lower.position, surface.surfacePosition) >= 0)
					return true;
				const auto local = Scene::LocalizeWorldPosition(point, probe, std::max(1e6, depth + slab.HeightMetres() + 1));
				const auto top = Scene::LocalizeWorldPosition(surface.surfacePosition, probe, 1e6);
				if (!local.Succeeded() || !top.Succeeded()) return false;
				const double fraction = slab.SubmergedFraction(local.offsetMetres.y, -depth, top.offsetMetres.y);
				if (fraction == 0) return true;
				return ComposeFluidForce(state, nativePoint, surface, fraction, volume, term, wet);
			}

			bool ComposeFluidForce(const PhysicsBackendBodyState &state, glm::dvec3 nativePoint, const WaterStillSample &surface,
				double fraction, double volume, PhysicsStepForceAtPoint &term, bool &wet) const noexcept
			{
				const auto pointVelocity = Vector(state.linearVelocity) + glm::cross(Vector(state.angularVelocity),
					nativePoint - Vector(state.waterCenterOfMassPosition));
				const auto relative = pointVelocity - surface.surfaceVelocityMetresPerSecond - surface.meanCurrentMetresPerSecond;
				const double share = fraction / double(actor.localSamplePoints.size());
				auto force = -relative * (settings.linearDragNewtonsPerMetrePerSecond * share);
				force.y += settings.densityKilogramsPerCubicMetre * volume * settings.gravityMetresPerSecondSquared * share;
				if (!Finite(force) || glm::length(force) > settings.maximumPointForceNewtons) return false;
				const PhysicsVector3 nativeForce{float(force.x), float(force.y), float(force.z)},
					at{float(nativePoint.x), float(nativePoint.y), float(nativePoint.z)};
				if (!nativeForce.IsFinite() || !at.IsFinite()) return false;
				term = {0, nativeForce, at, true};
				wet = true;
				return true;
			}

			bool PrepareRiverForce(const PhysicsBackendBodyState& state,const Scene::WorldPosition& point,
				glm::dvec3 nativePoint,const ForceSlab& slab,double volume,PhysicsStepForceAtPoint& term,bool& wet) const noexcept
			{
				wet=false;
				const auto footprint=ClassifyWaterFootprint(*river->boundary,point);
				if(!footprint.Succeeded())return false;
				if(!footprint.wet)return true;
				auto probe=point;probe.cell.y=riverProbeHeight.cell.y;probe.offsetMetres.y=riverProbeHeight.offsetMetres.y;
				const auto geometric=SampleWaterRiver(*river->outdoor->river,probe,WaterSampleDomain::Surface);
				const auto sampled=SampleWaterSurfaceBody(*dispatch.water,river->identity,probe);
				if(geometric.reason!=WaterRiverReason::None||!geometric.sample.wet||!sampled.Succeeded()||!sampled.sample
					||sampled.sample->identity!=river->identity||!Finite(sampled.sample->meanCurrentMetresPerSecond)
					||!Finite(sampled.sample->surfaceVelocityMetresPerSecond))return false;
				const double depth=geometric.sample.bottomDepthMetres;
				if(!std::isfinite(depth)||depth<=0||sampled.sample->bottomDepthMetres!=depth)return false;
				const auto floor=Scene::ApplyWorldDelta(geometric.sample.surfacePosition,{{},{0,-depth,0}});
				const auto lower=Scene::ApplyWorldDelta(point,{{},{0,slab.lowerOffsetMetres,0}}),upper=Scene::ApplyWorldDelta(point,{{},{0,slab.upperOffsetMetres,0}});
				if(!floor.Succeeded()||!lower.Succeeded()||!upper.Succeeded())return false;
				const auto compare=[](const auto& a,const auto& b){return a.cell.y<b.cell.y?-1:a.cell.y>b.cell.y?1:a.offsetMetres.y<b.offsetMetres.y?-1:a.offsetMetres.y>b.offsetMetres.y?1:0;};
				if(compare(upper.position,floor.position)<=0||compare(lower.position,sampled.sample->surfacePosition)>=0)return true;
				const auto local=Scene::LocalizeWorldPosition(point,geometric.sample.surfacePosition,std::max(1e6,depth+slab.HeightMetres()+1));
				const auto top=Scene::LocalizeWorldPosition(sampled.sample->surfacePosition,geometric.sample.surfacePosition,1e6);
				if(!local.Succeeded()||!top.Succeeded())return false;
				// Ambient elevation moves only the actual sampled top. The bed is
				// fixed to this accepted River triangle's authored top/depth.
				const double fraction=slab.SubmergedFraction(local.offsetMetres.y,-depth,top.offsetMetres.y);
				if(fraction==0)return true;
				const auto pointVelocity=Vector(state.linearVelocity)+glm::cross(Vector(state.angularVelocity),nativePoint-Vector(state.waterCenterOfMassPosition));
				const auto relative=pointVelocity-sampled.sample->surfaceVelocityMetresPerSecond-sampled.sample->meanCurrentMetresPerSecond;
				auto force=-relative*(settings.linearDragNewtonsPerMetrePerSecond*fraction/double(actor.localSamplePoints.size()));
				force.y+=settings.densityKilogramsPerCubicMetre*volume*settings.gravityMetresPerSecondSquared*fraction/double(actor.localSamplePoints.size());
				if(!Finite(force)||glm::length(force)>settings.maximumPointForceNewtons)return false;
				const PhysicsVector3 nativeForce{float(force.x),float(force.y),float(force.z)},at{float(nativePoint.x),float(nativePoint.y),float(nativePoint.z)};
				if(!nativeForce.IsFinite()||!at.IsFinite())return false;
				term={0,nativeForce,at,true};wet=true;return true;
			}
			WaterRigidActorBinding actor;
			WaterRigidForceSettings settings;
			WaterPhysicsDispatch dispatch;
			std::shared_ptr<const WaterPreparedBody> pool,river,sampledBody;
			Scene::WorldPosition riverProbeHeight;
			bool bound=false;
		};
	}
	WaterRigidObserverResult PrepareWaterRigidActorObserver(const WaterRigidActorBinding& captured,const WaterRigidActorBinding& current,const WaterRigidForceSettings& settings)
	{
		if(!Valid(captured)||!Valid(settings))return {};
		if(!Same(captured,current))return {WaterRigidObserverReason::Stale,{}};
		if(captured.providerKind!=WaterRigidProviderKind::PhysicsRigidBody)return {WaterRigidObserverReason::UnsupportedProvider,{}};
		return {WaterRigidObserverReason::Ready,std::make_unique<RigidObserver>(captured,settings)};
	}
	WaterRigidContactInput CopyWaterRigidContactInput(const WaterRigidActorBinding& captured,const WaterRigidActorBinding& current,
		const WaterPhysicsDispatch& dispatch,const WaterPhysicsStepCompletion& completed)
	{
		WaterRigidContactInput result;result.actor=captured;result.token=dispatch.token;result.water=dispatch.water;
		if(!Valid(captured)||!Same(captured,current)||!dispatch.water||dispatch.water->sceneGeneration!=captured.sceneGeneration)
		{result.reason=WaterRigidContactInputReason::Stale;return result;}
		const auto& a=completed.token;const auto& b=dispatch.token;
		if(dispatch.water->time.epoch!=b.waterTime.epoch||dispatch.water->time.tick!=b.waterTime.tick||dispatch.water->time.seconds!=b.waterTime.seconds
			||b.frame!=captured.frame||b.request.world.worldId!=captured.participant.body.worldId||b.request.world.worldGeneration!=captured.participant.body.worldGeneration
			||a.scheduleId!=b.scheduleId||a.ordinal!=b.ordinal||a.frame!=b.frame||a.request.world!=b.request.world||a.request.tick!=b.request.tick
			||a.request.deltaTime!=b.request.deltaTime||a.request.substepIndex!=b.request.substepIndex||a.request.explicitPausedStep!=b.request.explicitPausedStep
			||a.canonicalOrigin!=b.canonicalOrigin||a.maximumLocalMagnitudeMetres!=b.maximumLocalMagnitudeMetres||a.waterTime.epoch!=b.waterTime.epoch
			||a.waterTime.tick!=b.waterTime.tick||a.waterTime.seconds!=b.waterTime.seconds||completed.participants.size()!=1
			||completed.pre.size()!=1||completed.post.size()!=1||!State(completed.pre[0],captured)||!State(completed.post[0],captured))return result;
		const auto& participant=completed.participants[0];
		if(participant.body!=captured.participant.body||participant.objectId!=captured.participant.objectId
			||participant.objectGeneration!=captured.participant.objectGeneration||participant.componentGeneration!=captured.participant.componentGeneration)return result;
		if(captured.providerKind!=WaterRigidProviderKind::PhysicsRigidBody||!StillPool(*dispatch.water)
			||completed.pre[0].motionType!=PhysicsMotionType::Dynamic||completed.post[0].motionType!=PhysicsMotionType::Dynamic
			||completed.pre[0].pose.rotation!=completed.post[0].pose.rotation||Vector(completed.pre[0].angularVelocity)!=glm::dvec3(0)
			||Vector(completed.post[0].angularVelocity)!=glm::dvec3(0))
		{result.reason=WaterRigidContactInputReason::UnsupportedMotion;return result;}
		for(const auto sample:captured.localSamplePoints) {
			glm::dvec3 pre,post,offset;
			if(!Point(completed.pre[0],sample,pre,offset)||!Point(completed.post[0],sample,post,offset)
				||glm::length(pre)>b.maximumLocalMagnitudeMetres||glm::length(post)>b.maximumLocalMagnitudeMetres)return result;
			const auto from=Scene::ApplyWorldDelta(b.canonicalOrigin,{{},pre}),to=Scene::ApplyWorldDelta(b.canonicalOrigin,{{},post});
			if(!from.Succeeded()||!to.Succeeded())return result;
			result.candidateSampleSegments.push_back({from.position,to.position});
		}
		result.actor=captured;result.token=b;result.water=dispatch.water;
		// Even identical endpoint rotations do not prove a straight real path.
		// A future actual Jolt trajectory receipt must authorize continuous contact.
		result.reason=WaterRigidContactInputReason::AwaitingTrajectoryAuthority;
		return result;
	}
}
