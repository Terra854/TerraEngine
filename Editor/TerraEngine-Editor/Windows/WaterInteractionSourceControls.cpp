#include "WaterInteractionSourceControls.h"
#include "Core/Object/ObjectManager.h"
#include <imgui.h>
#include <algorithm>
#include <cmath>
namespace TerraEngine::Editor::WaterControlAuthoring
{
	const char* ComponentName(Kind k) noexcept {switch(k){case Kind::Interaction:return "WaterInteractionComponent";case Kind::Source:return "WaterSourceComponent";}return nullptr;}
	bool HasExactNativeGuard(Kind k){if(!ComponentName(k))return false;std::lock_guard lock(ComponentAccessRegistryMutex());const auto i=ComponentAccessRegistry().find(ComponentName(k));return i!=ComponentAccessRegistry().end()&&i->second.capturePrepared&&i->second.decodePrepared&&i->second.prepareDetachedProperty&&i->second.validatePrepared&&i->second.matchesPrepared;}
	namespace
	{
		template<class T>std::optional<Snapshot<T>> Capture(ObjectManager& objects,UUID id,Kind kind,std::string& reason){
			const auto object=objects.getObject(id);const auto* component=object?objects.GetComponent<T>(*object):nullptr;if(!object||!component){reason="This Water control component is no longer available.";return {};}
			Snapshot<T> result;result.target={id,objects.GetSceneGeneration(),objects.getObjectLifetimeGeneration(*object),objects.getObjectComponentGeneration(*object),kind};result.pose=objects.GetCanonicalWorldPose(*object);
			Scene::TransactionalMutationBuilder observe("water-control-capture",Scene::TransactionOrigin::Editor);observe.ObserveScene(objects).ObserveObject(objects,id);result.observations=observe.Build().readSet;
			{auto lock=component->acquireReadLock();result.authored=*component;}reason.clear();return result;
		}
		template<class T>std::optional<Scene::TransactionalMutationBuilder> Prepare(const Snapshot<T>& source,const T& candidate,std::string id,std::string& reason){
			bool observed=false;for(const auto& row:source.observations.objects)observed|=row.objectId==source.target.objectId&&row.lifetimeGeneration==source.target.object&&row.componentGeneration==source.target.component;
			if(!observed||source.target.objectId==EMPTY_UUID||!source.target.scene||!source.target.object||!source.target.component||source.observations.sceneGeneration!=source.target.scene||id.empty()){reason="Water control edit requires its exact protected object/component snapshot.";return {};}
			if(!HasExactNativeGuard(source.target.kind)){reason="Unavailable: native typed authoring registration and exact-value guard are not installed.";return {};}
			if(!T::ValidateCompleteAuthored(candidate,reason))return {};if(T::MatchesAuthoredValues(source.authored,candidate)){reason.clear();return {};}
			Scene::TransactionalMutationBuilder b(std::move(id),Scene::TransactionOrigin::Editor,"EditWaterControl");b.SetUndoGroup(source.target.kind==Kind::Interaction?"Edit Water Interaction":"Edit Water Source");
			b.ExpectAuthoredComponentValue({source.target.objectId,source.target.scene,source.target.object,source.target.component,std::string(T::kComponentName),std::make_shared<TypedPreparedComponentValue<T>>(source.authored)});return b;
		}
		template<class T>Edit Seal(Scene::TransactionalMutationBuilder b,const Snapshot<T>& source){auto transaction=b.Build();auto conditions=std::move(transaction.readSet.componentValues);transaction.readSet=source.observations;transaction.readSet.componentValues.insert(transaction.readSet.componentValues.end(),conditions.begin(),conditions.end());return {std::move(transaction),source.target};}
	}
	std::optional<InteractionSnapshot> CaptureInteraction(ObjectManager& o,UUID id,std::string& why){return Capture<WaterInteractionComponent>(o,id,Kind::Interaction,why);}
	std::optional<SourceSnapshot> CaptureSource(ObjectManager& o,UUID id,std::string& why){return Capture<WaterSourceComponent>(o,id,Kind::Source,why);}
	std::optional<Edit> BuildEdit(const InteractionSnapshot& source,const WaterInteractionComponent& c,std::string id,std::string& why){
		// Active is part of the complete durable Interaction codec. Keep its
		// toggle in the same guarded transaction as the independent opt-ins.
		auto b=Prepare(source,c,std::move(id),why);if(!b)return {};const auto object=source.target.objectId;const auto name=std::string(WaterInteractionComponent::kComponentName);
		if(c.active!=source.authored.active)b->UpdateComponentProperty(object,name,"active",Reflection::Variant{c.active});
		if(c.surfaceContactEnabled!=source.authored.surfaceContactEnabled)b->UpdateComponentProperty(object,name,"surfaceContactEnabled",Reflection::Variant{c.surfaceContactEnabled});
		if(c.physicsForcesEnabled!=source.authored.physicsForcesEnabled)b->UpdateComponentProperty(object,name,"physicsForcesEnabled",Reflection::Variant{c.physicsForcesEnabled});
		if(c.samplePointsMetres!=source.authored.samplePointsMetres)b->UpdateComponentProperty(object,name,"samplePointsMetres",Reflection::Variant{c.samplePointsMetres});return Seal(std::move(*b),source);
	}
	std::optional<Edit> BuildEdit(const SourceSnapshot& source,const WaterSourceComponent& c,std::string id,std::string& why){
		auto b=Prepare(source,c,std::move(id),why);if(!b)return {};const auto object=source.target.objectId;const auto name=std::string(WaterSourceComponent::kComponentName);
		if(c.active!=source.authored.active)b->UpdateComponentProperty(object,name,"active",Reflection::Variant{c.active});if(c.enabled!=source.authored.enabled)b->UpdateComponentProperty(object,name,"enabled",Reflection::Variant{c.enabled});
		if(c.localOutletMetres!=source.authored.localOutletMetres)b->UpdateComponentProperty(object,name,"localOutletMetres",Reflection::Variant{c.localOutletMetres});if(c.localDirection!=source.authored.localDirection)b->UpdateComponentProperty(object,name,"localDirection",Reflection::Variant{c.localDirection});
		if(c.volumeFlowCubicMetresPerSecond!=source.authored.volumeFlowCubicMetresPerSecond)b->UpdateComponentProperty(object,name,"volumeFlowCubicMetresPerSecond",Reflection::Variant{c.volumeFlowCubicMetresPerSecond});if(c.speedMetresPerSecond!=source.authored.speedMetresPerSecond)b->UpdateComponentProperty(object,name,"speedMetresPerSecond",Reflection::Variant{c.speedMetresPerSecond});return Seal(std::move(*b),source);
	}
	std::optional<Edit> BuildMembership(ObjectManager& objects,UUID id,Kind kind,bool add,std::string tx,std::string& reason){
		const auto object=objects.getObject(id);if(!object||!HasExactNativeGuard(kind)){reason="Unavailable: current object or exact typed Water control registration is missing.";return {};}
		Target target{id,objects.GetSceneGeneration(),objects.getObjectLifetimeGeneration(*object),objects.getObjectComponentGeneration(*object),kind};if(!target.scene||!target.object||!target.component){reason="Current scene or component attachment scope is unavailable.";return {};}Scene::TransactionalMutationBuilder b(std::move(tx),Scene::TransactionOrigin::Editor,"WaterControlMembership");b.ObserveScene(objects).ObserveObject(objects,id).SetUndoGroup(add?"Add Water Control":"Remove Water Control");
		if(add)b.AddComponent(id,ComponentName(kind));else if(kind==Kind::Interaction){const auto source=CaptureInteraction(objects,id,reason);if(!source)return {};
			b.ExpectAuthoredComponentValue({id,target.scene,target.object,target.component,ComponentName(kind),std::make_shared<TypedPreparedComponentValue<WaterInteractionComponent>>(source->authored)}).RemoveComponent(id,ComponentName(kind));}
		else {const auto source=CaptureSource(objects,id,reason);if(!source)return {};b.ExpectAuthoredComponentValue({id,target.scene,target.object,target.component,ComponentName(kind),std::make_shared<TypedPreparedComponentValue<WaterSourceComponent>>(source->authored)}).RemoveComponent(id,ComponentName(kind));}
		reason.clear();return Edit{b.Build(),target};
	}
	bool DrawFields(WaterInteractionComponent& v){
		bool changed=false;changed|=ImGui::Checkbox("Component enabled",&v.active);
		changed|=ImGui::Checkbox("Opt in to surface contacts",&v.surfaceContactEnabled);changed|=ImGui::Checkbox("Opt in to physics forces",&v.physicsForcesEnabled);
		ImGui::TextWrapped("Contact effects and forces are independent. Authored opt-in is not proof of an eligible wet substep or an applied force.");
		std::optional<std::size_t> remove;
		for(std::size_t i=0;i<v.samplePointsMetres.size();++i){ImGui::PushID(static_cast<int>(i));if(ImGui::TreeNode("Sample","Local sample %u",static_cast<unsigned>(i))){auto& p=v.samplePointsMetres[i];changed|=ImGui::InputDouble("X (m)",&p.x,.1,1,"%.4f");changed|=ImGui::InputDouble("Y (m)",&p.y,.1,1,"%.4f");changed|=ImGui::InputDouble("Z (m)",&p.z,.1,1,"%.4f");ImGui::BeginDisabled(v.samplePointsMetres.size()<=1);if(ImGui::SmallButton("Remove sample"))remove=i;ImGui::EndDisabled();ImGui::TreePop();}ImGui::PopID();}
		if(remove){v.samplePointsMetres.erase(v.samplePointsMetres.begin()+*remove);changed=true;}ImGui::BeginDisabled(v.samplePointsMetres.size()>=WaterInteractionComponent::kMaximumSamplePoints);if(ImGui::Button("Add local sample")){v.samplePointsMetres.push_back({0,0,0});changed=true;}ImGui::EndDisabled();return changed;
	}
	bool DrawFields(WaterSourceComponent& v){
		bool changed=false;changed|=ImGui::Checkbox("Component enabled",&v.active);changed|=ImGui::Checkbox("Emission enabled (authored)",&v.enabled);
		changed|=ImGui::InputDouble("Outlet X (local m)",&v.localOutletMetres.x,.1,1,"%.4f");changed|=ImGui::InputDouble("Outlet Y (local m)",&v.localOutletMetres.y,.1,1,"%.4f");changed|=ImGui::InputDouble("Outlet Z (local m)",&v.localOutletMetres.z,.1,1,"%.4f");
		changed|=ImGui::InputDouble("Direction X (local unit)",&v.localDirection.x,.05,.25,"%.5f");changed|=ImGui::InputDouble("Direction Y (local unit)",&v.localDirection.y,.05,.25,"%.5f");changed|=ImGui::InputDouble("Direction Z (local unit)",&v.localDirection.z,.05,.25,"%.5f");
		if(ImGui::Button("Normalize direction explicitly")){const auto length=glm::length(v.localDirection);if(std::isfinite(length)&&length>0){v.localDirection/=length;changed=true;}}
		changed|=ImGui::InputDouble("Volume flow (m^3/s)",&v.volumeFlowCubicMetresPerSecond,.0001,.001,"%.6f");changed|=ImGui::InputDouble("Outlet speed (m/s)",&v.speedMetresPerSecond,.1,1,"%.3f");
		ImGui::TextWrapped("Local outlet follows its owner. Unit direction is validated, not silently normalized. Scene commit does not confirm stream travel or a wet hit.");return changed;
	}
	const char* RuntimeStatus(const WaterInteractionComponent& v,bool rigid) noexcept {if(!v.active||(!v.surfaceContactEnabled&&!v.physicsForcesEnabled))return "Configured: no contacts or forces requested; native runtime state is unverified.";if(v.physicsForcesEnabled&&!rigid)return "Configured: PendingProvider (no authored Rigid Body). Validated force opt-in is retained; no force result is inferred.";return "Configured: awaiting protected Water contact/force admission. No provider-ready, contact or force result is inferred.";}
	const char* RuntimeStatus(const WaterSourceComponent& v,bool rigid) noexcept {if(!v.active||!v.enabled)return "Configured: new emission disabled; native stream retirement is unverified.";if(v.volumeFlowCubicMetresPerSecond==0)return "Configured: zero authored flow requests no new emission; no wet-hit result is inferred.";return rigid?"Configured: PendingProvider; Physics-owned outlet needs protected source/tick admission. No stream or wet hit is observed.":"Configured: awaiting native source timeline admission. Authored scene outlet is not a stream or wet-hit result.";}
	bool Pending::IsPending(const Target& target)const noexcept {for(const auto& r:rows)if(r&&r->target==target)return true;return false;}
	bool Pending::Enqueue(Edit edit,Scene::SceneMutationQueue& queue,std::string& reason){
		if(!ComponentName(edit.target.kind)){reason="Unknown Water control kind.";return false;}
		bool condition=false;for(const auto& row:edit.transaction.readSet.componentValues)condition|=row.objectId==edit.target.objectId&&row.sceneGeneration==edit.target.scene&&row.objectGeneration==edit.target.object&&row.componentGeneration==edit.target.component&&row.componentName==ComponentName(edit.target.kind)&&bool(row.expected);
		for(const auto& op:edit.transaction.writeSet.operations){if(op.target.objectId!=edit.target.objectId||op.componentName!=ComponentName(edit.target.kind)||(op.kind!=Scene::TransactionWriteKind::AddComponent&&op.kind!=Scene::TransactionWriteKind::RemoveComponent&&op.kind!=Scene::TransactionWriteKind::UpdateComponentProperty)){reason="Water control batch contains an unrelated operation.";return false;}if(op.kind!=Scene::TransactionWriteKind::AddComponent&&!condition){reason="Water control batch lacks its exact authored read condition.";return false;}}
		if(edit.transaction.writeSet.operations.empty()||edit.transaction.readSet.sceneGeneration!=edit.target.scene){reason="Water control batch lacks its captured scene scope.";return false;}
		if(IsPending(edit.target)){reason="A Water control request for this exact target is pending.";return false;}auto slot=std::find_if(rows.begin(),rows.end(),[](const auto& r){return !r;});
		if(slot==rows.end()||edit.transaction.id.empty()||edit.transaction.origin!=Scene::TransactionOrigin::Editor||edit.transaction.mode!=Scene::TransactionMode::Commit){reason="Water control queue admission unavailable.";return false;}
		Row row{edit.transaction.id,edit.target};std::string next="Water control changes pending.";*slot=std::move(row);try{queue.EnqueueTransaction(std::move(edit.transaction));}catch(...){slot->reset();throw;}message.swap(next);messageTarget=edit.target;reason.clear();return true;
	}
	std::optional<Target> Pending::Observe(const Scene::EditorTransactionCompletion& c){if(c.result.status==Scene::TransactionStatus::Pending||c.result.status==Scene::TransactionStatus::PreflightAccepted)return {};for(auto& r:rows){if(!r||r->id!=c.transaction.id||r->id!=c.result.transactionId)continue;std::string next=c.result.status==Scene::TransactionStatus::Committed?"Authored Water control changes committed; runtime admission is separate.":(c.result.message.empty()?"Water control edit rejected; previous values retained.":c.result.message);const auto target=r->target;message.swap(next);messageTarget=target;r.reset();return target;}return {};}
	void Pending::RetireScene(std::uint64_t scene)noexcept {for(auto& r:rows)if(r&&r->target.scene!=scene)r.reset();if(messageTarget&&messageTarget->scene!=scene){messageTarget.reset();message.clear();}}
	const std::string* Pending::Message(const Target& t)const noexcept {return messageTarget&&*messageTarget==t?&message:nullptr;}
	void Pending::ClearMessage(const Target& t)noexcept {if(messageTarget&&*messageTarget==t){messageTarget.reset();message.clear();}}
}
