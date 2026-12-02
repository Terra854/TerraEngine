// Test-only bridge from the real water command and target ledger to the
// bounded multisample identity observer.
#pragma once
#include "WaterEdgeWitness.h"

namespace TerraEngine::TestSupport::WaterEdge
{
	// Set the optional sampled HDR usage only for an opted-in Testing run.
	bool ProbeRequested() noexcept;
	void RecordProbe(VkPhysicalDevice, VkDevice, VmaAllocator, VkCommandBuffer,
		const Renderer::Vulkan::WaterFrameResources&,
		std::shared_ptr<const Renderer::Vulkan::IndexedMsaa4Resources>, std::uint64_t coverageGeneration) noexcept;
	bool HasRecordedProbe(const Renderer::Vulkan::WaterFrameResources&) noexcept;
	void CoverProbe(const Renderer::Vulkan::WaterFrameResources&, VkCommandBuffer, VkFence, std::uint64_t useEpoch) noexcept;
	void CompleteProbe(const Renderer::Vulkan::WaterFrameResources&, VkFence, std::uint64_t useEpoch) noexcept;
}
