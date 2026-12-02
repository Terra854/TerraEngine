// Optional managed producer result sink. The queue supplies actual terminal
// decisions; receivers must be nonthrowing and must never call back into queue.
#pragma once
#include "Scene/TransactionalMutation.h"
namespace TerraEngine::Scene
{
	struct ManagedTransactionResultReceiver
	{
		virtual ~ManagedTransactionResultReceiver()=default;
		virtual void Observe(const TransactionResult&) noexcept=0;
		virtual void Cancel(std::string_view transactionId) noexcept=0;
		virtual void Abandon(std::string_view transactionId) noexcept=0;
	};
}
