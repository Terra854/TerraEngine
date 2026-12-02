// Testing-only sparse original-draw stage. The caller supplies copied native facts,
// never camera/object state guessed from a client observation.
#pragma once
#include "WaterVisibleDepthNormalWitness.h"
#include "Renderer/RHI/Vulkan/VulkanWaterEffects.h"
namespace TerraEngine::TestSupport::WaterVisible
{
	struct FrozenScope;
	struct NativeRequest
	{
		Request observer;
		std::shared_ptr<const Renderer::Vulkan::WaterStagingResources> originalStaging;
		std::shared_ptr<const Renderer::Vulkan::WaterPassPipeline> originalPipeline;
		std::span<const std::uint32_t> wrapperWords;
		// These must be derived from the protected actual view, not requested capture metadata.
		bool ordinarySceneView=false, dedicatedCapture=false, allowFourSamples=false;
		bool ordinaryGameView=false;
		// Optional actual source packet for the separately commissioned 1x
		// optical observer. It is recorded later in the original LOAD pass.
		std::shared_ptr<const Renderer::Vulkan::WaterEffectFrame> sourceFrame;
	};
	struct NativeStage
	{
		std::shared_ptr<Owner> observer;
		std::shared_ptr<Renderer::Vulkan::WaterStagingResources> staging;
		std::shared_ptr<Renderer::Vulkan::WaterPassPipeline> pipeline;
		Renderer::Vulkan::WaterVisiblePipelineSource originalPipeline;
		std::shared_ptr<const Renderer::Vulkan::WaterSurfaceUpload> upload;
		// Fence correlation is recorded only by the real target-use completion owner.
		std::optional<Submission> submission;
		std::shared_ptr<const FrozenScope> frozenScope;
		bool frozenReported=false;
		std::string meshSha256,fragmentSha256,wrapperSha256,collectorSha256;
		std::shared_ptr<const Renderer::Vulkan::WaterEffectFrame> sourceFrame;
		std::optional<Renderer::Vulkan::WaterEffectRecordedUse> sourceRecorded;
	};
	// Checks actual immutable source/publication/view provenance, never a client
	// scene label. No Vulkan operation occurs in this qualification helper.
	bool QualifiesSourceObservation(const NativeRequest&,std::string&) noexcept;
	bool RecordSourceNative(const std::shared_ptr<NativeStage>&,
		const Renderer::Vulkan::WaterEffectRecordedUse&,std::string&) noexcept;
	// Unsupported/no-surface contexts return no stage. Continue the ordinary Water
	// draw and archive Unverified; never replace it with a separate witness draw.
	std::shared_ptr<NativeStage> PrepareNativeStage(const NativeRequest&,std::string&);
	bool BeginNative(VkCommandBuffer,const std::shared_ptr<NativeStage>&,std::string&);
	bool EndNative(VkCommandBuffer,const std::shared_ptr<NativeStage>&,
		const Renderer::Vulkan::WaterRecordedUse&,ImageState depth,ImageState identity,std::string&);
	bool CoverNative(const std::shared_ptr<NativeStage>&,VkCommandBuffer,VkFence,std::uint64_t,std::string&);
	std::shared_ptr<const Observation> CompleteNative(const std::shared_ptr<NativeStage>&,
		VkFence,std::uint64_t,std::string&);
}
