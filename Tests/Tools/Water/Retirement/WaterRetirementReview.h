// Testing-only copied observations. No native owner, gate or acknowledgement is
// modified by this inspection. Link only into a standalone native fixture.
#pragma once
#include <volk.h>
#include "Renderer/RHI/Vulkan/VulkanContext.h"
#include <string>
#include <vector>

namespace TerraEngine::TestSupport::WaterRetirement
{
	struct OffscreenRow
	{
		VkImage image = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		std::uint64_t generation = 0, replacementGeneration = 0;
		std::uint64_t retireAfterSerial = 0, completedEditorSerial = 0;
		bool editorHeld = false, serialHeld = false;
		bool colorReadbackHeld = false, identityReadbackHeld = false;
		bool postProcessOwnersPresent = false;
	};
	struct WaterTargetRow
	{
		VkImage borrowedOffscreenImage = VK_NULL_HANDLE;
		std::uint64_t waterTargetGeneration = 0;
		std::uint64_t acceptedSourceGeneration = 0, acceptedFrameId = 0;
		std::uint64_t acceptedRenderer = 0, acceptedBackend = 0, acceptedView = 0;
		std::uint64_t publicationRevision = 0, waterEpoch = 0, waterTick = 0;
		bool retired = false;
	};
	struct ReadbackRow
	{
		std::string operationId;
		VkImage sourceImage = VK_NULL_HANDLE;
		VkFence fence = VK_NULL_HANDLE;
		std::int32_t observedFenceResult = VK_NOT_READY;
		bool sourceHeld = false;
		Renderer::Vulkan::ReadbackNativeState nativeState = Renderer::Vulkan::ReadbackNativeState::Prepared;
	};
	struct Snapshot
	{
		VkImage sceneImage = VK_NULL_HANDLE;
		std::uint64_t sceneGeneration = 0;
		std::uint64_t rendererGeneration = 0, backendGeneration = 0;
		std::vector<OffscreenRow> offscreen;
		std::vector<WaterTargetRow> waterTargets;
		std::vector<ReadbackRow> readbacks;
	};
	Snapshot Read(VulkanContext& context);
}
