#include "Scripting/WaterSourceManagedHost.h"
#include "Scripting/WaterSourceManagedAbi.h"
#include "Scripting/WaterSourceManagedStore.h"
#include "Core/Object/ObjectManager.h"
#include <cstring>
#include <limits>

namespace
{
	using namespace TerraEngine::Water::ManagedSource;

	Store& SourceStore()
	{
		static Store store;
		return store;
	}

	// Only protected engine lifecycle and scheduler boundaries use these
	// values. Managed workers retain the store's immutable published copy.
	std::uint64_t lastRuntimeAuthority = 0;
	std::uint64_t activeRuntimeAuthority = 0;

	NativeWaterSourceCopyStatus CopyJson(const nlohmann::json& value,
		char* destination, std::uint32_t capacity, std::uint32_t* required)
	{
		if (!required || (!destination && capacity != 0))
			return NativeWaterSourceCopyStatus::InvalidArgument;
		const auto bytes = value.dump();
		if (bytes.size() >= kSourceRequestByteLimit)
			return NativeWaterSourceCopyStatus::Unavailable;
		*required = static_cast<std::uint32_t>(bytes.size() + 1);
		if (capacity < *required)
			return NativeWaterSourceCopyStatus::BufferTooSmall;
		std::memcpy(destination, bytes.c_str(), *required);
		return NativeWaterSourceCopyStatus::Success;
	}
}

namespace TerraEngine::Water::ManagedSource
{
	void BeginRuntimeAuthorityProtected() noexcept
	{
		SourceStore().InvalidateSnapshotsProtected();
		if (lastRuntimeAuthority == std::numeric_limits<std::uint64_t>::max())
		{
			activeRuntimeAuthority = 0;
			return;
		}
		activeRuntimeAuthority = ++lastRuntimeAuthority;
	}

	void EndRuntimeAuthorityProtected() noexcept
	{
		activeRuntimeAuthority = 0;
		SourceStore().InvalidateSnapshotsProtected();
	}

	void CaptureRuntimeSourcesProtected(std::uint64_t schedulerFrame) noexcept
	{
		if (!activeRuntimeAuthority)
			return;
		try
		{
			std::string reason;
			if (SourceStore().CaptureSnapshotsProtected(ObjectManager::instance(), activeRuntimeAuthority,
				schedulerFrame, reason))
				return;
		}
		catch (...)
		{
			// Keep an unavailable snapshot on allocation or scene replacement;
			// a previous scene or Play lease cannot admit one more request.
		}
		SourceStore().InvalidateSnapshotsProtected();
	}

	void DispatchRuntimeSourceRequestsProtected()
	{
		if (activeRuntimeAuthority)
			SourceStore().DispatchProtected(ObjectManager::instance(), Scene::SceneMutationQueue::Instance(),
				activeRuntimeAuthority);
	}
}

extern "C"
{
	NativeWaterSourceCopyStatus Native_WaterSource_Read(std::uint32_t entity,
		char* destination, std::uint32_t capacity, std::uint32_t* required)
	{
		if (!required || (!destination && capacity != 0))
			return NativeWaterSourceCopyStatus::InvalidArgument;
		*required = 0;
		try
		{
			const auto source = SourceStore().ReadSnapshot(entity);
			if (source)
				return CopyJson({{"schemaVersion", 1}, {"snapshot", EncodeSnapshot(*source)}},
					destination, capacity, required);
		}
		catch (...) {} // C ABI outputs stay unavailable on an allocation failure.
		return NativeWaterSourceCopyStatus::Unavailable;
	}

	NativeWaterSourceCopyStatus Native_WaterSource_Submit(const char* payload,
		std::uint32_t bytes, NativeWaterSourceAdmission* output)
	{
		if (!output || output->version != 1 || output->size != sizeof(*output) || output->reserved != 0)
			return NativeWaterSourceCopyStatus::InvalidArgument;
		*output = {};
		if (!payload || bytes == 0 || bytes > kSourceRequestByteLimit)
			return NativeWaterSourceCopyStatus::InvalidArgument;
		try
		{
			std::string reason;
			const auto receipt = SourceStore().Submit({payload, bytes}, reason);
			if (receipt)
			{
				output->requestId = receipt->requestId;
				output->status = NativeWaterSourceRequestStatus::Pending;
			}
			else output->status = NativeWaterSourceRequestStatus::Rejected;
			return NativeWaterSourceCopyStatus::Success;
		}
		catch (...) {} // No receipt means native admission did not complete.
		return NativeWaterSourceCopyStatus::Unavailable;
	}

	NativeWaterSourceCopyStatus Native_WaterSource_ReadReceipt(std::uint64_t requestId,
		char* destination, std::uint32_t capacity, std::uint32_t* required)
	{
		if (!required || (!destination && capacity != 0) || requestId == 0)
			return NativeWaterSourceCopyStatus::InvalidArgument;
		*required = 0;
		try
		{
			const auto receipt = SourceStore().Read(requestId);
			if (receipt)
				return CopyJson(EncodeReceipt(*receipt), destination, capacity, required);
		}
		catch (...) {} // Never infer a terminal receipt from a missing copy.
		return NativeWaterSourceCopyStatus::Unavailable;
	}
}
