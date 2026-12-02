#include "WaterBodyManagedImpulse.h"
#include <algorithm>
#include <cmath>
#include <cstring>
namespace TerraEngine::Water::ManagedBody
{
	namespace {
		NativeWaterBodyIdentity Identity(const WaterPreparedBody& body) noexcept {NativeWaterBodyIdentity out{};std::memcpy(&out.objectIdFirst,body.identity.objectId.data(),8);std::memcpy(&out.objectIdSecond,body.identity.objectId.data()+8,8);out.sceneGeneration=body.identity.sceneGeneration;out.objectGeneration=body.identity.objectGeneration;out.componentGeneration=body.componentGeneration;out.authoredRevision=body.identity.authoredRevision;out.transformRevision=body.transformRevision;return out;}
		bool Same(const NativeWaterBodyIdentity& a,const NativeWaterBodyIdentity& b) noexcept {return a.objectIdFirst==b.objectIdFirst&&a.objectIdSecond==b.objectIdSecond&&a.sceneGeneration==b.sceneGeneration&&a.objectGeneration==b.objectGeneration&&a.componentGeneration==b.componentGeneration&&a.authoredRevision==b.authoredRevision&&a.transformRevision==b.transformRevision;}
		NativeWaterPublicationStamp Stamp(const WaterSurfaceState& s) noexcept {return {s.sceneGeneration,s.publicationRevision,s.time.epoch,s.time.tick,s.time.seconds};}
	}
	ImpulseReason PrepareImpulse(const NativeWaterImpulseRequest& packet,const ImpulseContext& context,std::uint64_t id,UUID producer,std::uint64_t sequence,WaterRuntimeImpulseRequest& destination)
	{
		const auto shape=ValidateImpulseShape(packet);if(shape!=ImpulseReason::None)return shape;
		if(!context.runtimePhysicsAdmitted)return ImpulseReason::Unavailable;
		if(!id||producer==EMPTY_UUID||!sequence||!context.authoring||!context.publication.current)return ImpulseReason::Expected;
		const auto& author=*context.authoring;const auto& current=*context.publication.current;
		if(packet.playSessionGeneration!=author.playSessionGeneration||packet.authoringLease!=author.authoringLease)return ImpulseReason::StaleBody;
		if(packet.expected.sceneGeneration!=current.sceneGeneration||author.sceneGeneration!=current.sceneGeneration)return ImpulseReason::StaleScene;
		if(packet.expected.epoch!=current.time.epoch)return ImpulseReason::StaleEpoch;
		if(packet.expected.publicationRevision!=current.publicationRevision||packet.expected.tick!=current.time.tick||packet.expected.seconds!=current.time.seconds||context.currentAuthoredValueMutationRevision!=current.authoredValueMutationRevision)return ImpulseReason::StalePublication;
		const auto found=std::find_if(current.bodies.begin(),current.bodies.end(),[&](const auto& body){return body&&body->identity.objectId==author.objectId;});
		if(found==current.bodies.end()||!Same(packet.body,Identity(**found)))return ImpulseReason::StaleBody;const auto& body=**found;
		if(author.objectGeneration!=body.identity.objectGeneration||author.componentGeneration!=body.componentGeneration||author.transformRevision!=body.transformRevision)return ImpulseReason::StaleBody;
		if(!author.activeInHierarchy||!author.authored.active||!body.enabled||!author.authored.localDisturbancesEnabled)return ImpulseReason::Disabled;
		if(author.authored.preset!=WaterPreset::Pool||body.outdoor||!body.boundary)return ImpulseReason::UnsupportedPreset;
		// A known dry footprint must not trigger resource preparation.
		const Scene::WorldPosition position{{packet.position.cell.x,packet.position.cell.y,packet.position.cell.z},{packet.position.offsetX,packet.position.offsetY,packet.position.offsetZ}};
		const auto wet=SampleWaterSurface(current,position,WaterSampleDomain::Surface);if(!wet.Succeeded())return ImpulseReason::StalePublication;if(!wet.sample||wet.sample->identity!=body.identity)return ImpulseReason::Dry;
		const auto& resources=context.resources;
		if(!resources||!resources->grid||!resources->controls||resources->identity!=body.identity||resources->componentGeneration!=body.componentGeneration||resources->transformRevision!=body.transformRevision||resources->grid->boundary!=body.boundary||resources->grid->identity!=body.identity||resources->grid->settings!=resources->controls->settings||(resources->controls->applySurfaceDisplacement&&!resources->mesh)||(resources->mesh&&resources->mesh->grid!=resources->grid))return ImpulseReason::PendingResources;
		if(!resources->controls->simulationEnabled||resources->controls->applySurfaceDisplacement!=author.authored.localDisplacementEnabled||resources->controls->meshSettings.maximumTriangles!=author.authored.quality.localDisturbanceTriangleBudget)return ImpulseReason::StaleBody;
		if(std::abs(packet.velocityMetresPerSecond)>resources->controls->settings.maximumVelocityMetresPerSecond)return ImpulseReason::Excitation;
		WaterRuntimeImpulseRequest candidate;candidate.requestId=id;candidate.componentGeneration=body.componentGeneration;candidate.transformRevision=body.transformRevision;candidate.resources=resources;
		candidate.impulse={body.identity,producer,sequence,current.time.epoch,packet.targetTick,position,packet.radiusMetres,packet.velocityMetresPerSecond};destination=std::move(candidate);return ImpulseReason::None;
	}
	bool ObserveRuntimeCompletion(const WaterRuntimeImpulseRequest& request,const WaterRuntimeOwnerAdoption& adoption,const WaterPublication& committed,NativeWaterImpulseReceipt& destination) noexcept
	{
		if(!request.requestId||adoption.reason!=WaterRuntimeOwnerReason::None||!adoption.publication.current||adoption.publication.current!=committed.current)return false;
		const auto& state=*committed.current;if(!state.sceneGeneration||!state.publicationRevision||!state.time.epoch||!std::isfinite(state.time.seconds)||state.time.seconds<0||state.sceneGeneration!=request.impulse.body.sceneGeneration||state.time.epoch!=request.impulse.epoch||state.time.tick<request.impulse.targetTick)return false;
		const WaterRuntimeImpulseCompletion* match=nullptr;for(const auto& row:adoption.receipts)if(row.requestId==request.requestId){if(match)return false;match=&row;}
		if(!match||(match->status!=WaterRuntimeImpulseStatus::Applied&&match->status!=WaterRuntimeImpulseStatus::Dry)||match->time.epoch!=request.impulse.epoch||match->time.tick!=request.impulse.targetTick||!std::isfinite(match->time.seconds)||match->time.seconds<0||match->time.seconds>state.time.seconds||(match->time.tick==state.time.tick&&match->time.seconds!=state.time.seconds))return false;
		const auto body=std::find_if(state.bodies.begin(),state.bodies.end(),[&](const auto& value){return value&&value->identity==request.impulse.body&&value->componentGeneration==request.componentGeneration&&value->transformRevision==request.transformRevision;});if(body==state.bodies.end()||!(*body)->enabled)return false;
		NativeWaterImpulseReceipt out;out.requestId=request.requestId;out.status=match->status==WaterRuntimeImpulseStatus::Applied?NativeWaterImpulseStatus::Applied:NativeWaterImpulseStatus::Dry;out.body=Identity(**body);out.targetTick=request.impulse.targetTick;out.committedPublication=Stamp(state);
		// Keep exact applied step separate from the actual final batch publication.
		// Combining an earlier tick with the final revision would forge a stamp.
		if(match->status==WaterRuntimeImpulseStatus::Applied){out.appliedEpoch=match->time.epoch;out.appliedTick=match->time.tick;out.appliedSeconds=match->time.seconds;}destination=out;return true;
	}
}
