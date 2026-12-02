// Pure preparation and exact real-result translation; no live writes or queue draining.
#pragma once
#include "Components/WaterSourceComponent.h"
#include "Scene/TransactionalMutation.h"
namespace TerraEngine::Water::ManagedSource
{
	enum class Operation {Start,Stop,Flow};
	struct Snapshot {
		UUID objectId=EMPTY_UUID;std::uint64_t sceneGeneration=0,objectGeneration=0,componentGeneration=0,playSessionGeneration=0;
		Scene::TransactionReadSet observations;
		WaterSourceComponent authored;
	};
	struct Request {std::uint64_t requestId=0;Snapshot baseline;Operation operation=Operation::Stop;std::optional<double> flow;};
	struct Prepared {std::uint64_t requestId=0;Snapshot baseline;Scene::Transaction transaction;};
	// Run only while the scheduler's protected scene/Play authority is stable.
	// Caller enqueues the resulting typed transaction at that same boundary.
	std::optional<Prepared> Prepare(const Request&,std::uint64_t currentPlaySession,std::string& reason);
	enum class Status :std::uint32_t {Unavailable=0,Pending=1,Committed=2,Rejected=3,Cancelled=4,Expired=5};
	struct Receipt {std::uint64_t requestId=0;Status status=Status::Unavailable;std::string transactionId,detail;std::size_t appliedWrites=0;};
	// Pass only the real result from the actual protected flush. No polling of
	// mutable fields or latest Water epoch can substitute for this correlation.
	std::optional<Receipt> ObserveCompletion(const Prepared&,const Scene::TransactionResult&);
}
