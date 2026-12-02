// Opt-in Testing evidence only: copied preparation facts join actual command,
// queue-present and fence boundaries. This is not a display timestamp producer.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <volk.h>
#include "Utilities/UUID.h"
struct SceneDocument;
namespace TerraEngine::Renderer { struct RenderFramePublication; }
namespace TerraEngine::TestSupport::WaterPerformance
{
	struct SceneFacts
	{
		bool available=false, declarationsComplete=false;
		std::uint64_t sceneGeneration=0;
		std::string actualSourcePath;
		std::filesystem::path sceneRoot;
		std::shared_ptr<const std::uint8_t> documentIdentity;
		std::vector<UUID> geometryAssets, waterDepthAssets;
	};
	// Caller owns the protected loaded-document read boundary. The returned
	// value owns no live SceneDocument pointer and is reusable for this identity.
	std::shared_ptr<const SceneFacts> CaptureScene(const SceneDocument&,const std::filesystem::path& sceneRoot,
		std::uint64_t sceneGeneration);
	struct ProviderFacts
	{
		bool available=false, admitting=false;
		std::uint64_t requestEpoch=0,pendingAssetRequests=0,physicalAssetTasks=0;
	};
	struct Candidate
	{
		std::shared_ptr<const Renderer::RenderFramePublication> publication;
		std::shared_ptr<const SceneFacts> scene;
		std::uint32_t presentationIndex=0;
		ProviderFacts provider;
		// Qualified by actual protected native preparation, not by empty queues.
		// Additional dependencies include shader/texture closure and demanded
		// ShoreDepth/Wave owners absent from resourcePreparation's direct table.
		bool nativePreparationAvailable=false;
		bool additionalDependenciesQualified=false,pipelinesQualified=false,topologyQualified=false;
		std::uint64_t pendingGpuUploads=0,pendingPipelines=0;
		std::uint64_t nativeDependencyGeneration=0,nativePipelineGeneration=0;
		std::uint64_t expectedDrawCount=0,actualPreparedDrawCount=0;
		std::uint64_t preparedPacketCount=0,recordedMeshPacketCount=0;
		bool allPreparedPacketsUseMesh=false;
		std::uint64_t view=0,settingsRevision=0,sourceTarget=0,presentationTarget=0;
		std::uint64_t rasterTarget=0;
		std::uint32_t width=0,height=0,aaMode=0,upscalingMode=0;
		bool opaqueRateAttachment=false,waterEnabled=false,waterRecorded=false,directToPresentation=false;
		bool forcedHdrDiagnostic=false;
		// Existing aggregate post-chain query (raw preserve through composite),
		// independent of the Water surface range and exact native frame fence.
		bool postProcessAggregateRecorded=false;
		std::uint64_t postProcessTimingTarget=0,postProcessTimingView=0,postProcessTimingViewLifetime=0;
		std::uint64_t postProcessTimingCommand=0,postProcessTimingQueryPool=0;
		std::uint64_t waterTriangles=0;
		// CPU time in the Water-only recording range, including inline upload
		// preparation. Empty bounds mean the range was never entered.
		std::uint64_t surfaceRecordCpuBeginQpc=0,surfaceRecordCpuEndQpc=0;
		// Existing full primary CPU duration plus exact driver-finalization clocks.
		float primaryCommandRecordingMilliseconds=0;
		std::uint64_t endCommandBufferBeginQpc=0,endCommandBufferEndQpc=0;
		// Exact stage boundaries inside the protected Water recording range.
		// Missing bounds mean the stage was not recorded in this view.
		std::array<std::uint64_t, 5> surfaceRecordCpuStagesQpc{};
		// The query range owns its own target and logical view, independently
		// of the camera source and the swapchain used by presentation.
		std::uint64_t waterTimingTargetGeneration=0,waterTimingView=0,waterTimingViewLifetime=0;
		std::uint64_t waterTimingCommand=0,waterTimingQueryPool=0;
		// Actual owners on this accepted view's active executable. Process
		// allocation history and cached/retired owners have separate evidence.
		bool waterTargetStaging=false,waterTargetEffects=false,waterTargetHistory=false;
	};
	bool Enabled() noexcept;
	// Same native QPC clock as the optional PresentMon raw-QPC capture.
	// A zero stamp denotes unavailable evidence on this platform.
	std::uint64_t ReadQpc() noexcept;
	// Same protected thread only: cache actual scene/provider facts immediately
	// before RenderFrame; Apply refuses any other publication pointer.
	void SetProtectedInputs(const std::shared_ptr<const Renderer::RenderFramePublication>&,
		const SceneDocument*,const std::filesystem::path& sceneRoot,ProviderFacts) noexcept;
	void ApplyProtectedInputs(Candidate&) noexcept;
	// Record only the completed candidate for a real command. Unsubmitted rows
	// may be discarded; no API here submits, waits, reads live ECS or allocates GPU.
	void Record(VkDevice,VkCommandBuffer,Candidate) noexcept;
	void Discard(VkDevice,std::span<const VkCommandBuffer>) noexcept;
	void Submitted(VkDevice,std::span<const VkCommandBuffer>,std::uint32_t frameSlot,VkFence,
		std::uint64_t queueSubmitBeginQpc=0,std::uint64_t queueSubmitEndQpc=0) noexcept;
	// Called after real accepted-submit ownership adoption, before presentation.
	// Only the exact already-submitted command/slot/fence row receives this stamp.
	void SubmissionAdopted(VkDevice,std::span<const VkCommandBuffer>,std::uint32_t frameSlot,VkFence,
		std::uint64_t postSubmitAdoptionEndQpc) noexcept;
	void Presented(VkDevice,std::uint64_t frame,std::uint64_t presentationTarget,VkResult,
		std::uint64_t presentBeginQpc,std::uint64_t presentEndQpc) noexcept;
	// Caller observed VK_SUCCESS from the wait-all over these exact fences.
	void Completed(VkDevice,std::span<const VkFence>,std::uint64_t liveRenderer,std::uint64_t liveBackend) noexcept;
	void Forget(VkDevice) noexcept;
}
#endif
