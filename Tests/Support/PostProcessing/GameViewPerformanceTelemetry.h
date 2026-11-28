// Opt-in native-view measurements. No allocation size or GPU duration is inferred.
#pragma once
#include "FrameColorReadback.h"
#include <vk_mem_alloc.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace TerraEngine::TestSupport
{
	struct GameViewPerformanceAllocation
	{
		std::string name, aliasOf, missingReason;
		std::uint64_t image = 0, buffer = 0, allocation = 0, bytes = 0;
		bool measured = false, counted = false;
	};
	struct GameViewPerformanceRecording
	{
		std::uint64_t frameId = 0, backendFrameSerial = 0, renderer = 0, backend = 0, settingsRevision = 0;
		std::uint32_t publicationIndex = 0, frameSlot = 0, outputWidth = 0, outputHeight = 0;
		VkDevice device = VK_NULL_HANDLE;
		VkQueryPool queryPool = VK_NULL_HANDLE;
		VkCommandBuffer command = VK_NULL_HANDLE;
		std::uint64_t poolGeneration = 0;
		std::uint32_t firstQuery = 0, timestampValidBits = 0;
		float timestampPeriodNanoseconds = 0;
		std::atomic<bool> overwritten{false};
		bool cpuMeasured = false, rateWitness = false;
		double cpuPrimaryPreCopyMilliseconds = 0;
		std::vector<GameViewPerformanceAllocation> allocations;
		std::vector<std::string> missingCategories;
		std::uint64_t knownAllocatedBytes = 0;
	};
	struct GameViewPerformanceGpuTiming
	{
		std::shared_ptr<const GameViewPerformanceRecording> owner;
		FrameColorSubmission completedSubmission;
		bool measured = false;
		std::uint64_t beginTick = 0, endTick = 0;
		double milliseconds = 0;
		std::string reason;
	};
	// Called for EVERY existing query-pair reset during explicit matrix opt-in.
	// A later camera/reset invalidates the previous borrowed owner without
	// changing the ordinary profiler or allocating another Vulkan query pool.
	void ClaimGameViewPerformanceQuery(VkDevice device, VkQueryPool pool, std::uint64_t generation,
		std::uint32_t firstQuery, const std::shared_ptr<GameViewPerformanceRecording>& owner);
	void AddGameViewPerformanceAllocation(GameViewPerformanceRecording& owner, VmaAllocator allocator,
		std::string name, VkImage image, VmaAllocation allocation);
	void AddGameViewPerformanceBufferAllocation(GameViewPerformanceRecording& owner, VmaAllocator allocator,
		std::string name, VkBuffer buffer, VmaAllocation allocation);
	// Parent calls only after its real readback fence completed. A normal query
	// resolver may read first: vkGetQueryPoolResults does not consume query data.
	GameViewPerformanceGpuTiming ReadMatchedGameViewGpuTiming(
		std::shared_ptr<const GameViewPerformanceRecording> recording,
		VkDevice liveDevice, VkQueryPool livePool, std::uint64_t livePoolGeneration,
		std::uint64_t liveRenderer, std::uint64_t liveBackend, const FrameColorSubmission& completedSubmission);
}
