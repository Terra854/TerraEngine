// Testing-only CPU owner telemetry. The protected publisher supplies one coherent
// accepted surface/source/actor tuple; this header never queries live systems.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/Water/WaterNativeTrace.h"
#include "Water/WaterSourceRuntime.h"
#include "Water/WaterActorForceFactory.h"
#include "Water/WaterSourceSubcellIngress.h"
#include "Water/WaterNativeContactPublication.h"
#include "Water/WaterInteractionFoam.h"
#include "Water/WaterWaveEffectsPublication.h"
#include <algorithm>
#include <cstddef>
#include <memory>
#include <cmath>
#include <limits>
#include <set>
#include <string>
namespace TerraEngine::TestSupport::WaterRuntimeReceipts
{
	using Json=nlohmann::json;
	using namespace Water;
	enum class Reason : std::uint8_t {Ready,InvalidSurface,SourceMismatch,ActorMismatch,InvalidNumeric,Capacity};
	struct BuildResult
	{
		Reason reason=Reason::InvalidSurface;
		Json row;
		[[nodiscard]] bool Succeeded() const noexcept{return reason==Reason::Ready;}
	};
	// These are observer-copy ceilings, not engine capability declarations. An
	// oversized owner emits unavailable, never a truncated successful receipt.
	inline constexpr std::size_t kMaximumBodies=2048,kMaximumSourceRows=32,
		kMaximumSourceDetails=16384,kMaximumActorRows=256,kMaximumCompletions=32,
		kMaximumParticipantRows=8192,kMaximumForceTerms=65536,kMaximumPostInputs=8192;
	namespace Detail
	{
		inline std::string U(std::uint64_t n){return std::to_string(n);}
		inline Json Id(const UUID& id){return WaterNativeTrace::EncodeUuid(id.data()).data();}
		template<class V> inline bool Finite3(const V& v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
		template<class V> inline Json Vec(const V& v){return Json::array({v.x,v.y,v.z});}
		inline bool Valid(const Scene::WorldPosition& p){return SourceTraversal::Canonical(p);}
		inline Json Position(const Scene::WorldPosition& p){return {{"cell",{{"x",std::to_string(p.cell.x)},{"y",std::to_string(p.cell.y)},{"z",std::to_string(p.cell.z)}}},{"offsetMetres",Vec(p.offsetMetres)}};}
		inline bool Time(const WaterTime& a,const WaterTime& b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
		inline bool Valid(const WaterTime& t){return t.epoch&&std::isfinite(t.seconds)&&t.seconds>=0;}
		inline Json Time(const WaterTime& t){return {{"epoch",U(t.epoch)},{"tick",U(t.tick)},{"seconds",t.seconds}};}
		inline Json World(const Physics::PhysicsWorldHandle& v){return {{"id",U(v.worldId.value)},{"generation",U(v.worldGeneration)}};}
		inline Json Frame(const Physics::PhysicsFrameHandle& v){return {{"id",U(v.frameId.value)},{"generation",U(v.frameGeneration)}};}
		inline Json Body(const Physics::PhysicsBodyHandle& v){return {{"world",World({v.worldId,v.worldGeneration})},{"slotIndex",v.slotIndex},{"slotGeneration",U(v.slotGeneration)}};}
		inline Json Identity(const WaterBodyIdentity& v){return {{"objectId",Id(v.objectId)},{"sceneGeneration",U(v.sceneGeneration)},{"objectGeneration",U(v.objectGeneration)},{"authoredRevision",U(v.authoredRevision)}};}
		inline Json Source(const SourceTraversal::SourceKey& v){return {{"objectId",Id(v.objectId)},{"sceneGeneration",U(v.scene)},{"objectGeneration",U(v.objectGeneration)},{"componentGeneration",U(v.componentGeneration)}};}
		inline Json Actor(const WaterActorIdentity& v){return {{"objectId",Id(v.objectId)},{"sceneGeneration",U(v.sceneGeneration)},{"objectGeneration",U(v.objectGeneration)},{"rigidComponentGeneration",U(v.rigidComponentGeneration)},{"interactionGeneration",U(v.interactionGeneration)},{"requiresForces",v.requiresForces}};}
		inline Json Segment(const SourceTraversal::SegmentKey& v){return {{"source",Source(v.source)},{"world",World(v.world)},{"frame",Frame(v.frame)},{"providerTick",U(v.providerTick)},{"waterEpoch",U(v.waterEpoch)},{"waterTick",U(v.waterTick)},{"segmentSequence",U(v.segmentSequence)}};}
		inline Json Guard(const WaterPhysicsGuard& v){return {{"sceneGeneration",U(v.sceneGeneration)},{"waterEpoch",U(v.waterEpoch)},{"authoredRevision",U(v.authoredRevision)},{"physicsScheduleGeneration",U(v.physicsScheduleGeneration)}};}
		inline Json Token(const WaterPhysicsStepToken& t){return {{"scheduleId",U(t.scheduleId)},{"ordinal",U(t.ordinal)},{"frame",Frame(t.frame)},{"world",World(t.request.world)},{"providerTick",U(t.request.tick)},{"providerSubstepIndex",t.request.substepIndex},{"providerDeltaSeconds",t.request.deltaTime},{"explicitPausedStep",t.request.explicitPausedStep},{"waterTime",Time(t.waterTime)},{"canonicalOrigin",Position(t.canonicalOrigin)},{"maximumLocalMagnitudeMetres",t.maximumLocalMagnitudeMetres}};}
		inline bool Same(const WaterPhysicsStepToken& a,const WaterPhysicsStepToken& b){return a.scheduleId==b.scheduleId&&a.ordinal==b.ordinal&&a.frame==b.frame&&a.request.world==b.request.world&&a.request.tick==b.request.tick&&a.request.deltaTime==b.request.deltaTime&&a.request.substepIndex==b.request.substepIndex&&a.request.explicitPausedStep==b.request.explicitPausedStep&&Time(a.waterTime,b.waterTime)&&a.canonicalOrigin==b.canonicalOrigin&&a.maximumLocalMagnitudeMetres==b.maximumLocalMagnitudeMetres;}
		inline const char* SourceReason(WaterSourceRuntimeReason r){switch(r){case WaterSourceRuntimeReason::None:return "None";case WaterSourceRuntimeReason::Invalid:return "Invalid";case WaterSourceRuntimeReason::Stale:return "Stale";case WaterSourceRuntimeReason::Retired:return "Retired";case WaterSourceRuntimeReason::Incomplete:return "Incomplete";case WaterSourceRuntimeReason::Unsupported:return "Unsupported";case WaterSourceRuntimeReason::Capacity:return "Capacity";case WaterSourceRuntimeReason::QueryFailure:return "QueryFailure";}return "Unknown";}
		inline const char* ActorReason(WaterActorRowReason r){switch(r){case WaterActorRowReason::Ready:return "Ready";case WaterActorRowReason::Disabled:return "Disabled";case WaterActorRowReason::PendingProvider:return "PendingProvider";case WaterActorRowReason::InvalidAuthoring:return "InvalidAuthoring";case WaterActorRowReason::Stale:return "Stale";case WaterActorRowReason::UnsupportedMotion:return "UnsupportedMotion";case WaterActorRowReason::UnsupportedProvider:return "UnsupportedProvider";case WaterActorRowReason::UnsupportedVolume:return "UnsupportedVolume";case WaterActorRowReason::UnsupportedGravity:return "UnsupportedGravity";case WaterActorRowReason::UnsupportedWaterDomain:return "UnsupportedWaterDomain";case WaterActorRowReason::UnsupportedSamplingRange:return "UnsupportedSamplingRange";case WaterActorRowReason::Capacity:return "Capacity";}return "Unknown";}
		inline bool ValidSource(const SourceTraversal::SourceKey& s,std::uint64_t scene){return s.objectId!=EMPTY_UUID&&s.scene==scene&&s.objectGeneration&&s.componentGeneration;}
		inline bool ValidSegment(const SourceTraversal::SegmentKey& s,const SourceTraversal::SourceKey& source,const WaterSurfaceState& water){return s.source==source&&s.world.IsValid()&&s.frame.IsValid()&&s.providerTick&&s.waterEpoch==water.time.epoch&&s.waterTick<=water.time.tick;}
		inline bool EmissionValid(const WaterSourceEmission& e,const SourceTraversal::SourceKey& source){return e.recipe&&e.recipe->source==source&&e.sequence&&e.recipe->authoredRevision&&e.recipe->outlet.reason==WaterSourceOutletReason::Ready&&e.recipe->outlet.transformRevision&&Valid(e.recipe->outlet.position)&&Finite3(e.recipe->outlet.direction)&&std::isfinite(e.providerBirthSeconds)&&e.providerBirthSeconds>=0&&std::isfinite(e.durationSeconds)&&e.durationSeconds>0&&std::isfinite(e.volumeCubicMetres)&&e.volumeCubicMetres>=0&&Finite3(e.initialVelocity)&&Finite3(e.gravity);}
		inline Json Emission(const WaterSourceEmission& e){return {{"sequence",U(e.sequence)},{"recipeAuthoredRevision",U(e.recipe->authoredRevision)},{"outletTransformRevision",U(e.recipe->outlet.transformRevision)},{"outlet",Position(e.recipe->outlet.position)},{"direction",Vec(e.recipe->outlet.direction)},{"providerBirthSeconds",e.providerBirthSeconds},{"durationSeconds",e.durationSeconds},{"volumeCubicMetres",e.volumeCubicMetres},{"initialVelocityMetresPerSecond",Vec(e.initialVelocity)},{"gravityMetresPerSecondSquared",Vec(e.gravity)}};}
		inline bool ValidState(const Physics::Backend::PhysicsBackendBodyState& s,const Physics::Backend::PhysicsStepParticipant& p)
		{
			constexpr auto fields=Physics::PhysicsBodyStateFieldMask::Pose|Physics::PhysicsBodyStateFieldMask::LinearVelocity|Physics::PhysicsBodyStateFieldMask::AngularVelocity|Physics::PhysicsBodyStateFieldMask::Mass;
			const bool boundsValid=std::isfinite(s.waterColliderMinYMetres)&&std::isfinite(s.waterColliderMaxYMetres)
				&&s.waterColliderMinYMetres<s.waterColliderMaxYMetres;
			return s.handle==p.body&&s.objectId==p.objectId&&s.objectGeneration==p.objectGeneration&&s.componentGeneration==p.componentGeneration&&Physics::HasPhysicsBodyStateFields(s.fields,fields)&&Finite3(s.pose.position)&&Finite3(s.linearVelocity)&&Finite3(s.angularVelocity)&&std::isfinite(s.pose.rotation.w)&&std::isfinite(s.pose.rotation.x)&&std::isfinite(s.pose.rotation.y)&&std::isfinite(s.pose.rotation.z)&&std::isfinite(s.mass)&&s.mass>=0&&(!s.waterCenterOfMassValid||Finite3(s.waterCenterOfMassPosition))&&(!s.waterVolumeValid||(std::isfinite(s.waterDisplacedVolumeCubicMetres)&&boundsValid));
		}
		inline Json State(const Physics::Backend::PhysicsBackendBodyState& s)
		{
			// Keep the existing half-extent output and expose the actual force-clipping endpoints for exit checks.
			const double halfExtent=(double(s.waterColliderMaxYMetres)-s.waterColliderMinYMetres)*.5;
			return {{"fieldsMask",std::uint32_t(s.fields)},{"body",Body(s.handle)},{"frameLocalPose",{{"positionMetres",Vec(s.pose.position)},{"rotationWxyz",Json::array({s.pose.rotation.w,s.pose.rotation.x,s.pose.rotation.y,s.pose.rotation.z})}}},{"linearVelocityMetresPerSecond",Vec(s.linearVelocity)},{"angularVelocityRadiansPerSecond",Vec(s.angularVelocity)},{"massKilograms",s.mass},{"contactCount",s.contactCount},{"awake",s.awake},{"nativeWaterForcesSupported",s.waterForcesSupported},{"nativeWaterCenterOfMassValid",s.waterCenterOfMassValid},{"nativeWaterVolumeValid",s.waterVolumeValid},{"nativeWaterCenterOfMassFrameLocal",s.waterCenterOfMassValid?Vec(s.waterCenterOfMassPosition):Json(nullptr)},{"nativeDisplacedVolumeCubicMetres",s.waterVolumeValid?Json(s.waterDisplacedVolumeCubicMetres):Json(nullptr)},{"nativeVerticalHalfExtentMetres",s.waterVolumeValid?Json(halfExtent):Json(nullptr)},{"nativeColliderYBoundsFrameLocal",s.waterVolumeValid?Json::array({s.waterColliderMinYMetres,s.waterColliderMaxYMetres}):Json(nullptr)}};
		}
	}
	// Contact output has independent ceilings and semantics. Optical marks are
	// observations; only the separate protected impulse receipt may say Applied.
	inline constexpr std::size_t kMaximumContactRows=256,kMaximumContactPoints=2048,
		kMaximumContactMarks=2048,kMaximumContactPreparedImpulses=2048,
		kMaximumContactImpulseRows=2048,kMaximumContactPayloadBytes=2*1024*1024;
	namespace Detail
	{
		inline Json ContactSource(const ContactDraft::SourceKey& v){return {{"objectId",Id(v.objectId)},{"sceneGeneration",U(v.scene)},{"objectGeneration",U(v.objectGeneration)},{"interactionGeneration",U(v.componentGeneration)}};}
		inline bool ValidContactSource(const ContactDraft::SourceKey& v,std::uint64_t scene){return v.objectId!=EMPTY_UUID&&v.scene==scene&&v.objectGeneration&&v.componentGeneration;}
		inline const char* ContactStatus(WaterNativeContactStatus s){switch(s){case WaterNativeContactStatus::Observed:return "Observed";case WaterNativeContactStatus::NoAcceptedTarget:return "NoAcceptedTarget";case WaterNativeContactStatus::Unsupported:return "Unsupported";case WaterNativeContactStatus::Stale:return "Stale";case WaterNativeContactStatus::Capacity:return "Capacity";}return "Unknown";}
		inline const char* ImpulseStatus(WaterContactImpulseStatus s){switch(s){case WaterContactImpulseStatus::Prepared:return "Prepared";case WaterContactImpulseStatus::Applied:return "Applied";case WaterContactImpulseStatus::Dry:return "Dry";case WaterContactImpulseStatus::StaleSource:return "StaleSource";case WaterContactImpulseStatus::StaleWater:return "StaleWater";case WaterContactImpulseStatus::Unsupported:return "Unsupported";case WaterContactImpulseStatus::NoResources:return "NoResources";case WaterContactImpulseStatus::Capacity:return "Capacity";case WaterContactImpulseStatus::Duplicate:return "Duplicate";case WaterContactImpulseStatus::SolverRejected:return "SolverRejected";case WaterContactImpulseStatus::NoTouch:return "NoTouch";}return "Unknown";}
		inline bool ContactProofValid(const Physics::Backend::PhysicsKinematicTranslation& p,const WaterNativeContactRecipe& recipe){return p.completed&&p.targetAccepted&&p.status==Physics::Backend::PhysicsKinematicTrajectoryStatus::Completed&&p.commandId&&p.nativeAuthoritySerial&&p.frame==recipe.frame&&p.request.world.IsValid()&&p.request.tick&&std::isfinite(p.request.deltaTime)&&p.request.deltaTime>0&&p.participant.body.IsValid()&&p.participant.body.worldId==p.request.world.worldId&&p.participant.body.worldGeneration==p.request.world.worldGeneration&&p.participant.objectId==recipe.source.objectId&&p.participant.objectGeneration==recipe.source.objectGeneration&&p.participant.componentGeneration==recipe.rigidComponentGeneration;}
		inline Json ContactProof(const Physics::Backend::PhysicsKinematicTranslation& p){return {{"commandId",U(p.commandId)},{"nativeAuthoritySerial",U(p.nativeAuthoritySerial)},{"acceptedBoundaryTick",U(p.acceptedBoundaryTick)},{"frame",Frame(p.frame)},{"world",World(p.request.world)},{"providerTick",U(p.request.tick)},{"providerDeltaSeconds",p.request.deltaTime},{"targetAccepted",p.targetAccepted},{"completed",p.completed},{"continuation",p.continuation},{"body",Body(p.participant.body)}};}
		inline bool ContactProofValid(const Physics::Backend::PhysicsDynamicTranslation& proof,const WaterNativeContactRecipe& recipe)
		{
			const auto& actor=proof.participant;
			return proof.completed&&proof.status==Physics::Backend::PhysicsDynamicTrajectoryStatus::Completed&&proof.nativeAuthoritySerial
				&&proof.frame==recipe.frame&&proof.request.world.IsValid()&&proof.request.tick&&proof.request.collisionSteps==1
				&&std::isfinite(proof.request.deltaTime)&&proof.request.deltaTime>0
				&&actor.body.IsValid()&&actor.body.worldId==proof.request.world.worldId&&actor.body.worldGeneration==proof.request.world.worldGeneration
				&&actor.objectId==recipe.source.objectId&&actor.objectGeneration==recipe.source.objectGeneration&&actor.componentGeneration==recipe.rigidComponentGeneration
				&&proof.sweepStart.IsFinite()&&proof.sweepEnd.IsFinite()&&proof.sweepStart.rotation==proof.sweepEnd.rotation
				&&proof.sweepLinearVelocity.IsFinite()&&proof.worldHalfExtents.IsFinite()
				&&std::isfinite(proof.sweepEndFraction)&&proof.sweepEndFraction>=0&&proof.sweepEndFraction<=1;
		}
		inline Json ContactProof(const Physics::Backend::PhysicsDynamicTranslation& proof)
		{
			const auto& rotation=proof.sweepStart.rotation;
			return {{"authority","DynamicSolverSweep"},{"commandId",nullptr},{"nativeAuthoritySerial",U(proof.nativeAuthoritySerial)},
				{"frame",Frame(proof.frame)},{"world",World(proof.request.world)},{"providerTick",U(proof.request.tick)},
				{"providerDeltaSeconds",proof.request.deltaTime},{"completed",proof.completed},{"body",Body(proof.participant.body)},
				{"sweepStartFrameLocal",Vec(proof.sweepStart.position)},{"sweepEndFrameLocal",Vec(proof.sweepEnd.position)},
				{"sweepRotationWxyz",Json::array({rotation.w,rotation.x,rotation.y,rotation.z})},{"sweepEndFraction",proof.sweepEndFraction},
				{"sweepLinearVelocity",Vec(proof.sweepLinearVelocity)},{"worldHalfExtents",Vec(proof.worldHalfExtents)},
				{"discontinuityBefore",proof.discontinuityBefore},{"discontinuityAfter",proof.discontinuityAfter}};
		}
		inline Reason AppendContactReceipts(Json& actor,const WaterActorPublication& actors,const std::shared_ptr<const WaterSurfaceState>& water)
		{
			actor["contactsUnavailableReported"]=actors.contactsUnavailable;
			actor["contactInputGeneration"]=U(actors.contactInputGeneration);
			actor["contacts"]=nullptr;actor["contactImpulses"]=Json::array();
			if(actors.contactImpulses.size()>kMaximumContactImpulseRows)return Reason::Capacity;
			if(actors.contacts)
			{
				const auto& contacts=*actors.contacts;
				// A no-step frame may retain an older contact input generation. Its
				// exact surface owner and contact generation remain authoritative.
				if(contacts.surface!=water||!contacts.inputGeneration||contacts.inputGeneration!=actors.contactInputGeneration||contacts.guard.sceneGeneration!=water->sceneGeneration||contacts.guard.waterEpoch!=water->time.epoch||!contacts.schedule||contacts.schedule->guard!=contacts.guard)return Reason::ActorMismatch;
				if(contacts.rows.size()>kMaximumContactRows||contacts.completed.size()>kMaximumCompletions||contacts.schedule->slots.size()>kMaximumCompletions)return Reason::Capacity;
				Json envelope={{"proofScope","ObservedContactOpticalOnly"},{"surfaceRevision",U(water->publicationRevision)},{"waterTime",Time(water->time)},{"inputGeneration",U(contacts.inputGeneration)},{"guard",Guard(contacts.guard)},{"observedQualifiedStepsReported",U(contacts.observedQualifiedSteps)},{"appliedImpulseCountReported",U(contacts.appliedImpulseCount)},{"applicationProofFromMarks",false},{"rows",Json::array()}};
				std::size_t completedIndex=0,points=0,marks=0,prepared=0;
				for(const auto& slot:contacts.schedule->slots)for(const auto& expected:slot.consumers){if(completedIndex>=contacts.completed.size()||!contacts.completed[completedIndex]||!Same(contacts.completed[completedIndex]->token,expected)||!Time(expected.waterTime,slot.time)||expected.waterTime.epoch!=water->time.epoch||expected.waterTime.tick>water->time.tick)return Reason::ActorMismatch;++completedIndex;}
				if(completedIndex!=contacts.completed.size())return Reason::ActorMismatch;
				for(const auto& row:contacts.rows)
				{
					const auto& recipe=row.recipe;if(std::uint32_t(row.status)>std::uint32_t(WaterNativeContactStatus::Capacity)||!ValidContactSource(recipe.source,water->sceneGeneration)||!recipe.rigidComponentGeneration||!recipe.frame.IsValid()||recipe.points.empty()||!row.nextSequence)return Reason::ActorMismatch;
					if(recipe.points.size()>kMaximumContactPoints-points||row.observedMarks.size()>kMaximumContactMarks-marks||row.preparedImpulses.size()>kMaximumContactPreparedImpulses-prepared)return Reason::Capacity;points+=recipe.points.size();marks+=row.observedMarks.size();prepared+=row.preparedImpulses.size();
					Json item={{"source",ContactSource(recipe.source)},{"rigidComponentGeneration",U(recipe.rigidComponentGeneration)},{"authoredRevision",U(recipe.authoredRevision)},{"frame",Frame(recipe.frame)},{"status",ContactStatus(row.status)},{"statusCode",std::uint32_t(row.status)},{"pointCount",recipe.points.size()},{"pointStateCount",row.pointStates.size()},{"nextSequence",U(row.nextSequence)},{"latestTrajectory",nullptr},{"observedMarks",Json::array()},{"preparedImpulses",Json::array()}};
					for(const auto& point:recipe.points)if(!Finite3(point))return Reason::InvalidNumeric;
					if(row.trajectory){if(!ContactProofValid(*row.trajectory,recipe))return Reason::ActorMismatch;item["latestTrajectory"]=ContactProof(*row.trajectory);}
					item["latestDynamicTrajectory"]=nullptr;
					if(row.dynamicTrajectory) {
						if(row.trajectory||!ContactProofValid(*row.dynamicTrajectory,recipe))return Reason::ActorMismatch;
						item["latestDynamicTrajectory"]=ContactProof(*row.dynamicTrajectory);
					}
					for(const auto& mark:row.observedMarks)
					{
						if(mark.source!=recipe.source||!mark.sequence||!mark.providerTick||!Valid(mark.position)||!Valid(mark.time)||mark.time.epoch!=water->time.epoch||mark.time.tick>water->time.tick||!std::isfinite(mark.radiusMetres)||mark.radiusMetres<=0||!std::isfinite(mark.intensity)||mark.intensity<0||std::uint32_t(mark.kind)>std::uint32_t(InteractionMarkKind::Splash))return Reason::InvalidNumeric;
						const auto body=std::find_if(water->bodies.begin(),water->bodies.end(),[&](const auto& b){return b&&b->identity==mark.body&&b->componentGeneration==mark.componentGeneration&&b->transformRevision==mark.transformRevision;});if(body==water->bodies.end())return Reason::ActorMismatch;
						const auto step=std::find_if(contacts.completed.begin(),contacts.completed.end(),[&](const auto& done){return done&&done->token.frame==recipe.frame&&done->token.request.tick==mark.providerTick&&Time(done->token.waterTime,mark.time);});if(step==contacts.completed.end())return Reason::ActorMismatch;
						const auto& completion=**step;
						const auto exact=[&](const auto& p){return ContactProofValid(p,recipe)&&p.request.world==completion.token.request.world
							&&p.request.tick==mark.providerTick&&p.request.deltaTime==completion.token.request.deltaTime;};
						const auto kinematic=std::find_if(completion.kinematic.begin(),completion.kinematic.end(),exact);
						const auto dynamic=std::find_if(completion.dynamic.begin(),completion.dynamic.end(),exact);
						if((kinematic==completion.kinematic.end())==(dynamic==completion.dynamic.end()))return Reason::ActorMismatch;
						const auto provider=kinematic!=completion.kinematic.end()?ContactProof(*kinematic):ContactProof(*dynamic);
						item["observedMarks"].push_back({{"proofScope","ObservedOpticalOnly"},{"kind",mark.kind==InteractionMarkKind::Wake?"Wake":"Splash"},{"source",ContactSource(mark.source)},{"body",Identity(mark.body)},{"componentGeneration",U(mark.componentGeneration)},{"transformRevision",U(mark.transformRevision)},{"sequence",U(mark.sequence)},{"waterTime",Time(mark.time)},{"position",Position(mark.position)},{"radiusMetres",mark.radiusMetres},{"intensity",mark.intensity},{"provider",provider},{"token",Token(completion.token)},{"applied",false}});
					}
					for(const auto& impulse:row.preparedImpulses){if(impulse.sourceId!=recipe.source.objectId||!impulse.sequence||impulse.epoch!=water->time.epoch||!Valid(impulse.position)||!std::isfinite(impulse.radiusMetres)||impulse.radiusMetres<=0||!std::isfinite(impulse.velocityImpulseMetresPerSecond))return Reason::InvalidNumeric;item["preparedImpulses"].push_back({{"proofScope","PreparedOnly"},{"body",Identity(impulse.body)},{"sourceId",Id(impulse.sourceId)},{"sequence",U(impulse.sequence)},{"epoch",U(impulse.epoch)},{"targetTick",U(impulse.targetTick)},{"position",Position(impulse.position)},{"radiusMetres",impulse.radiusMetres},{"velocityMetresPerSecond",impulse.velocityImpulseMetresPerSecond},{"applied",false}});}
					envelope["rows"].push_back(std::move(item));
				}
				if(envelope.dump().size()>kMaximumContactPayloadBytes)return Reason::Capacity;actor["contacts"]=std::move(envelope);
			}
			else if(actors.contactInputGeneration)return Reason::ActorMismatch;
			for(const auto& receipt:actors.contactImpulses)
			{
				if(std::uint32_t(receipt.status)>std::uint32_t(WaterContactImpulseStatus::NoTouch)||!ValidContactSource(receipt.source,water->sceneGeneration)||!Valid(receipt.sourceTime)||!Valid(receipt.targetTime))return Reason::ActorMismatch;
				if(receipt.status==WaterContactImpulseStatus::Applied)
				{
					if(!receipt.sequence||(!receipt.commandId&&!receipt.nativeAuthoritySerial)||!receipt.providerTick||!receipt.preparedTarget||receipt.preparedTarget->sceneGeneration!=water->sceneGeneration||receipt.targetTime.epoch!=water->time.epoch||receipt.targetTime.tick>water->time.tick||!Time(receipt.preparedTarget->time,receipt.targetTime)||!actors.completedProvider)return Reason::ActorMismatch;
					const auto& output=*actors.completedProvider;if(output.publication.current!=water||output.inputGeneration!=actors.inputGeneration||!output.schedule||std::find(output.contactRoots.begin(),output.contactRoots.end(),receipt.preparedTarget)==output.contactRoots.end()||std::none_of(output.schedule->slots.begin(),output.schedule->slots.end(),[&](const auto& slot){return Time(slot.time,receipt.targetTime);}))return Reason::ActorMismatch;
				}
				actor["contactImpulses"].push_back({{"proofScope",receipt.status==WaterContactImpulseStatus::Applied?"ProtectedNativeAdoptedImpulse":"ContactImpulseDiagnostic"},{"status",ImpulseStatus(receipt.status)},{"statusCode",std::uint32_t(receipt.status)},{"source",ContactSource(receipt.source)},{"body",Identity(receipt.body)},{"sequence",U(receipt.sequence)},{"providerTick",U(receipt.providerTick)},{"commandId",U(receipt.commandId)},{"nativeAuthoritySerial",U(receipt.nativeAuthoritySerial)},{"sourceTime",Time(receipt.sourceTime)},{"targetTime",Time(receipt.targetTime)},{"rejectedCount",U(receipt.rejectedCount)},{"solverReasonCode",std::uint32_t(receipt.solverReason)},{"preparedTargetPresent",bool(receipt.preparedTarget)},{"preparedTargetRevision",receipt.preparedTarget?Json(U(receipt.preparedTarget->publicationRevision)):Json(nullptr)}});
			}
			if(actor["contactImpulses"].dump().size()>kMaximumContactPayloadBytes)return Reason::Capacity;
			return Reason::Ready;
		}
	}
	// Pure copied-owner builder for focused tests. It does not certify that a
	// caller obtained these pointers from a live protected boundary. Only the
	// parent's real post-swap call site supplies that authority.
	inline BuildResult BuildAcceptedCpu(const WaterPublication& publication,
		const std::shared_ptr<const WaterActorPublication>& actors,std::uint64_t observerEngineFrameId)
	{
		BuildResult out;const auto fail=[&](Reason reason){out.reason=reason;out.row=Json();return out;};
		const auto& water=publication.current;
		if(!observerEngineFrameId||!water||!water->sceneGeneration||!water->publicationRevision||!Detail::Valid(water->time))return fail(Reason::InvalidSurface);
		if(water->bodies.size()>kMaximumBodies)return fail(Reason::Capacity);
		Json bodies=Json::array();std::set<UUID> bodyIds;
		for(const auto& body:water->bodies){if(!body||!body->enabled||body->identity.sceneGeneration!=water->sceneGeneration||body->identity.objectId==EMPTY_UUID||!body->identity.objectGeneration||!body->identity.authoredRevision||!body->componentGeneration||!bodyIds.insert(body->identity.objectId).second)return fail(Reason::InvalidSurface);bodies.push_back({{"identity",Detail::Identity(body->identity)},{"componentGeneration",Detail::U(body->componentGeneration)},{"transformRevision",Detail::U(body->transformRevision)}});}
		Json disturbances = Json::array();
		if (water->disturbances.size() > kMaximumBodies) return fail(Reason::Capacity);
		for (const auto& disturbance : water->disturbances)
		{
			const auto& field = disturbance.frame;
			if (!field || !field->grid || !Detail::Time(field->time, water->time) ||
				field->grid->identity != disturbance.identity || !bodyIds.contains(disturbance.identity.objectId))
				return fail(Reason::InvalidSurface);
			if (field->tiles.size() > kMaximumWaterRippleActiveTiles) return fail(Reason::Capacity);
			const auto sourceIngress = std::count_if(field->sourceWatermarks.begin(), field->sourceWatermarks.end(),
				[](const auto& row) { return row.domain == kWaterSourceRippleDomain; });
			double peak = 0.0;
			// Inspect actual retained solver output for the native Source lane.
			// The authored level and optical readbacks are independent evidence.
			if (sourceIngress != 0)
				for (const auto& tile : field->tiles)
					for (const double displacement : tile.displacementMetres)
					{
						if (!std::isfinite(displacement)) return fail(Reason::InvalidNumeric);
						peak = std::max(peak, std::abs(displacement));
					}
			disturbances.push_back({{"body", Detail::Identity(disturbance.identity)}, {"activeTiles", field->tiles.size()},
				{"sourceIngressOwners", sourceIngress}, {"peakDisplacementMetres", sourceIngress ? Json(peak) : Json(nullptr)}});
		}
		Json sourceRows=Json::array();std::size_t sourceDetails=0;
		if(publication.sources)
		{
			if(publication.sources->water!=water)return fail(Reason::SourceMismatch);
			if(publication.sources->rows.size()>kMaximumSourceRows)return fail(Reason::Capacity);
			std::set<UUID> sourceIds;
			for(const auto& source:publication.sources->rows)
			{
				if(std::uint32_t(source.status)>std::uint32_t(WaterSourceRuntimeReason::QueryFailure)||!Detail::ValidSource(source.source,water->sceneGeneration)||!source.frame.IsValid()||!sourceIds.insert(source.source.objectId).second)return fail(Reason::SourceMismatch);
				Json row={{"source",Detail::Source(source.source)},{"frame",Detail::Frame(source.frame)},{"status",Detail::SourceReason(source.status)},{"statusCode",std::uint32_t(source.status)},{"nextSequence",Detail::U(source.nextSequence)},{"lastStepOutcomes",{{"solidBlockedParcels",source.blocked},{"missedParcels",source.missed},{"expiredParcels",source.expired},{"solidQueryCount",nullptr}}},{"solidQueryCountAvailable",false},{"lastStep",nullptr},{"stepMatchesPublishedWater",false},{"outcomeCountsMatchPublishedStep",false},{"parcels",Json::array()},{"previousParcels",Json::array()},{"impacts",Json::array()}};
				if(source.state)
				{
					const auto& state=*source.state;if(!state.recipe||!state.recipe->authoredRevision||state.recipe->outlet.reason!=WaterSourceOutletReason::Ready||!state.recipe->outlet.transformRevision||!Detail::Valid(state.recipe->outlet.position)||!Detail::Finite3(state.recipe->outlet.direction)||!std::isfinite(state.recipe->flowCubicMetresPerSecond)||!std::isfinite(state.recipe->speedMetresPerSecond)||state.recipe->source!=source.source||!Detail::ValidSegment(state.lastStep,source.source,*water)||state.lastStep.frame!=source.frame||!std::isfinite(state.endProviderSeconds)||state.endProviderSeconds<0)return fail(Reason::SourceMismatch);
					if(state.parcels.size()+state.previousParcels.size()+source.impacts.size()>kMaximumSourceDetails-sourceDetails)return fail(Reason::Capacity);sourceDetails+=state.parcels.size()+state.previousParcels.size()+source.impacts.size();
					row["recipeAtRetainedState"]={{"authoredRevision",Detail::U(state.recipe->authoredRevision)},{"enabled",state.recipe->enabled},{"flowCubicMetresPerSecond",state.recipe->flowCubicMetresPerSecond},{"speedMetresPerSecond",state.recipe->speedMetresPerSecond},{"outletTransformRevision",Detail::U(state.recipe->outlet.transformRevision)},{"outlet",Detail::Position(state.recipe->outlet.position)},{"direction",Detail::Vec(state.recipe->outlet.direction)}};row["lastStep"]=Detail::Segment(state.lastStep);row["endProviderSeconds"]=state.endProviderSeconds;row["stepMatchesPublishedWater"]=source.status==WaterSourceRuntimeReason::None&&state.lastStep.waterTick==water->time.tick;row["outcomeCountsMatchPublishedStep"]=row["stepMatchesPublishedWater"];
					const auto copyParcels=[&](const auto& parcels,Json& destination){for(const auto& parcel:parcels){if(!parcel.emission||!Detail::EmissionValid(*parcel.emission,source.source)||!Detail::Valid(parcel.head)||!Detail::Valid(parcel.tail)||!std::isfinite(parcel.headAgeSeconds)||parcel.headAgeSeconds<0)return false;destination.push_back({{"emission",Detail::Emission(*parcel.emission)},{"headAgeSeconds",parcel.headAgeSeconds},{"head",Detail::Position(parcel.head)},{"tail",Detail::Position(parcel.tail)}});}return true;};
					if(!copyParcels(state.parcels,row["parcels"])||!copyParcels(state.previousParcels,row["previousParcels"]))return fail(Reason::InvalidNumeric);
				}
				else if(source.status==WaterSourceRuntimeReason::None||!source.impacts.empty())return fail(Reason::SourceMismatch);
				for(const auto& impact:source.impacts)
				{
					if(!impact.emission||!Detail::EmissionValid(*impact.emission,source.source)||!Detail::ValidSegment(impact.key,source.source,*water)||impact.key.frame!=source.frame||impact.key.segmentSequence!=impact.emission->sequence||impact.key.waterTick!=water->time.tick||impact.publicationRevision!=water->publicationRevision||!Detail::Time(impact.surface.time,water->time)||!Detail::Valid(impact.surface.surfacePosition)||!Detail::Finite3(impact.surface.normal)||!Detail::Finite3(impact.surface.meanCurrentMetresPerSecond)||!Detail::Finite3(impact.surface.surfaceVelocityMetresPerSecond)||!Detail::Finite3(impact.relativeVelocityMetresPerSecond)||!std::isfinite(impact.intervalFraction)||impact.intervalFraction<0||impact.intervalFraction>1)return fail(Reason::SourceMismatch);
					const auto body=std::find_if(water->bodies.begin(),water->bodies.end(),[&](const auto& b){return b->identity==impact.surface.identity&&b->componentGeneration==impact.bodyComponentGeneration;});
					const auto& impulse=impact.impulse;if(body==water->bodies.end()||impulse.body!=impact.surface.identity||impulse.sourceId!=source.source.objectId||impulse.sequence!=impact.emission->sequence||impulse.epoch!=water->time.epoch||water->time.tick==std::numeric_limits<std::uint64_t>::max()||impulse.targetTick!=water->time.tick+1||impulse.position!=impact.surface.surfacePosition||!std::isfinite(impulse.radiusMetres)||!std::isfinite(impulse.velocityImpulseMetresPerSecond))return fail(Reason::SourceMismatch);
					row["impacts"].push_back({{"segment",Detail::Segment(impact.key)},{"emission",Detail::Emission(*impact.emission)},{"sampledPublicationRevision",Detail::U(impact.publicationRevision)},{"body",Detail::Identity(impact.surface.identity)},{"bodyComponentGeneration",Detail::U(impact.bodyComponentGeneration)},{"sampledWaterTime",Detail::Time(impact.surface.time)},{"surfacePosition",Detail::Position(impact.surface.surfacePosition)},{"normal",Detail::Vec(impact.surface.normal)},{"surfaceVelocityMetresPerSecond",Detail::Vec(impact.surface.surfaceVelocityMetresPerSecond)},{"meanCurrentMetresPerSecond",Detail::Vec(impact.surface.meanCurrentMetresPerSecond)},{"relativeVelocityMetresPerSecond",Detail::Vec(impact.relativeVelocityMetresPerSecond)},{"intervalFraction",impact.intervalFraction},{"nextWaterImpulse",{{"epoch",Detail::U(impulse.epoch)},{"targetTick",Detail::U(impulse.targetTick)},{"sequence",Detail::U(impulse.sequence)},{"position",Detail::Position(impulse.position)},{"radiusMetres",impulse.radiusMetres},{"velocityMetresPerSecond",impulse.velocityImpulseMetresPerSecond}}}});
				}
				sourceRows.push_back(std::move(row));
			}
		}
		Json actorRow=nullptr;
		if(actors)
		{
			if(!Detail::Time(actors->time,water->time)||actors->surfaceRevision!=water->publicationRevision)return fail(Reason::ActorMismatch);
			if(actors->rows.size()>kMaximumActorRows||actors->postInputs.size()>kMaximumPostInputs)return fail(Reason::Capacity);
			actorRow={{"inputGeneration",Detail::U(actors->inputGeneration)},{"surfaceRevision",Detail::U(actors->surfaceRevision)},{"waterTime",Detail::Time(actors->time)},{"actualForceTerms",Detail::U(actors->actualForceTerms)},{"continuousContactsAcceptedReported",Detail::U(actors->continuousContactsAccepted)},{"trajectoryCertification","NotProvidedByTheseCpuReceipts"},{"admissions",Json::array()},{"completedProvider",nullptr},{"postInputs",Json::array()}};
			std::set<UUID> actorIds;
			for(const auto& row:actors->rows){if(std::uint32_t(row.reason)>std::uint32_t(WaterActorRowReason::Capacity)||row.identity.objectId==EMPTY_UUID||row.identity.sceneGeneration!=water->sceneGeneration||!actorIds.insert(row.identity.objectId).second)return fail(Reason::ActorMismatch);Json item={{"identity",Detail::Actor(row.identity)},{"reason",Detail::ActorReason(row.reason)},{"reasonCode",std::uint32_t(row.reason)},{"forceIntent",row.forceIntent},{"contactIntent",row.contactIntent},{"providerCaptureReason",Detail::ActorReason(row.providerCapture.reason)},{"providerCapture",nullptr}};
				if(row.providerCapture.reason==WaterActorRowReason::Ready){const auto& p=row.providerCapture;if(p.identity!=row.identity||!p.membership.IsValid()||p.descriptor.frame!=p.membership.frame||p.descriptor.world!=p.membership.world||!Detail::Valid(p.descriptor.canonicalOrigin))return fail(Reason::ActorMismatch);item["providerCapture"]={{"frame",Detail::Frame(p.membership.frame)},{"world",Detail::World(p.membership.world)},{"residencyGeneration",Detail::U(p.membership.residencyGeneration)},{"canonicalOrigin",Detail::Position(p.descriptor.canonicalOrigin)},{"body",Detail::Body(p.body.handle)},{"authoringOwnerPresent",bool(p.authoringOwner)},{"authoringSnapshotGeneration",Detail::U(p.authoringSnapshotGeneration)},{"authoringSceneGeneration",Detail::U(p.authoringSceneGeneration)},{"providerIssuedTick",Detail::U(p.providerIssuedTick)},{"providerCompletedTick",Detail::U(p.providerCompletedTick)}};}
				actorRow["admissions"].push_back(std::move(item));}
			if(actors->completedProvider)
			{
				const auto& completed=*actors->completedProvider;
				if(!actors->inputGeneration||completed.inputGeneration!=actors->inputGeneration||completed.publication.current!=water||completed.guard.sceneGeneration!=water->sceneGeneration||completed.guard.waterEpoch!=water->time.epoch||completed.status!=WaterPhysicsRuntimeStatus::Completed||completed.decision!=WaterPhysicsDecision::Accepted||!completed.schedule||completed.schedule->guard!=completed.guard||completed.actualWaterForceTerms!=actors->actualForceTerms||completed.actualProviderSteps!=completed.completed.size()||completed.completedLogicalTicks!=completed.schedule->slots.size())return fail(Reason::ActorMismatch);
				if(completed.completed.size()>kMaximumCompletions||completed.actualWaterForceTerms>kMaximumForceTerms)return fail(Reason::Capacity);if(!completed.schedule->base||completed.schedule->base->sceneGeneration!=water->sceneGeneration||!Detail::Valid(completed.schedule->base->time)||completed.schedule->base->time.epoch!=water->time.epoch||completed.schedule->base->time.tick>water->time.tick||completed.schedule->base->bodies!=water->bodies||completed.schedule->base->authoredValueMutationRevision!=water->authoredValueMutationRevision)return fail(Reason::ActorMismatch);if(completed.schedule->slots.empty()){if(completed.schedule->base!=water)return fail(Reason::ActorMismatch);}else if(!Detail::Time(completed.schedule->slots.back().time,water->time)||!std::isfinite(completed.schedule->waterDeltaSeconds)||completed.schedule->waterDeltaSeconds<=0)return fail(Reason::ActorMismatch);
				Json steps=Json::array();std::size_t index=0,participants=0,terms=0;
				for(const auto& slot:completed.schedule->slots)for(const auto& expected:slot.consumers){if(index>=completed.completed.size()||!completed.completed[index])return fail(Reason::ActorMismatch);const auto& step=*completed.completed[index++];if(!Detail::Time(expected.waterTime,slot.time)||!Detail::Same(step.token,expected)||step.participants.size()!=step.pre.size()||step.participants.size()!=step.post.size()||!Detail::Valid(step.token.canonicalOrigin)||!Detail::Valid(step.token.waterTime)||step.token.waterTime.epoch!=water->time.epoch||step.token.waterTime.tick>water->time.tick||!step.token.frame.IsValid()||!step.token.request.world.IsValid()||!step.token.request.tick||!std::isfinite(step.token.request.deltaTime)||step.token.request.deltaTime<=0)return fail(Reason::ActorMismatch);
					if(step.participants.size()>kMaximumParticipantRows-participants||step.forces.size()>kMaximumForceTerms-terms)return fail(Reason::Capacity);participants+=step.participants.size();terms+=step.forces.size();Json states=Json::array(),forces=Json::array();double magnitude=0;glm::dvec3 summed(0);
					for(std::size_t p=0;p<step.participants.size();++p){const auto& actor=step.participants[p];if(!actor.body.IsValid()||actor.body.worldId!=step.token.request.world.worldId||actor.body.worldGeneration!=step.token.request.world.worldGeneration||!Detail::ValidState(step.pre[p],actor)||!Detail::ValidState(step.post[p],actor))return fail(Reason::ActorMismatch);const auto found=std::find_if(actors->rows.begin(),actors->rows.end(),[&](const auto& row){return row.reason==WaterActorRowReason::Ready&&row.identity.objectId==actor.objectId&&row.identity.objectGeneration==actor.objectGeneration&&row.identity.rigidComponentGeneration==actor.componentGeneration&&row.providerCapture.membership.frame==step.token.frame&&row.providerCapture.body.handle==actor.body;});if(found==actors->rows.end())return fail(Reason::ActorMismatch);states.push_back({{"actor",Detail::Actor(found->identity)},{"pre",Detail::State(step.pre[p])},{"post",Detail::State(step.post[p])}});}
					for(const auto& force:step.forces){if(force.participantIndex>=step.participants.size()||!Detail::Finite3(force.newtons)||!Detail::Finite3(force.localFramePoint))return fail(Reason::InvalidNumeric);const auto& participant=step.participants[force.participantIndex];const auto permission=std::find_if(actors->rows.begin(),actors->rows.end(),[&](const auto& row){return row.reason==WaterActorRowReason::Ready&&row.forceIntent&&row.identity.objectId==participant.objectId&&row.identity.requiresForces;});if(permission==actors->rows.end())return fail(Reason::ActorMismatch);const glm::dvec3 n(force.newtons.x,force.newtons.y,force.newtons.z);summed+=n;magnitude+=std::hypot(n.x,n.y,n.z);forces.push_back({{"participantIndex",force.participantIndex},{"newtons",Detail::Vec(force.newtons)},{"pointFrameLocalMetres",Detail::Vec(force.localFramePoint)},{"wake",force.wake}});}
					steps.push_back({{"token",Detail::Token(step.token)},{"participants",std::move(states)},{"forceTerms",std::move(forces)},{"summedNewtons",Detail::Vec(summed)},{"sumForceMagnitudesNewtons",magnitude}});}
				if(index!=completed.completed.size()||terms!=completed.actualWaterForceTerms)return fail(Reason::ActorMismatch);
				actorRow["completedProvider"]={{"guard",Detail::Guard(completed.guard)},{"actualProviderSteps",Detail::U(completed.actualProviderSteps)},{"completedLogicalTicks",Detail::U(completed.completedLogicalTicks)},{"steps",std::move(steps)}};
			}
			else if(actors->actualForceTerms!=0||!actors->postInputs.empty())return fail(Reason::ActorMismatch);
			std::size_t postSegments=0;for(const auto& post:actors->postInputs){if(!post.water||post.water->sceneGeneration!=water->sceneGeneration||post.water->time.epoch!=water->time.epoch||!Detail::Time(post.water->time,post.token.waterTime)||post.water->time.tick>water->time.tick)return fail(Reason::ActorMismatch);if(!actors->completedProvider||post.actor.frame!=post.token.frame||post.actor.sceneGeneration!=water->sceneGeneration||post.candidateSampleSegments.size()>kMaximumForceTerms-postSegments)return fail(Reason::ActorMismatch);postSegments+=post.candidateSampleSegments.size();const auto foundStep=std::find_if(actors->completedProvider->completed.begin(),actors->completedProvider->completed.end(),[&](const auto& step){return step&&Detail::Same(step->token,post.token);});if(foundStep==actors->completedProvider->completed.end())return fail(Reason::ActorMismatch);const auto foundActor=std::find_if((*foundStep)->participants.begin(),(*foundStep)->participants.end(),[&](const auto& actor){return actor.body==post.actor.participant.body&&actor.objectId==post.actor.participant.objectId&&actor.objectGeneration==post.actor.participant.objectGeneration&&actor.componentGeneration==post.actor.participant.componentGeneration;});if(foundActor==(*foundStep)->participants.end())return fail(Reason::ActorMismatch);const auto matchingAdmission=std::find_if(actors->rows.begin(),actors->rows.end(),[&](const auto& row){return row.reason==WaterActorRowReason::Ready&&row.contactIntent&&row.identity.objectId==post.actor.participant.objectId&&row.identity.interactionGeneration==post.actor.interactionGeneration;});if(matchingAdmission==actors->rows.end())return fail(Reason::ActorMismatch);Json segments=Json::array();for(const auto& pair:post.candidateSampleSegments){if(!Detail::Valid(pair[0])||!Detail::Valid(pair[1]))return fail(Reason::InvalidNumeric);segments.push_back({{"from",Detail::Position(pair[0])},{"to",Detail::Position(pair[1])}});}actorRow["postInputs"].push_back({{"reasonCode",std::uint32_t(post.reason)},{"trajectoryCertified",false},{"objectId",Detail::Id(post.actor.participant.objectId)},{"interactionGeneration",Detail::U(post.actor.interactionGeneration)},{"sampledSurfaceRevision",Detail::U(post.water->publicationRevision)},{"token",Detail::Token(post.token)},{"candidateSampleSegments",std::move(segments)}});}
		}
		if(actors){const auto contactReason=Detail::AppendContactReceipts(actorRow,*actors,water);if(contactReason!=Reason::Ready)return fail(contactReason);}
		out.row={{"receiptSchema","water-runtime-cpu-owners-v1"},{"proofScope","AcceptedProtectedCpuPublication"},{"observerEngineFrameId",Detail::U(observerEngineFrameId)},{"sceneGeneration",Detail::U(water->sceneGeneration)},{"publicationRevision",Detail::U(water->publicationRevision)},{"authoredValueMutationRevision",Detail::U(water->authoredValueMutationRevision)},{"waterTime",Detail::Time(water->time)},{"bodies",std::move(bodies)},{"disturbances",std::move(disturbances)},{"sourceOwnerPresent",bool(publication.sources)},{"sources",std::move(sourceRows)},{"actors",std::move(actorRow)},{"nativeRenderReceipt",nullptr},{"gpuSubmission",nullptr},{"gpuCompletion",nullptr}};out.reason=Reason::Ready;return out;
	}
	inline void ObserveAcceptedCpu(const WaterPublication& coherentAccepted,
		const std::shared_ptr<const WaterActorPublication>& coherentActors,std::uint64_t observerEngineFrameId) noexcept
	{
		// Inactive runs perform no owner traversal, JSON construction or IO. Parent
		// copies the coherent tuple under one publication lock, then calls after
		// unlock so Testing stderr cannot extend the protected swap lock hold.
		if(!WaterNativeTrace::Enabled()||!WaterNativeTrace::OutputRoot())return;
		WaterNativeTrace::Observe("water-runtime-cpu-owners",[&]{const auto built=BuildAcceptedCpu(coherentAccepted,coherentActors,observerEngineFrameId);if(built.Succeeded())return built.row;return Json{{"receiptSchema","water-runtime-cpu-owners-v1"},{"proofScope","Unavailable"},{"observerEngineFrameId",Detail::U(observerEngineFrameId)},{"reasonCode",std::uint32_t(built.reason)},{"nativeRenderReceipt",nullptr},{"gpuSubmission",nullptr},{"gpuCompletion",nullptr}};});
		const auto& effects=coherentAccepted.effects;
		if(!effects||!MatchesWaveEffectsPublication(*effects,coherentAccepted))return;
		for(const auto& row:effects->bodies)
		{
			const auto& sources=row.interactionSources;
			if(!sources||!sources->source||sources->target!=coherentAccepted.current||sources->domain!=row.domain||!row.body
				||!row.foam||row.foam->publication!=sources->target||!row.foam->current||!row.domain||!row.domain->mask)continue;
			WaterNativeTrace::Observe("water-interaction-foam-adopted",[&]{
				// This receipt covers the protected CPU field and exact ingress.
				// It carries no claim that a GPU vertex or pixel sampled the field.
				const auto& field=*row.foam->current;
				const auto& wet=row.domain->mask->wet;
				double wetDensity=0,dryDensity=0;
				for(std::size_t index=0;index<field.interaction.size()&&index<wet.size();++index)
					(wet[index]?wetDensity:dryDensity)+=field.interaction[index];
				return Json{{"body",Detail::Identity(row.body->identity)},{"sourceWaterTime",Detail::Time(sources->source->time)},
					{"targetWaterTime",Detail::Time(sources->target->time)},{"publicationRevision",Detail::U(sources->target->publicationRevision)},
					{"providerInputGeneration",Detail::U(sources->contacts?sources->contacts->inputGeneration:0)},
					{"deposits",sources->deposits.size()},{"wetDensity",wetDensity},{"dryDensity",dryDensity}};
			});
		}
	}
}
#else
namespace TerraEngine::TestSupport::WaterRuntimeReceipts
{
	// Normal builds instantiate no Water/JSON observer dependency or runtime work.
	template<class... Values> inline void ObserveAcceptedCpu(const Values&...) noexcept {}
}
#endif
