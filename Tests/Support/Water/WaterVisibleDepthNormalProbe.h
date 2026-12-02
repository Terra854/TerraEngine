// Testing-only original-pass adapter. No fake draw or separate camera capture.
#pragma once
#include "WaterVisibleDepthNormalScope.h"
namespace TerraEngine::TestSupport::WaterVisible
{
	bool ProbeRequested() noexcept;
	bool SourceProbeRequested() noexcept;
	struct ProbeInput
	{
		ScopeContext context;
		bool sourceDemand=false,spillDemand=false,temporal=false,scaled=false;
	};
	// Returns a fully allocated alternate tuple before any witness command.
	// Unsupported/missing scopes return null and leave ordinary rendering intact.
	std::shared_ptr<NativeStage> PrepareProbe(ProbeInput,std::string& reason) noexcept;
	void CoverProbe(const Renderer::Vulkan::WaterFrameResources&,VkCommandBuffer,VkFence,std::uint64_t) noexcept;
	void CompleteProbe(const Renderer::Vulkan::WaterFrameResources&,VkFence,std::uint64_t) noexcept;
}
