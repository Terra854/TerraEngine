#include "WaterNativeContactPublication.h"
#include "Components/WaterInteractionComponent.h"
#include <algorithm>
#include <cmath>
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/Water/WaterNativeTrace.h"
#include <cstdlib>
#endif
namespace TerraEngine::Water
{
	namespace {
		bool SameRecipe(const WaterNativeContactRecipe& a,const WaterNativeContactRecipe& b) {
			return a.source==b.source&&a.authoredRevision==b.authoredRevision&&a.rigidComponentGeneration==b.rigidComponentGeneration&&a.frame==b.frame&&a.points==b.points;
		}
		bool SameTime(WaterTime a,WaterTime b){return a.epoch==b.epoch&&a.tick==b.tick&&a.seconds==b.seconds;}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		bool ContactDiagnostics() noexcept {
			static const bool enabled=[] {const auto* value=std::getenv("TERRAENGINE_WATER_CONTACT_DIAGNOSTICS");return value&&std::string_view(value)=="1";}();
			return enabled;
		}
		nlohmann::json Points(const WaterNativeContactRecipe& recipe){auto values=nlohmann::json::array();for(const auto point:recipe.points)values.push_back({point.x,point.y,point.z});return values;}
		nlohmann::json Observation(const ContactDraft::Observation& observation){
			return {{"wet",observation.wet},{"signedBottomDistance",observation.signedBottomDistance},{"submergedFraction",observation.submergedFraction},
				{"surfaceY",observation.wet?nlohmann::json(observation.surface.surfacePosition.offsetMetres.y):nlohmann::json(nullptr)},
				{"normal",{observation.surface.normal.x,observation.surface.normal.y,observation.surface.normal.z}},
				{"relativeSurfaceVelocity",{observation.relativeToSurface.x,observation.relativeToSurface.y,observation.relativeToSurface.z}}};
		}
#endif
	}
	bool HasWaterNativeContactAuthority(const WaterNativeContactRow& row) noexcept {
		if(bool(row.trajectory)==bool(row.dynamicTrajectory))return false;
		const auto matches=[&](const auto& m){return m.completed&&m.nativeAuthoritySerial&&m.participant.objectId==row.recipe.source.objectId
			&&m.participant.objectGeneration==row.recipe.source.objectGeneration&&m.participant.componentGeneration==row.recipe.rigidComponentGeneration
			&&m.frame==row.recipe.frame&&m.request.tick&&m.request.world.IsValid();};
		if(row.trajectory)return matches(*row.trajectory)&&row.trajectory->targetAccepted&&row.trajectory->commandId
			&&row.trajectory->status==Physics::Backend::PhysicsKinematicTrajectoryStatus::Completed;
		return matches(*row.dynamicTrajectory)&&row.dynamicTrajectory->status==Physics::Backend::PhysicsDynamicTrajectoryStatus::Completed;
	}
	std::uint64_t WaterNativeContactProviderTick(const WaterNativeContactRow& row) noexcept {
		return HasWaterNativeContactAuthority(row)?(row.trajectory?row.trajectory->request.tick:row.dynamicTrajectory->request.tick):0;
	}
	bool MatchesWaterNativeContactCompletion(const WaterNativeContactRow& row,const WaterPhysicsStepCompletion& done) noexcept {
		if(!HasWaterNativeContactAuthority(row))return false;
		const auto pose=[](const auto& a,const auto& b){return a.position==b.position&&a.rotation==b.rotation;};
		const auto common=[&](const auto& a,const auto& b){return a.completed&&a.nativeAuthoritySerial==b.nativeAuthoritySerial
			&&a.participant.body==b.participant.body&&a.participant.objectId==b.participant.objectId
			&&a.participant.objectGeneration==b.participant.objectGeneration&&a.participant.componentGeneration==b.participant.componentGeneration
			&&a.frame==b.frame&&a.frame==done.token.frame&&a.request.world==b.request.world&&a.request.tick==b.request.tick
			&&a.request.tick==done.token.request.tick&&a.request.world==done.token.request.world&&a.request.deltaTime==b.request.deltaTime
			&&a.request.deltaTime==done.token.request.deltaTime&&a.request.collisionSteps==b.request.collisionSteps&&pose(a.pre.pose,b.pre.pose)&&pose(a.post.pose,b.post.pose);};
		if(row.trajectory)return std::any_of(done.kinematic.begin(),done.kinematic.end(),[&](const auto& m){return common(m,*row.trajectory)
			&&m.targetAccepted&&m.commandId==row.trajectory->commandId&&m.status==row.trajectory->status;});
		return std::any_of(done.dynamic.begin(),done.dynamic.end(),[&](const auto& m){const auto& retained=*row.dynamicTrajectory;return common(m,retained)
			&&m.status==retained.status&&pose(m.sweepStart,retained.sweepStart)&&pose(m.sweepEnd,retained.sweepEnd)
			&&m.worldHalfExtents==retained.worldHalfExtents&&m.sweepLinearVelocity==retained.sweepLinearVelocity&&m.sweepEndFraction==retained.sweepEndFraction
			&&m.discontinuityBefore==retained.discontinuityBefore&&m.discontinuityAfter==retained.discontinuityAfter;});
	}
	std::shared_ptr<const WaterInteractionContactFrame> FindWaterNativeContactMarkContext(
		const WaterNativeContactRow& row,const WaterInteractionMark& mark) noexcept {
		// A point may emit no marks, a wake pair or a splash. The retained ranges
		// preserve the point's identity without inferring it from a mark's position.
		const auto range=std::lower_bound(row.observedContexts.begin(),row.observedContexts.end(),mark.sequence,
			[](const auto& candidate,std::uint64_t sequence){return candidate.endSequence<=sequence;});
		if(!mark.sequence||range==row.observedContexts.end()||mark.sequence<range->firstSequence||!range->contact)return {};
		const auto& contact=range->contact;
		if(!contact->water||contact->contact.reason!=ContactDraft::Reason::Complete||contact->source!=mark.source
			||contact->source!=row.recipe.source||contact->step.frame!=row.recipe.frame||!contact->step.world.IsValid()
			||contact->step.providerTick!=mark.providerTick||contact->step.waterEpoch!=mark.time.epoch
			||contact->step.waterTick!=mark.time.tick||!SameTime(contact->water->time,mark.time))return {};
		return contact;
	}
	std::vector<WaterNativeContactRecipe> CaptureWaterNativeContactRecipes(const WaterActorAuthoringCapture& capture,std::span<const WaterPhysicsBodyIntent> admitted) {
		std::vector<WaterNativeContactRecipe> result;
		if(capture.capacityExceeded)return result;
		for(const auto& row:capture.rows) {
			if(row.reason!=WaterActorRowReason::Ready||!row.authored||!row.authored->surfaceContactEnabled)continue;
			const auto intent=std::find_if(admitted.begin(),admitted.end(),[&](const auto& x){return x.objectId==row.identity.objectId;});
			if(intent==admitted.end())continue;
			WaterNativeContactRecipe recipe;recipe.source={row.identity.objectId,row.identity.sceneGeneration,row.identity.objectGeneration,row.identity.interactionGeneration};
			recipe.authoredRevision=capture.interactionValueRevision;recipe.rigidComponentGeneration=row.identity.rigidComponentGeneration;recipe.frame=intent->expectedFrame;
			for(const auto& point:row.authored->samplePointsMetres)recipe.points.push_back(point*glm::dvec3(row.scale));
			result.push_back(std::move(recipe));
		}
		return result;
	}
	std::shared_ptr<const WaterNativeContactPublication> PrepareWaterNativeContactPublication(
		std::span<const WaterNativeContactRecipe> recipes,std::span<const WaterNativeContactRecipe> current,
		std::shared_ptr<const WaterPhysicsRuntimeOutput> output,WaterPhysicsGuard guard,
		std::span<const std::shared_ptr<const WaterSurfaceState>> roots,std::shared_ptr<const WaterNativeContactPublication> prior) {
		if(!output||output->guard!=guard||output->status!=WaterPhysicsRuntimeStatus::Completed||output->decision!=WaterPhysicsDecision::Accepted
			||!output->schedule||!std::isfinite(output->schedule->waterDeltaSeconds)||output->schedule->waterDeltaSeconds<=0
			||!output->publication.current||output->publication.current->sceneGeneration!=guard.sceneGeneration
			||recipes.size()!=current.size()||recipes.size()>256||!std::equal(recipes.begin(),recipes.end(),current.begin(),SameRecipe))return {};
		// A same-input prior is an actual already-reduced prefix from earlier
		// completed slots in this worker. Pointer identity binds that prefix to
		// the coordinator's retained completion rows; no token-only forgery or
		// overlapping replay may silently skip contact classification.
		const bool sameInput=prior&&prior->guard==guard&&prior->inputGeneration==output->inputGeneration;
		std::size_t processed=0;
		if(sameInput) {
			if(!prior->surface||!prior->schedule||prior->schedule->guard!=guard||prior->rows.size()!=recipes.size()
				||prior->completed.empty()||prior->completed.size()>output->completed.size()
				||!std::equal(prior->completed.begin(),prior->completed.end(),output->completed.begin())
				||std::find(roots.begin(),roots.end(),prior->surface)==roots.end()
				||prior->surface->time.epoch!=output->publication.current->time.epoch
				||prior->surface->time.tick>output->publication.current->time.tick)return {};
			for(std::size_t i=0;i<recipes.size();++i)if(!SameRecipe(prior->rows[i].recipe,recipes[i]))return {};
			processed=prior->completed.size();
		}
		std::size_t pointCount=0;
		for(const auto& recipe:recipes){if(recipe.points.size()>256||pointCount>2048-recipe.points.size())return {};pointCount+=recipe.points.size();}
		auto next=std::make_shared<WaterNativeContactPublication>();next->surface=output->publication.current;next->schedule=output->schedule;next->completed=output->completed;next->guard=guard;next->inputGeneration=output->inputGeneration;next->rows.reserve(recipes.size());
		if(sameInput)next->observedQualifiedSteps=prior->observedQualifiedSteps;
		std::size_t totalEffects=0;
		for(const auto& recipe:recipes) {
			if(recipe.source.objectId==EMPTY_UUID||recipe.source.scene!=guard.sceneGeneration||recipe.points.empty()||recipe.points.size()>256)return {};
			WaterNativeContactRow row;row.recipe=recipe;row.pointStates.resize(recipe.points.size());
			if(prior&&prior->surface&&prior->surface->sceneGeneration==guard.sceneGeneration&&prior->surface->time.epoch==next->surface->time.epoch) {
				const auto old=std::find_if(prior->rows.begin(),prior->rows.end(),[&](const auto& x){return SameRecipe(x.recipe,recipe);});
				if(old!=prior->rows.end()){
					row.pointStates=old->pointStates;row.trajectory=old->trajectory;row.dynamicTrajectory=old->dynamicTrajectory;row.nextSequence=old->nextSequence;
					if(sameInput){row.status=old->status;row.observedMarks=old->observedMarks;row.observedContexts=old->observedContexts;row.preparedImpulses=old->preparedImpulses;}
				}
			}
			// A failed/absent genuine provider qualification is an explicit gap.
			// Drop its physical predecessor and hysteresis, retaining the actor's
			// monotonic emission sequence. The next genuine motion seeds from its
			// actual start sample and cannot manufacture an Entry at t=0.
			const auto invalidateHistory=[&]{row.pointStates.assign(recipe.points.size(),{});row.trajectory.reset();row.dynamicTrajectory.reset();};
			if(row.observedMarks.size()>2048||row.observedContexts.size()>row.observedMarks.size()||totalEffects>2048-row.observedMarks.size())return {};
			totalEffects+=row.observedMarks.size();
			for(std::size_t completedIndex=processed;completedIndex<output->completed.size();++completedIndex) {
				const auto& completed=output->completed[completedIndex];
				if(!completed||completed->token.frame!=recipe.frame)continue;
				const auto kinetic=std::find_if(completed->kinematic.begin(),completed->kinematic.end(),[&](const auto& x){return x.participant.objectId==recipe.source.objectId;});
				const auto actualDynamic=std::find_if(completed->dynamic.begin(),completed->dynamic.end(),[&](const auto& x){return x.participant.objectId==recipe.source.objectId;});
				const auto* dynamic=actualDynamic!=completed->dynamic.end()&&actualDynamic->completed?&*actualDynamic:nullptr;
				const auto* proof=!dynamic&&kinetic!=completed->kinematic.end()&&kinetic->completed?&*kinetic:nullptr;
				if(!dynamic&&!proof){row.status=kinetic!=completed->kinematic.end()&&kinetic->status==Physics::Backend::PhysicsKinematicTrajectoryStatus::Unsupported?WaterNativeContactStatus::Unsupported:
					kinetic!=completed->kinematic.end()&&kinetic->status==Physics::Backend::PhysicsKinematicTrajectoryStatus::Stale?WaterNativeContactStatus::Stale:WaterNativeContactStatus::NoAcceptedTarget;
					invalidateHistory();continue;}
				WaterNativeContactRow candidateAuthority;candidateAuthority.recipe=recipe;
				if(dynamic)candidateAuthority.dynamicTrajectory=std::make_shared<const Physics::Backend::PhysicsDynamicTranslation>(*dynamic);
				else candidateAuthority.trajectory=std::make_shared<const Physics::Backend::PhysicsKinematicTranslation>(*proof);
				if(!MatchesWaterNativeContactCompletion(candidateAuthority,*completed)){row.status=WaterNativeContactStatus::Stale;invalidateHistory();continue;}

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				// Opt-in bounded diagnosis copies actual retained CPU owners only.
				// It is not a synthetic crossing, provider step or GPU acknowledgement.
				if(ContactDiagnostics()&&completed->token.request.tick<=64)TerraEngine::TestSupport::WaterNativeTrace::Observe("water-contact-owner-diagnostic",[&]{
					using J=nlohmann::json;const WaterNativeContactRow* old=nullptr;if(prior)for(const auto& value:prior->rows)if(value.recipe.source==recipe.source){old=&value;break;}
					return J{{"proofScope","RetainedCpuContactOwners"},{"providerTick",std::to_string(completed->token.request.tick)},
						{"source",TerraEngine::ToHexString(recipe.source.objectId)},{"currentInput",std::to_string(output->inputGeneration)},
						{"priorInput",prior?J(std::to_string(prior->inputGeneration)):J(nullptr)},{"sameInput",sameInput},
						{"priorOwner",std::to_string(reinterpret_cast<std::uintptr_t>(prior.get()))},{"currentWaterOwner",std::to_string(reinterpret_cast<std::uintptr_t>(next->surface.get()))},
						{"priorSourceRowPresent",old!=nullptr},{"sameRecipe",old&&SameRecipe(old->recipe,recipe)},
						{"samePoints",old&&old->recipe.points==recipe.points},{"sameAuthoredRevision",old&&old->recipe.authoredRevision==recipe.authoredRevision},
						{"sameRigidGeneration",old&&old->recipe.rigidComponentGeneration==recipe.rigidComponentGeneration},{"sameFrame",old&&old->recipe.frame==recipe.frame},
						{"priorNextSequence",old?J(std::to_string(old->nextSequence)):J(nullptr)},{"retainedNextSequence",std::to_string(row.nextSequence)},
						{"currentPoints",Points(recipe)},{"priorPoints",old?Points(old->recipe):J(nullptr)}};
				});
#endif
				const auto& request=dynamic?dynamic->request:proof->request;const auto& extents=dynamic?dynamic->worldHalfExtents:proof->worldHalfExtents;
				const auto root=std::find_if(roots.begin(),roots.end(),[&](const auto& x){return x&&SameTime(x->time,completed->token.waterTime);});
				if(root==roots.end()||float(output->schedule->waterDeltaSeconds)!=request.deltaTime)return {};
				WaterInteractionSettings settings;settings.widthMetres=2*extents.x;settings.lengthMetres=2*extents.z;settings.thicknessMetres=2*extents.y;
				std::vector<std::shared_ptr<const WaterInteractionState>> proposed;std::vector<WaterNativeContactMarkContext> contexts;std::vector<WaterInteractionMark> marks;std::vector<WaterRippleImpulse> impulses;
				std::uint64_t sequence=row.nextSequence;bool qualified=true;
				std::vector<WaterDynamicContactResult> pointContacts;pointContacts.reserve(recipe.points.size());
				std::vector<std::shared_ptr<const WaterInteractionContactFrame>> pointFrames;pointFrames.reserve(recipe.points.size());
				for(std::size_t p=0;p<recipe.points.size();++p) {
					const auto& priorPoint=row.pointStates[p];
					const auto history=priorPoint&&priorPoint->current?priorPoint->current->contact.next:ContactDraft::History{};
					WaterDynamicContactResult contact;
					if(dynamic)contact=PrepareWaterDynamicContact(*dynamic,*root,recipe.source,recipe.source,history,
						completed->token.canonicalOrigin,recipe.points[p],extents.y,row.dynamicTrajectory.get(),
						priorPoint&&priorPoint->current?priorPoint->current->water.get():nullptr);
					else{const auto kinematic=PrepareWaterKinematicContact(*proof,*root,recipe.source,recipe.source,history,
						completed->token.canonicalOrigin,recipe.points[p],extents.y,.01,row.trajectory.get());contact.reason=kinematic.reason;contact.contact=kinematic.contact;}

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
					if(ContactDiagnostics()&&request.tick<=64)TerraEngine::TestSupport::WaterNativeTrace::Observe("water-contact-point-diagnostic",[&]{
						using J=nlohmann::json;J events=J::array();if(contact.contact)for(const auto& event:contact.contact->contact.events)events.push_back({{"fraction",event.fraction},{"transition",std::uint32_t(event.transition)},{"observation",Observation(event.observation)}});
						const auto old=priorPoint&&priorPoint->current?priorPoint->current.get():nullptr;
						return J{{"proofScope","PreparedCpuPointContact"},{"providerTick",std::to_string(request.tick)},{"source",TerraEngine::ToHexString(recipe.source.objectId)},
							{"point",p},{"historyInputContacting",history.contacting},{"historyReset",contact.historyReset},{"reason",std::uint32_t(contact.reason)},
							{"previousContactOwner",std::to_string(reinterpret_cast<std::uintptr_t>(old))},{"previousWaterOwner",std::to_string(reinterpret_cast<std::uintptr_t>(old?old->water.get():nullptr))},
							{"currentWaterOwner",std::to_string(reinterpret_cast<std::uintptr_t>(root->get()))},
							{"previousFinish",old&&!old->contact.observations.empty()?Observation(old->contact.observations.back()):J(nullptr)},
							{"priorContacting",contact.contact?J(contact.contact->prior.contacting):J(nullptr)},{"nextContacting",contact.contact?J(contact.contact->contact.next.contacting):J(nullptr)},
							{"start",contact.contact&&!contact.contact->contact.observations.empty()?Observation(contact.contact->contact.observations.front()):J(nullptr)},
							{"finish",contact.contact&&!contact.contact->contact.observations.empty()?Observation(contact.contact->contact.observations.back()):J(nullptr)},{"events",events}};
					});
#endif
					if(!contact.contact){qualified=false;row.status=contact.reason==WaterKinematicContactReason::Stale?WaterNativeContactStatus::Stale:WaterNativeContactStatus::Unsupported;break;}
					pointFrames.push_back(contact.contact);pointContacts.push_back(std::move(contact));
				}
				// Classify the complete object before reducing any point. A failed
				// sample leaves the whole slot explicitly unverified; it cannot turn
				// another corner's crossing into a partial object Entry or Exit.
				if(!qualified){invalidateHistory();continue;}
				const auto objectSplashes=SelectWaterObjectSplashes(pointFrames,settings);
				if(objectSplashes.reason!=InteractionReason::None){row.status=WaterNativeContactStatus::Unsupported;invalidateHistory();continue;}
				for(std::size_t p=0;p<recipe.points.size();++p){
					const auto& priorPoint=row.pointStates[p];const auto& contact=pointContacts[p];
					// Each point receives one disjoint actor-wide sequence range.
					// No UUID or command ID is synthesized by the reducer adapter.
					auto seeded=priorPoint&&!contact.historyReset?std::make_shared<WaterInteractionState>(*priorPoint):std::make_shared<WaterInteractionState>();seeded->nextSequence=sequence;
					WaterTime target=(*root)->time;++target.tick;target.seconds+=output->schedule->waterDeltaSeconds;
					const WaterInteractionSplashSelection splashSelection{objectSplashes.eventIndicesByPoint[p]};
					const auto reduced=ReduceWaterInteraction(seeded,contact.contact,recipe.source,request.deltaTime,target,settings,&splashSelection);
					if(reduced.reason!=InteractionReason::None||!reduced.state){qualified=false;row.status=WaterNativeContactStatus::Unsupported;break;}
					if(!reduced.marks.empty())contexts.push_back({sequence,reduced.state->nextSequence,contact.contact});
					sequence=reduced.state->nextSequence;proposed.push_back(reduced.state);marks.insert(marks.end(),reduced.marks.begin(),reduced.marks.end());impulses.insert(impulses.end(),reduced.impulses.begin(),reduced.impulses.end());
				}
				if(!qualified){invalidateHistory();continue;}
				if(marks.size()>2048||totalEffects>2048-marks.size())return {};
				totalEffects+=marks.size();
				row.pointStates=std::move(proposed);row.trajectory=std::move(candidateAuthority.trajectory);row.dynamicTrajectory=std::move(candidateAuthority.dynamicTrajectory);row.nextSequence=sequence;
				row.observedContexts.insert(row.observedContexts.end(),contexts.begin(),contexts.end());
				row.observedMarks.insert(row.observedMarks.end(),marks.begin(),marks.end());row.preparedImpulses.insert(row.preparedImpulses.end(),impulses.begin(),impulses.end());
				row.status=WaterNativeContactStatus::Observed;++next->observedQualifiedSteps;
			}
			// Earlier slots were consumed only by their immediate successor. Keep
			// their observed optical marks/sequence, but never carry expired solver
			// impulses into another frame or report their consumption a second time.
			std::erase_if(row.preparedImpulses,[&](const auto& impulse){return next->surface->time.tick==UINT64_MAX
				||impulse.epoch!=next->surface->time.epoch||impulse.targetTick!=next->surface->time.tick+1;});
			next->rows.push_back(std::move(row));
		}
		return next;
	}
}
