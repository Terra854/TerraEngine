#include "WaterContactRenderPreparation.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterPiecewiseContact.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <limits>
#include <iterator>
#include <utility>
#include <set>
#include <tuple>
namespace TerraEngine::Renderer::Vulkan
{
	using namespace TerraEngine::Water;
	namespace
	{
		bool Finite(glm::dvec3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
		bool SameTime(WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
		bool Time(WaterTime t){return t.epoch&&std::isfinite(t.seconds)&&t.seconds>=0;}
		bool Settings(const WaterContactVisualSettings& s){return s.maximumEvents&&s.maximumEvents<=2048&&std::isfinite(s.wakeLifetimeSeconds)&&s.wakeLifetimeSeconds>0&&s.wakeLifetimeSeconds<=2&&std::isfinite(s.splashLifetimeSeconds)&&s.splashLifetimeSeconds>0&&s.splashLifetimeSeconds<=2&&std::isfinite(s.maximumRadiusMetres)&&s.maximumRadiusMetres>=.001&&s.maximumRadiusMetres<=.25&&std::isfinite(s.maximumLengthMetres)&&s.maximumLengthMetres>0&&s.maximumLengthMetres<=1&&std::isfinite(s.maximumRiseMetres)&&s.maximumRiseMetres>=0&&s.maximumRiseMetres<=1;}
		double Lifetime(const WaterInteractionMark& m,const WaterContactVisualSettings& s){return m.kind==InteractionMarkKind::Wake?s.wakeLifetimeSeconds:s.splashLifetimeSeconds;}
		std::shared_ptr<const WaterPreparedBody> FindBody(const WaterSurfaceState& water,const WaterInteractionMark& mark){for(const auto& b:water.bodies)if(b&&b->enabled&&b->identity.sceneGeneration==water.sceneGeneration&&mark.body.sceneGeneration==water.sceneGeneration&&b->identity==mark.body&&b->componentGeneration==mark.componentGeneration&&b->transformRevision==mark.transformRevision)return b;return {};}
		// Closed XZ capsule stays wet only when its endpoints are wet and its
		// expanded centerline cannot touch any original outer/cutout edge.
		double SegmentDistance(glm::dvec2 a,glm::dvec2 b,glm::dvec2 c,glm::dvec2 d)
		{
			const auto cross=[](glm::dvec2 p,glm::dvec2 q){return p.x*q.y-p.y*q.x;};const auto ab=b-a,cd=d-c;const double denominator=cross(ab,cd);
			if(denominator!=0){const double t=cross(c-a,cd)/denominator,u=cross(c-a,ab)/denominator;if(t>=0&&t<=1&&u>=0&&u<=1)return 0;}
			const auto distance=[](glm::dvec2 p,glm::dvec2 x,glm::dvec2 y){const auto line=y-x;const double q=glm::dot(line,line);return glm::length(p-(x+line*(q>0?std::clamp(glm::dot(p-x,line)/q,0.0,1.0):0.0)));};return std::min({distance(a,c,d),distance(b,c,d),distance(c,a,b),distance(d,a,b)});
		}
		bool WetWake(const WaterPreparedBody& body,const Scene::WorldPosition& reference,const WaterEffectSegmentGpu& gpu)
		{
			// The same retained finite footprint governs Pool, calm Lake and
			// River receiving geometry. No Ocean rectangle or Pool substitute.
			const auto boundary=body.outdoor?body.outdoor->boundary:body.boundary;
			if(!boundary||(body.outdoor&&!IsCalmFiniteWaterContactBody(body)))return false;std::array<glm::dvec2,2> local;
			for(unsigned i=0;i<2;++i){const auto& p=i?gpu.headKind:gpu.tailRadius;const auto world=Scene::ApplyWorldDelta(reference,{{},{p[0],p[1],p[2]}});if(!world.Succeeded())return false;const auto wet=ClassifyWaterFootprint(*boundary,world.position);const auto at=Scene::LocalizeWorldPosition(world.position,boundary->waterlineOrigin,8192);if(!wet.Succeeded()||!wet.wet||!at.Succeeded())return false;local[i]={at.offsetMetres.x,at.offsetMetres.z};}
			const double magnitude=std::max({std::abs(double(gpu.tailRadius[0])),std::abs(double(gpu.tailRadius[2])),std::abs(double(gpu.headKind[0])),std::abs(double(gpu.headKind[2])),1.0});const double radius=gpu.tailRadius[3]+.0001+8*std::numeric_limits<float>::epsilon()*magnitude;
			const auto ring=[&](const WaterRing& r){for(std::size_t i=0;i<r.vertices.size();++i)if(SegmentDistance(local[0],local[1],r.vertices[i],r.vertices[(i+1)%r.vertices.size()])<=radius)return false;return true;};if(!ring(boundary->outer))return false;for(const auto& r:boundary->cutouts)if(!ring(r))return false;return true;
		}
		bool ConstantCalmRiverField(const WaterPreparedBody& body)
		{
			if(!body.outdoor||body.outdoor->preset!=WaterPreset::River||!body.outdoor->river||!IsCalmFiniteWaterContactBody(body))return false;
			const auto& river=*body.outdoor->river;if(river.vertices.empty()||river.triangles.empty())return false;
			const auto& first=river.vertices.front();const auto normal=river.triangles.front().normal;
			for(const auto& vertex:river.vertices)if(vertex.downstreamTangent!=first.downstreamTangent||vertex.speedMetresPerSecond!=first.speedMetresPerSecond)return false;
			for(const auto& triangle:river.triangles)if(triangle.normal!=normal)return false;
			return true;
		}
		Scene::WorldPosition AdvectCalmRiverWake(const WaterSurfaceState& water,const WaterContactVisualEvent& event,double age,double radius,bool constantField)
		{
			const auto& body=*event.body;const auto stationary=event.mark.position;
			// A bent/depth-varying field keeps its original emission anchor and
			// conservative wet capsule clipping; no guessed Euler trajectory.
			if(!constantField)return stationary;
			const auto source=SampleWaterSurfaceBody(water,body.identity,stationary);
			if(!source.Succeeded()||!source.sample||source.sample->surfacePosition!=stationary)return stationary;
			const auto velocity=source.sample->meanCurrentMetresPerSecond;
			if(!Finite(velocity)||!Finite(source.sample->surfaceVelocityMetresPerSecond)||source.sample->surfaceVelocityMetresPerSecond!=glm::dvec3(0))return stationary;
			if(velocity==glm::dvec3(0)||age==0)return stationary;
			const auto moved=Scene::ApplyWorldDelta(stationary,{{},velocity*age});if(!moved.Succeeded())return stationary;
			const auto receiving=SampleWaterSurfaceBody(water,body.identity,moved.position);
			if(!receiving.Succeeded()||!receiving.sample)return stationary;
			const double guard=64*std::numeric_limits<double>::epsilon()*std::max(1.0,glm::length(velocity));
			if(glm::length(receiving.sample->meanCurrentMetresPerSecond-velocity)>guard)return stationary;
			// Certify the anchor's swept capsule against the real finite bank/cutouts.
			// The final optical trail is independently clipped below, including
			// conservative float upload rounding. No dry shortcut or
			// river-wide outer rectangle is accepted as receiving surface proof.
			const auto boundary=body.outdoor->boundary;if(!boundary)return stationary;
			const auto from=Scene::LocalizeWorldPosition(stationary,boundary->waterlineOrigin,8192),to=Scene::LocalizeWorldPosition(receiving.sample->surfacePosition,boundary->waterlineOrigin,8192);
			if(!from.Succeeded()||!to.Succeeded())return stationary;
			WaterEffectSegmentGpu swept{};swept.tailRadius={float(from.offsetMetres.x),float(from.offsetMetres.y),float(from.offsetMetres.z),float(radius)};
			swept.headKind={float(to.offsetMetres.x),float(to.offsetMetres.y),float(to.offsetMetres.z),0};
			if(!WetWake(body,boundary->waterlineOrigin,swept))return stationary;
			return receiving.sample->surfacePosition;
		}

	}
	bool WaterContactVisualKey::operator<(const WaterContactVisualKey& b) const
	{return std::tie(source.objectId,source.scene,source.objectGeneration,source.componentGeneration,body.objectId,body.sceneGeneration,body.objectGeneration,body.authoredRevision,world,frame,epoch,providerTick,sequence)<std::tie(b.source.objectId,b.source.scene,b.source.objectGeneration,b.source.componentGeneration,b.body.objectId,b.body.sceneGeneration,b.body.objectGeneration,b.body.authoredRevision,b.world,b.frame,b.epoch,b.providerTick,b.sequence);}
	WaterContactVisualResult PrepareWaterContactVisualState(std::shared_ptr<const WaterSurfaceState> water,
		std::shared_ptr<const WaterActorPublication> actors,std::shared_ptr<const WaterContactVisualState> prior,const WaterContactVisualSettings& settings)
	{
		WaterContactVisualResult out;out.lastValid=prior;if(!water||!water->sceneGeneration||!water->publicationRevision||!Time(water->time)||!Settings(settings))return out;if(!settings.enabled){out.reason=WaterContactVisualReason::Empty;return out;}
		// Dry/no-actor views do not allocate an empty retained effect owner.
		const bool retainedDemand=prior&&prior->water&&!prior->events.empty()&&prior->water->sceneGeneration==water->sceneGeneration&&prior->water->time.epoch==water->time.epoch;
		const bool incomingDemand=actors&&actors->contacts&&!actors->contactsUnavailable&&!actors->contacts->rows.empty();
		if(!retainedDemand&&!incomingDemand){out.reason=WaterContactVisualReason::Empty;return out;}
		auto state=std::make_shared<WaterContactVisualState>();state->water=water;std::set<WaterContactVisualKey> seen;
		if(prior&&prior->events.size()>settings.maximumEvents){out.reason=WaterContactVisualReason::Capacity;return out;}
		if(prior&&prior->water&&prior->water->sceneGeneration==water->sceneGeneration&&prior->water->time.epoch==water->time.epoch){if(prior->water->time.tick>water->time.tick||prior->water->time.seconds>water->time.seconds){out.reason=WaterContactVisualReason::Stale;return out;}for(const auto& event:prior->events){if(!event||!FindBody(*water,event->mark)||FindBody(*water,event->mark)!=event->body)continue;const double age=water->time.seconds-event->mark.time.seconds;if(age>=0&&age<Lifetime(event->mark,settings)){state->events.push_back(event);seen.insert(event->key);}}}
		if(actors&&actors->contacts&&!actors->contactsUnavailable)
		{
			const auto contacts=actors->contacts;if(contacts->surface!=water||!SameTime(actors->time,water->time)||actors->surfaceRevision!=water->publicationRevision||!actors->contactInputGeneration||actors->contactInputGeneration!=contacts->inputGeneration||!contacts->schedule||contacts->schedule->guard!=contacts->guard||contacts->guard.sceneGeneration!=water->sceneGeneration||contacts->guard.waterEpoch!=water->time.epoch){out.reason=WaterContactVisualReason::Stale;return out;}
			if(contacts->rows.size()>256||contacts->completed.size()>256){out.reason=WaterContactVisualReason::Capacity;return out;}std::size_t total=0;
			for(const auto& row:contacts->rows)
			{
				if(row.status!=WaterNativeContactStatus::Observed)continue;
				if(row.observedMarks.size()>2048||total>2048-row.observedMarks.size()||row.observedContexts.size()>row.observedMarks.size()){out.reason=WaterContactVisualReason::Capacity;return out;}
				total+=row.observedMarks.size();
				for(const auto& mark:row.observedMarks)
				{
					const auto body=FindBody(*water,mark);const auto normalized=Scene::NormalizeWorldPosition(mark.position);if(!body||mark.source.objectId==EMPTY_UUID||mark.source.scene!=water->sceneGeneration||!mark.source.objectGeneration||!mark.source.componentGeneration||!row.recipe.rigidComponentGeneration||!row.recipe.frame.IsValid()||mark.source!=row.recipe.source||!mark.sequence||!mark.providerTick||!Time(mark.time)||mark.time.epoch!=water->time.epoch||mark.time.tick>water->time.tick||mark.time.seconds>water->time.seconds||!normalized.Succeeded()||normalized.position!=mark.position||!std::isfinite(mark.radiusMetres)||mark.radiusMetres<=0||mark.radiusMetres>100||!std::isfinite(mark.intensity)||mark.intensity<=0||mark.intensity>1||(mark.kind!=InteractionMarkKind::Wake&&mark.kind!=InteractionMarkKind::Splash)){out.reason=WaterContactVisualReason::Stale;return out;}
					// Ripple velocity can differ at each point of one actor at the same tick.
					// Use the point that emitted this mark, even after catch-up advances its state.
					const auto context=FindWaterNativeContactMarkContext(row,mark);
					if(!context){++state->unverifiedMarks;continue;}
					glm::dvec3 wakeVelocity{0};
					if(mark.kind==InteractionMarkKind::Wake){
						if(context->contact.observations.empty()){++state->unverifiedMarks;continue;}
						const auto& observation=context->contact.observations.back();
						if(!observation.wet||observation.surface.identity!=mark.body){++state->unverifiedMarks;continue;}
						wakeVelocity=observation.relativeToFluid;
					}
					// Each retained mark uses its own completed provider slot, never the
					// row's newest trajectory. Catch-up and reseeding can retain older
					// genuine marks while the latest solver authority has already moved.
					std::shared_ptr<const WaterPhysicsStepCompletion> completion;std::size_t proofMatches=0;
					for(const auto& c:contacts->completed)if(c&&c->token.frame==context->step.frame&&c->token.request.world==context->step.world
						&&c->token.request.tick==mark.providerTick&&SameTime(c->token.waterTime,mark.time)){
						const auto matches=[&](const auto& proof){return proof.completed&&proof.nativeAuthoritySerial
							&&proof.participant.objectId==mark.source.objectId&&proof.participant.objectGeneration==mark.source.objectGeneration
							&&proof.participant.componentGeneration==row.recipe.rigidComponentGeneration&&proof.frame==c->token.frame
							&&proof.request.world==c->token.request.world&&proof.request.tick==c->token.request.tick&&proof.request.deltaTime==c->token.request.deltaTime;};
						for(const auto& proof:c->kinematic)if(matches(proof)&&proof.targetAccepted&&proof.commandId
							&&proof.status==Physics::Backend::PhysicsKinematicTrajectoryStatus::Completed){completion=c;++proofMatches;}
						for(const auto& proof:c->dynamic)if(matches(proof)&&proof.status==Physics::Backend::PhysicsDynamicTrajectoryStatus::Completed
							&&std::isfinite(proof.sweepEndFraction)&&proof.sweepEndFraction>=0&&proof.sweepEndFraction<=1
							&&proof.sweepStart.rotation==proof.sweepEnd.rotation){completion=c;++proofMatches;}
					}
					if(proofMatches!=1)completion.reset();
					if(!completion){++state->unverifiedMarks;continue;}
					WaterContactVisualKey key{mark.source,mark.body,context->step.world,context->step.frame,mark.time.epoch,mark.providerTick,mark.sequence};if(seen.contains(key))continue;if(water->time.seconds-mark.time.seconds>=Lifetime(mark,settings))continue;
					const auto sample=SampleWaterSurfaceBody(*context->water,mark.body,mark.position);if(FindBody(*context->water,mark)!=body||!sample.Succeeded()||!sample.sample||sample.sample->surfacePosition!=mark.position||(!Finite(sample.sample->normal)||std::abs(glm::dot(sample.sample->normal,sample.sample->normal)-1)>1e-10)){out.reason=WaterContactVisualReason::Stale;return out;}
					auto event=std::make_shared<WaterContactVisualEvent>();event->key=key;event->actorOwner=actors;event->contactOwner=context;event->completionOwner=completion;event->body=body;event->mark=mark;event->normal=sample.sample->normal;event->providerDeltaSeconds=completion->token.request.deltaTime;
					if(!std::isfinite(event->providerDeltaSeconds)||event->providerDeltaSeconds<=0||event->providerDeltaSeconds>.25){out.reason=WaterContactVisualReason::Invalid;return out;}
					if(mark.kind==InteractionMarkKind::Wake){event->kind=WaterContactVisualKind::Wake;event->relativeFluidVelocity=wakeVelocity;}
					else{std::size_t matches=0;bool ambiguous=false;
						for(const auto& crossing:context->contact.events)if(crossing.observation.wet&&crossing.observation.surface.identity==mark.body&&crossing.observation.surface.surfacePosition==mark.position){
							const auto kind=crossing.transition==ContactDraft::Transition::Entry?WaterContactVisualKind::SplashEntry:WaterContactVisualKind::SplashExit;
							const double speed=glm::dot(crossing.observation.relativeToSurface,event->normal);if(matches&&(kind!=event->kind||speed!=event->normalSpeed))ambiguous=true;
							++matches;event->kind=kind;event->normalSpeed=speed;}
						event->crossingKindVerified=matches&&!ambiguous&&(event->kind==WaterContactVisualKind::SplashEntry?event->normalSpeed<-.05:event->normalSpeed>.05);
						if(!event->crossingKindVerified){event->kind=WaterContactVisualKind::SplashUnclassified;event->normalSpeed=0;++state->unverifiedMarks;}}

					if(!Finite(event->relativeFluidVelocity)||!std::isfinite(event->normalSpeed)||std::abs(event->normalSpeed)>100){out.reason=WaterContactVisualReason::Invalid;return out;}if(state->events.size()>=settings.maximumEvents){out.reason=WaterContactVisualReason::Capacity;return out;}state->events.push_back(event);seen.insert(key);
				}
			}
		}
		out.state=state;out.reason=state->events.empty()?WaterContactVisualReason::Empty:WaterContactVisualReason::Ready;return out;
	}
	WaterContactEffectResult PrepareWaterContactEffectUpload(const WaterContactEffectRequest& request)
	{
		WaterContactEffectResult out;if(request.historyReuseRequested){out.reason=WaterContactVisualReason::HistoryUnavailable;return out;}if(!request.state||!request.state->water||!Settings(request.settings))return out;if(request.state->water!=request.expectedWater){out.reason=WaterContactVisualReason::Stale;return out;}const auto& water=*request.state->water;
		if(!request.settings.enabled||request.state->events.empty()){out.reason=WaterContactVisualReason::Empty;return out;}const auto canonical=Scene::NormalizeWorldPosition(request.reference);if(!canonical.Succeeded()||canonical.position!=request.reference||!request.token.frameId||!request.token.rendererGeneration||!request.token.backendGeneration||!request.token.viewId||!request.token.targetGeneration||request.token.publicationRevision!=water.publicationRevision||request.token.waterEpoch!=water.time.epoch||request.token.waterTick!=water.time.tick||!request.view.extentAndCount[0]||!request.view.extentAndCount[1])return out;
		for(float value:request.view.currentRasterViewProjection)if(!std::isfinite(value))return out;double matrix[4][4]{};for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col)matrix[row][col]=request.view.currentRasterViewProjection[col*4+row];
		for(unsigned col=0;col<4;++col){unsigned pivot=col;for(unsigned row=col+1;row<4;++row)if(std::abs(matrix[row][col])>std::abs(matrix[pivot][col]))pivot=row;if(std::abs(matrix[pivot][col])<1e-20)return out;for(unsigned c=0;c<4;++c)std::swap(matrix[pivot][c],matrix[col][c]);for(unsigned row=col+1;row<4;++row){const double scale=matrix[row][col]/matrix[col][col];for(unsigned c=col;c<4;++c)matrix[row][c]-=scale*matrix[col][c];}}
		for(const auto* vector:{&request.view.cameraLocal,&request.view.directionToLightIntensity,&request.view.lightRadiance,&request.view.ambientRadiance})for(float value:*vector)if(!std::isfinite(value))return out;
		for(float value:request.colorOpacity)if(!std::isfinite(value)||value<0)return out;if(request.colorOpacity[3]>1)return out;if(request.colorOpacity[3]==0){out.reason=WaterContactVisualReason::Empty;return out;}
		auto packet=std::make_shared<WaterContactEffectUpload>();packet->observations=request.state;packet->reference=request.reference;packet->token=request.token;packet->view=request.view;
		// Immutable body pointers are retained by the events. Certify each field
		// once in this worker upload, rather than rescan every River for every tail.
		std::vector<std::pair<const WaterPreparedBody*,bool>> constantFields;
		for(const auto& event:request.state->events){if(!event||FindBody(water,event->mark)!=event->body){out.reason=WaterContactVisualReason::Stale;return out;}const auto& mark=event->mark;const double lifetime=Lifetime(mark,request.settings),age=water.time.seconds-mark.time.seconds;if(age<0||age>=lifetime)continue;const double phase=age/lifetime,fade=std::exp(-4*phase)*(1-phase);const double radius=std::min(mark.radiusMetres*.15,request.settings.maximumRadiusMetres)*(1-.5*phase);if(radius<1e-5)continue;
			glm::dvec3 tailOffset=event->normal*(radius*.3),headOffset=tailOffset;
			if(event->kind==WaterContactVisualKind::Wake){auto direction=event->relativeFluidVelocity-event->normal*glm::dot(event->relativeFluidVelocity,event->normal);const double speed=glm::length(direction);if(speed>.05){direction/=speed;headOffset-=direction*std::min({request.settings.maximumLengthMetres,mark.radiusMetres*2,speed*event->providerDeltaSeconds});}}
			else{const double rise=std::min(request.settings.maximumRiseMetres,std::abs(event->normalSpeed)*event->providerDeltaSeconds+mark.radiusMetres*.2);tailOffset+=event->normal*(rise*std::sin(std::numbers::pi*phase));headOffset=tailOffset+event->normal*std::min(request.settings.maximumLengthMetres,mark.radiusMetres*.6);}
			// Only a proved constant calm River field moves the optical anchor.
			// Pool/Lake and unsupported varying-current fields remain static here.
			auto center=mark.position;
			if(event->kind==WaterContactVisualKind::Wake&&event->body->outdoor){
				auto field=std::find_if(constantFields.begin(),constantFields.end(),[&](const auto& row){return row.first==event->body.get();});
				if(field==constantFields.end()){constantFields.emplace_back(event->body.get(),ConstantCalmRiverField(*event->body));field=std::prev(constantFields.end());}
				center=AdvectCalmRiverWake(water,*event,age,radius,field->second);
			}
			const auto tail=Scene::ApplyWorldDelta(center,{{},tailOffset}),head=Scene::ApplyWorldDelta(center,{{},headOffset});if(!tail.Succeeded()||!head.Succeeded())return out;const auto a=Scene::LocalizeWorldPosition(tail.position,request.reference,8192),b=Scene::LocalizeWorldPosition(head.position,request.reference,8192);if(!a.Succeeded()||!b.Succeeded())return out;
			WaterEffectSegmentGpu gpu{};gpu.tailRadius={float(a.offsetMetres.x),float(a.offsetMetres.y),float(a.offsetMetres.z),float(radius)};gpu.headKind={float(b.offsetMetres.x),float(b.offsetMetres.y),float(b.offsetMetres.z),float(event->kind)};gpu.colorOpacity=request.colorOpacity;gpu.colorOpacity[3]*=float(mark.intensity*fade);gpu.sourceFlags={std::uint32_t(packet->rows.size()),std::uint32_t(mark.sequence),std::uint32_t(mark.sequence>>32),0};
			if(event->kind==WaterContactVisualKind::Wake&&!WetWake(*event->body,request.reference,gpu)){++packet->wetClippedWakes;continue;}packet->segments.push_back(gpu);packet->rows.push_back(event);
		}
		packet->view.extentAndCount[2]=std::uint32_t(packet->segments.size());packet->view.extentAndCount[3]=0;packet->view.recordingTokens={std::uint32_t(request.token.frameId),std::uint32_t(request.token.frameId>>32),0,0};out.upload=packet;out.reason=packet->segments.empty()?WaterContactVisualReason::Empty:WaterContactVisualReason::Ready;return out;
	}
	std::optional<WaterContactCapsuleGeometry> BuildWaterContactCapsule(const WaterEffectSegmentGpu& p)
	{
		for(const auto* value:{&p.tailRadius,&p.headKind})for(float x:*value)if(!std::isfinite(x))return {};if(p.tailRadius[3]<1e-5||p.tailRadius[3]>1)return {};WaterContactCapsuleGeometry result;
		const glm::dvec3 tail{p.tailRadius[0],p.tailRadius[1],p.tailRadius[2]},head{p.headKind[0],p.headKind[1],p.headKind[2]};auto axis=head-tail;const double length=glm::length(axis);axis=length>1e-6?axis/length:glm::dvec3(0,1,0);const auto tangent=glm::normalize(glm::cross(std::abs(axis.y)<.9?glm::dvec3(0,1,0):glm::dvec3(1,0,0),axis)),side=glm::cross(axis,tangent);
		for(unsigned i=0;i<34;++i){glm::dvec3 offset,normal;if(i==0){offset=-axis*double(p.tailRadius[3]);normal=-axis;}else if(i==33){offset=axis*(length+p.tailRadius[3]);normal=axis;}else{unsigned ring=(i-1)/8,slice=(i-1)%8;const double angle=slice*.7853981633974483,axial=ring==0?-.7071067811865476:(ring==3?.7071067811865476:0),scale=ring==0||ring==3?.7071067811865476:1;const auto radial=std::cos(angle)*tangent+std::sin(angle)*side;offset=axis*((ring>=2?length:0)+axial*p.tailRadius[3])+radial*(scale*p.tailRadius[3]);normal=radial*scale+axis*axial;}result.positions[i]=tail+offset;result.normals[i]=normal;}
		for(unsigned i=0;i<64;++i){if(i<8)result.triangles[i]={0,1+(i+1)%8,1+i};else if(i>=56){unsigned j=i-56;result.triangles[i]={33,25+j,25+(j+1)%8};}else{unsigned q=i-8,ring=q/16,j=(q%16)/2,a=1+ring*8+j,b=1+ring*8+(j+1)%8;result.triangles[i]=q%2==0?std::array<unsigned,3>{a,b,a+8}:std::array<unsigned,3>{b,b+8,a+8};}}return result;
	}
}
