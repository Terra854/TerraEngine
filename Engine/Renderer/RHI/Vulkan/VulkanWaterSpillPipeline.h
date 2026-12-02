// Optional spill preparation never changes the accepted primary Water owner.
#pragma once
#include "WaterSpillGeometry.h"
namespace TerraEngine::Renderer::Vulkan
{
	[[nodiscard]] bool QualifiesWaterSpillMeshShader(std::span<const std::uint32_t>,bool enabled) noexcept;
	[[nodiscard]] bool QualifiesWaterSpillOpticalFragment(std::span<const std::uint32_t>) noexcept;
	[[nodiscard]] std::shared_ptr<const WaterSurfaceUpload> AppendWaterSpillUpload(std::shared_ptr<const WaterSurfaceUpload>,
		const WaterUploadRequest&,const WaterSpillViewKey&,std::string& reason);
	struct WaterSpillPipelineChoice
	{
		std::shared_ptr<WaterPassPipeline> pipeline;
		std::shared_ptr<const WaterSurfaceUpload> upload;
		bool spillsActive=false;
	};
	// Called before optics/motion/frame resources: failure selects the original
	// base pipeline and exact unmodified base upload as one atomic choice.
	[[nodiscard]] WaterSpillPipelineChoice PrepareOptionalWaterSpillPipeline(const WaterPipelineRequest&,
		std::shared_ptr<WaterPassPipeline> base,std::shared_ptr<const WaterSurfaceUpload>,
		std::span<const std::uint32_t> spillMesh,std::span<const std::uint32_t> spillFragment,std::string& reason);
}
