#include "WaterSourceManagedRequests.h"
#include "WaterSourceManagedAbi.h"
#include <cmath>
namespace TerraEngine::Water::ManagedSource
{
	static_assert(static_cast<std::uint32_t>(Status::Pending)==static_cast<std::uint32_t>(NativeWaterSourceRequestStatus::Pending));
	static_assert(static_cast<std::uint32_t>(Status::Expired)==static_cast<std::uint32_t>(NativeWaterSourceRequestStatus::Expired));
	std::optional<Prepared> Prepare(const Request& request,std::uint64_t currentPlay,std::string& reason)
	{
		const auto& source=request.baseline;
		if(!request.requestId||source.objectId==EMPTY_UUID||!source.sceneGeneration||!source.objectGeneration||!source.componentGeneration||source.playSessionGeneration!=currentPlay){reason="Source request identity or Play lifetime is unavailable/stale.";return {};}
		// Native typed whole-candidate validation preserves dormant authored
		// outlet, direction, speed and inherited component active exactly.
		auto candidate=source.authored;
		switch(request.operation){
		case Operation::Start:if(request.flow){reason="Start does not accept a flow patch.";return {};}candidate.enabled=true;break;
		case Operation::Stop:if(request.flow){reason="Stop does not accept a flow patch.";return {};}candidate.enabled=false;break;
		case Operation::Flow:if(!request.flow){reason="Flow needs a finite authored value.";return {};}candidate.volumeFlowCubicMetresPerSecond=*request.flow;break;
		default:reason="Unsupported WaterSource operation.";return {};
		}
		if(!WaterSourceComponent::ValidateCompleteAuthored(candidate,reason))return {};
		Scene::TransactionalMutationBuilder builder("managed-request/water-source/"+std::to_string(request.requestId),Scene::TransactionOrigin::ManagedCallback,"WaterSource authored request");
		builder.ExpectAuthoredComponentValue({source.objectId,source.sceneGeneration,source.objectGeneration,source.componentGeneration,std::string(WaterSourceComponent::kComponentName),std::make_shared<TypedPreparedComponentValue<WaterSourceComponent>>(source.authored)});
		// Include the same-value write so Start/Stop/Flow still receives a real
		// committed/conflicting scene decision under its exact old-value guard.
		if(request.operation==Operation::Flow)builder.UpdateComponentProperty(Scene::ExistingObject(source.objectId),std::string(WaterSourceComponent::kComponentName),"volumeFlowCubicMetresPerSecond",Reflection::Variant{candidate.volumeFlowCubicMetresPerSecond});
		else builder.UpdateComponentProperty(Scene::ExistingObject(source.objectId),std::string(WaterSourceComponent::kComponentName),"enabled",Reflection::Variant{candidate.enabled});
		auto transaction=builder.Build();auto conditions=std::move(transaction.readSet.componentValues);transaction.readSet=source.observations;transaction.readSet.componentValues.insert(transaction.readSet.componentValues.end(),std::make_move_iterator(conditions.begin()),std::make_move_iterator(conditions.end()));
		reason.clear();return Prepared{request.requestId,source,std::move(transaction)};
	}
	std::optional<Receipt> ObserveCompletion(const Prepared& pending,const Scene::TransactionResult& actual)
	{
		if(!pending.requestId||actual.transactionId!=pending.transaction.id||actual.status==Scene::TransactionStatus::Pending)return {};
		// Committed refers only to this authored scene transaction. The actual
		// source timeline must independently acknowledge emission/stop effects.
		const auto status=actual.status==Scene::TransactionStatus::Committed?Status::Committed:actual.status==Scene::TransactionStatus::Canceled?Status::Cancelled:actual.status==Scene::TransactionStatus::Expired?Status::Expired:Status::Rejected;
		return Receipt{pending.requestId,status,actual.transactionId,actual.message,actual.appliedWriteCount};
	}
}
