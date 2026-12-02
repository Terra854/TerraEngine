#pragma once
#include "WaterRetirementReview.h"
#include "Renderer/Graph/RenderFramePublication.h"

namespace TerraEngine::TestSupport::WaterRetirement
{
	enum class ReleaseOrder { ReadbackFirst, EditorFirst };
	struct MirrorReport
	{
		Snapshot initial, bothHeld, independentHeld, retired;
		Renderer::Vulkan::ReadbackLifetimeValidationSnapshot blockedReadback, retiredReadback;
		std::uint64_t oldSourceGeneration = 0, replacementSourceGeneration = 0;
		std::uint64_t sampledEditorSerial = 0;
		std::uint64_t finalOldImageUseSerial = 0, descriptorRetireAfterSerial = 0;
		WaterTargetRow actualWaterSource;
	};
	// Host owns initialized editor-mode Vulkan and real ImGui GLFW/Vulkan
	// backends. Both publications must be genuinely sealed Water Scene inputs,
	// prepared before the readback gate. This function never invents those inputs.
	MirrorReport Run(VulkanContext& context,
		std::shared_ptr<const Renderer::RenderFramePublication> source,
		std::uint32_t sourceIndex,
		std::shared_ptr<const Renderer::RenderFramePublication> replacement,
		std::uint32_t replacementIndex,
		std::string operationId, ReleaseOrder order);
}
