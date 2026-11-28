#include "GameViewPerformanceTelemetry.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <type_traits>

namespace TerraEngine::TestSupport
{
	namespace
	{
		struct QueryKey
		{
			VkDevice device; VkQueryPool pool; std::uint64_t generation; std::uint32_t query;
			bool operator==(const QueryKey&) const = default;
		};
		struct QueryHash
		{
			std::size_t operator()(const QueryKey& k) const noexcept
			{
				return std::hash<VkDevice>{}(k.device) ^ std::hash<VkQueryPool>{}(k.pool)
					^ std::hash<std::uint64_t>{}(k.generation) ^ k.query;
			}
		};
		std::mutex queryMutex;
		std::unordered_map<QueryKey, std::weak_ptr<GameViewPerformanceRecording>, QueryHash> queryOwners;
		template<class T> std::uint64_t Handle(T handle)
		{
			if constexpr(std::is_pointer_v<T>) return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(handle));
			else return static_cast<std::uint64_t>(handle);
		}
	}
	void ClaimGameViewPerformanceQuery(VkDevice device, VkQueryPool pool, std::uint64_t generation,
		std::uint32_t query, const std::shared_ptr<GameViewPerformanceRecording>& owner)
	{
		if(!device || !pool || !generation) return;
		std::lock_guard lock(queryMutex);
		std::erase_if(queryOwners, [](const auto& row) { return row.second.expired(); });
		const QueryKey key{device, pool, generation, query};
		if(const auto previous = queryOwners.find(key); previous != queryOwners.end())
			if(const auto live = previous->second.lock()) live->overwritten.store(true, std::memory_order_release);
		if(owner) queryOwners.insert_or_assign(key, owner); else queryOwners.erase(key);
	}
	void AddGameViewPerformanceAllocation(GameViewPerformanceRecording& owner, VmaAllocator allocator,
		std::string name, VkImage image, VmaAllocation allocation)
	{
		if(!image && !allocation) return;
		GameViewPerformanceAllocation row; row.name = std::move(name); row.image = Handle(image); row.allocation = Handle(allocation);
		const auto alias = std::find_if(owner.allocations.begin(), owner.allocations.end(), [&](const auto& old) {
			return old.measured && ((allocation && old.allocation == row.allocation) || (image && old.image == row.image));
		});
		if(alias != owner.allocations.end()) { row.measured = true; row.bytes = alias->bytes; row.aliasOf = alias->name; }
		else if(allocator && allocation)
		{
			VmaAllocationInfo info{}; vmaGetAllocationInfo(allocator, allocation, &info);
			row.bytes = info.size; row.measured = row.counted = info.size != 0;
			if(row.counted) owner.knownAllocatedBytes += row.bytes;
			else row.missingReason = "VMA returned no allocation size.";
		}
		else row.missingReason = "Borrowed image has no exposed VMA allocation owner.";
		owner.allocations.push_back(std::move(row));
	}
	void AddGameViewPerformanceBufferAllocation(GameViewPerformanceRecording& owner, VmaAllocator allocator,
		std::string name, VkBuffer buffer, VmaAllocation allocation)
	{
		if (!buffer && !allocation) return;
		// Reuse the same allocation-ID namespace across images and buffers. A
		// retained previous mesh position buffer must be counted only once.
		if (allocation)
		{
			AddGameViewPerformanceAllocation(owner, allocator, std::move(name), VK_NULL_HANDLE, allocation);
			owner.allocations.back().buffer = Handle(buffer);
		}
		else
		{
			GameViewPerformanceAllocation row; row.name = std::move(name); row.buffer = Handle(buffer);
			row.missingReason = "Borrowed buffer has no exposed VMA allocation owner.";
			owner.allocations.push_back(std::move(row));
		}
	}
	GameViewPerformanceGpuTiming ReadMatchedGameViewGpuTiming(
		std::shared_ptr<const GameViewPerformanceRecording> recording, VkDevice device, VkQueryPool pool,
		std::uint64_t generation, std::uint64_t renderer, std::uint64_t backend, const FrameColorSubmission& submission)
	{
		GameViewPerformanceGpuTiming result; result.owner = std::move(recording); result.completedSubmission = submission;
		if(!result.owner) { result.reason = "No opt-in query recording belongs to this view."; return result; }
		const auto& owner = *result.owner;
		if(!device || !pool || owner.device != device || owner.queryPool != pool || owner.poolGeneration != generation
			|| owner.renderer != renderer || owner.backend != backend || !owner.frameId || !owner.backendFrameSerial
			|| !submission.command || owner.command != submission.command || !submission.fence || !submission.fenceEpoch || !submission.submitSerial)
		{ result.reason = "Live query pool, lifecycle, or completed command ownership does not match."; return result; }
		if(owner.overwritten.load(std::memory_order_acquire)) { result.reason = "Another native view/frame reset this borrowed query pair."; return result; }
		if(!owner.timestampValidBits || owner.timestampValidBits > 64 || !(owner.timestampPeriodNanoseconds > 0))
		{ result.reason = "The selected native queue has no qualified timestamp period/valid bits."; return result; }
		if(vkGetFenceStatus(device, submission.fence) != VK_SUCCESS) { result.reason = "The actual borrowing submission fence is not complete."; return result; }
		struct Query { std::uint64_t ticks, available; }; Query queries[2]{};
		const auto status = vkGetQueryPoolResults(device, pool, owner.firstQuery, 2, sizeof(queries), queries, sizeof(Query),
			VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
		if(status != VK_SUCCESS || !queries[0].available || !queries[1].available || owner.overwritten.load(std::memory_order_acquire))
		{ result.reason = "Exact completed query data is unavailable or its pair was reassigned."; return result; }
		result.beginTick = queries[0].ticks; result.endTick = queries[1].ticks;
		const auto mask = owner.timestampValidBits == 64 ? UINT64_MAX : ((std::uint64_t{1} << owner.timestampValidBits) - 1);
		const auto delta = (result.endTick - result.beginTick) & mask;
		result.milliseconds = static_cast<double>(delta) * owner.timestampPeriodNanoseconds / 1000000.0;
		result.measured = delta != 0 && result.milliseconds > 0 && std::isfinite(result.milliseconds);
		if(!result.measured) result.reason = "Native ticks did not produce a positive finite duration.";
		return result;
	}
}
