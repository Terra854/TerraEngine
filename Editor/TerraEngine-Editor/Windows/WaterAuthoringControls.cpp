#include "WaterAuthoringControls.h"
#include "Core/Object/ObjectManager.h"
#include "Scene/SceneMutationQueue.h"
#include <algorithm>

namespace TerraEngine::Editor::WaterAuthoring
{
	bool SameAttachment(const Target& a,const Target& b) noexcept
	{
		return a.identity.objectId==b.identity.objectId&&a.identity.sceneGeneration==b.identity.sceneGeneration
			&&a.identity.objectGeneration==b.identity.objectGeneration&&a.componentGeneration==b.componentGeneration;
	}
	std::optional<Snapshot> Capture(ObjectManager& objects,UUID id,std::string& reason)
	{
		const auto object=objects.getObject(id);const auto* component=object?objects.GetComponent<WaterBodyComponent>(*object):nullptr;
		const auto pose=object?objects.GetCanonicalWorldPose(*object):std::nullopt;
		if(!object||!component||!pose){reason="Water object is no longer available.";return {};}
		Snapshot result;result.target.identity={id,objects.GetSceneGeneration(),objects.getObjectLifetimeGeneration(*object),objects.GetComponentValueMutationRevision(WaterBodyComponent::kComponentName)};
		result.target.componentGeneration=objects.getObjectComponentGeneration(*object);result.target.pose=*pose;
		Scene::TransactionalMutationBuilder capture("water-editor-capture",Scene::TransactionOrigin::Editor);
		capture.ObserveScene(objects).ObserveObject(objects,id);result.observations=capture.Build().readSet;
		{auto guard=component->acquireReadLock();result.authored=*component;}
		reason.clear();return result;
	}
	bool PendingEdits::IsPendingFor(const Target& target) const noexcept
	{
		for(const auto& row:pending)if(row&&SameAttachment(row->target,target))return true;return false;
	}
	bool PendingEdits::Enqueue(Edit edit,Scene::SceneMutationQueue& queue,std::string& reason)
	{
		bool exact=false;for(const auto& row:edit.transaction.readSet.componentValues)
			exact|=row.objectId==edit.expected.target.identity.objectId&&row.sceneGeneration==edit.expected.target.identity.sceneGeneration
				&&row.objectGeneration==edit.expected.target.identity.objectGeneration&&row.componentGeneration==edit.expected.target.componentGeneration
				&&row.componentName==WaterBodyComponent::kComponentName&&bool(row.expected);
		if(!exact){reason="Water edit requires its original exact authored baseline.";return false;}
		return Publish(std::move(edit.transaction),edit.expected.target,queue,reason);
	}
	bool PendingEdits::EnqueueStructure(Scene::Transaction transaction,Target target,Scene::SceneMutationQueue& queue,std::string& reason)
	{
		// Only native Water membership operations use this baseline-free entry;
		// removal still supplies its expected Water value to native preflight.
		if(transaction.writeSet.operations.size()!=1||transaction.writeSet.operations.front().componentName!=WaterBodyComponent::kComponentName
			||transaction.writeSet.operations.front().target.objectId!=target.identity.objectId
			||(transaction.writeSet.operations.front().kind!=Scene::TransactionWriteKind::AddComponent
				&&transaction.writeSet.operations.front().kind!=Scene::TransactionWriteKind::RemoveComponent)) {reason="Invalid Water membership request.";return false;}
		if(transaction.writeSet.operations.front().kind==Scene::TransactionWriteKind::RemoveComponent&&transaction.readSet.componentValues.empty()) {reason="Water removal requires the captured authored baseline.";return false;}
		return Publish(std::move(transaction),target,queue,reason);
	}
	bool PendingEdits::Publish(Scene::Transaction transaction,Target target,Scene::SceneMutationQueue& queue,std::string& reason)
	{
		if(IsPendingFor(target)){reason="A Water edit for this object is still pending.";return false;}
		auto slot=std::find_if(pending.begin(),pending.end(),[](const auto& row){return !row;});
		if(slot==pending.end()||transaction.id.empty()||transaction.origin!=Scene::TransactionOrigin::Editor||transaction.mode!=Scene::TransactionMode::Commit){reason="Water edit could not be admitted at the editor boundary.";return false;}
		// Allocate everything before queue publication. EnqueueTransaction is a
		// protected vector append; no fallible status work follows its success.
		Pending retained{transaction.id,target};std::string queued="Water changes pending.";
		*slot=std::move(retained);
		try{queue.EnqueueTransaction(std::move(transaction));}
		catch(...){slot->reset();throw;}
		message.swap(queued);messageTarget=target;reason.clear();return true;
	}
	std::optional<Target> PendingEdits::Observe(const Scene::EditorTransactionCompletion& completion)
	{
		if(completion.result.status==Scene::TransactionStatus::Pending||completion.result.status==Scene::TransactionStatus::PreflightAccepted)return {};
		for(auto& row:pending){
			if(!row||row->transactionId!=completion.result.transactionId||row->transactionId!=completion.transaction.id)continue;
			// Prepare diagnostic bytes before consuming the row so the sole receipt
			// owner can retry allocation failure without losing the pending status.
			std::string next=completion.result.status==Scene::TransactionStatus::Committed?"Water changes committed.":
				(completion.result.message.empty()?"Water changes rejected; previous values retained.":completion.result.message);
			const auto target=row->target;message.swap(next);messageTarget=target;row.reset();return target;
		}
		return {};
	}
	void PendingEdits::RetireScene(std::uint64_t scene) noexcept
	{
		for(auto& row:pending)if(row&&row->target.identity.sceneGeneration!=scene)row.reset();
		if(messageTarget&&messageTarget->identity.sceneGeneration!=scene){messageTarget.reset();message.clear();}
	}
	const std::string* PendingEdits::MessageFor(const Target& target) const noexcept
	{
		return messageTarget&&SameAttachment(*messageTarget,target)?&message:nullptr;
	}
	void PendingEdits::ClearMessageFor(const Target& target) noexcept
	{
		if(messageTarget&&SameAttachment(*messageTarget,target)){messageTarget.reset();message.clear();}
	}
}
