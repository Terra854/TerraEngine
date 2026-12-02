// Worker-safe immutable effect preparation and native mesh-only recording.
#pragma once
#include "VulkanWaterPass.h"
#include "Water/WaterSourceRuntime.h"
namespace TerraEngine::Renderer::Vulkan
{
	struct alignas(16) WaterEffectViewGpu
	{
		WaterDraft::Matrix4 currentRasterViewProjection;
		WaterDraft::Float4 cameraLocal, directionToLightIntensity, lightRadiance, ambientRadiance;
		WaterDraft::UInt4 extentAndCount, recordingTokens;
	};
	struct alignas(16) WaterEffectSegmentGpu
	{
		WaterDraft::Float4 tailRadius, headKind, colorOpacity, previousTail, previousHead;
		WaterDraft::UInt4 sourceFlags; // Row/sequence diagnostics, never a selectable body ID.
	};
	static_assert(sizeof(WaterEffectViewGpu) == 160 && offsetof(WaterEffectViewGpu, extentAndCount) == 128);
	static_assert(sizeof(WaterEffectSegmentGpu) == 96 && offsetof(WaterEffectSegmentGpu, sourceFlags) == 80);
	enum class WaterEffectReason
	{
		Ready,
		Empty,
		Invalid,
		Stale,
		Capacity,
		UnsafeLocalRange,
		HistoryUnavailable
	};
	struct WaterEffectSourceRow
	{
		std::size_t sourceRow = 0;
		std::shared_ptr<const Water::WaterSourceEmission> emission;
		Water::SourceTraversal::SegmentKey providerStep;
		Scene::WorldPosition head, tail;
		std::optional<std::size_t> impactIndex;
	};
	struct WaterEffectUpload
	{
		std::shared_ptr<const Water::WaterSourceFrameState> sources;
		Scene::WorldPosition reference;
		WaterFrameToken token;
		WaterEffectViewGpu view{};
		std::vector<WaterEffectSegmentGpu> segments;
		std::vector<WaterEffectSourceRow> sourceRows;
		// Simulation previousParcels is NOT proof of previously rendered geometry.
		// This draft never emits valid previous motion or reusable history.
		bool historyReuseAllowed = false;
		std::uint32_t unverifiedImpacts = 0;
	};
	struct WaterEffectUploadRequest
	{
		std::shared_ptr<const Water::WaterSourceFrameState> sources;
		Scene::WorldPosition reference;
		WaterFrameToken token;
		WaterEffectViewGpu view{};
		WaterDraft::Float4 colorOpacity{0.02f, 0.16f, 0.20f, 0.8f};
		std::uint32_t maximumSegments = 8192;
		bool historyReuseRequested = false;
	};
	struct WaterEffectUploadResult
	{
		WaterEffectReason reason = WaterEffectReason::Invalid;
		std::shared_ptr<const WaterEffectUpload> upload;
		std::string detail;
	};
	// Pure copied-input work; no ECS, provider query, or live physics access.
	WaterEffectUploadResult PrepareWaterEffectUpload(const WaterEffectUploadRequest &);
	enum class WaterEffectTemporalRoute
	{
		Unqualified,
		NonTemporal,
		QualifiedCurrentOnly
	};
	enum class WaterEffectGeometryKind : std::uint8_t {SourceStream,ContactObservation};
	struct WaterEffectPipelineRequest
	{
		VkPhysicalDevice physical{};
		VkDevice device{};
		WaterRasterTarget target;
		WaterEffectTemporalRoute temporalRoute = WaterEffectTemporalRoute::Unqualified;
		std::shared_ptr<const void> currentOnlyPreparedOwner; // Actual native prepared target, never a client boolean.
		std::uint64_t currentOnlyTargetGeneration = 0;
		std::uint32_t colorAttachmentCount = 0; // Copied from the actual normal LOAD pass factory.
		std::span<const std::uint32_t> meshWords, fragmentWords;
		bool meshShaderEnabled = false, independentBlendEnabled = false, sampleRateShadingEnabled = false;
		WaterEffectGeometryKind geometryKind=WaterEffectGeometryKind::SourceStream;
	};
	struct WaterContactEffectUpload;
	struct WaterEffectPipeline;
	struct WaterEffectFrame;
	std::shared_ptr<WaterEffectPipeline> PrepareWaterEffectPipeline(const WaterEffectPipelineRequest &, std::string &);
	std::shared_ptr<WaterEffectFrame> PrepareWaterEffectFrame(VmaAllocator, std::shared_ptr<const WaterEffectPipeline>,
															  std::shared_ptr<const WaterEffectUpload>, std::string &);
	// Alternative typed owner: no stream source rows or emissions are fabricated.
	std::shared_ptr<WaterEffectFrame> PrepareWaterEffectFrame(VmaAllocator,std::shared_ptr<const WaterEffectPipeline>,
		std::shared_ptr<const WaterContactEffectUpload>,std::string&);
	std::shared_ptr<const WaterContactEffectUpload> ReadWaterContactFrameUpload(const WaterEffectFrame&) noexcept;
	std::shared_ptr<const WaterEffectUpload> ReadWaterEffectFrameUpload(const WaterEffectFrame &) noexcept;
	struct WaterEffectRecordedUse
	{
		std::shared_ptr<const WaterEffectFrame> owner;
		VkCommandBuffer command{};
		WaterFrameToken token;
		std::uint32_t meshGroups = 0, triangles = 0;
	};
	// Inside the exact compatible LOAD pass, before its final resolve. The
	// command-use ledger must retain owner through the actual covering fence.
	bool RecordWaterEffectsInsidePass(VkCommandBuffer, std::shared_ptr<const WaterEffectFrame>, const WaterFrameToken &,
									  WaterEffectRecordedUse &) noexcept;
	bool RecordWaterContactEffectsInsidePass(VkCommandBuffer,std::shared_ptr<const WaterEffectFrame>,
		const WaterFrameToken&,WaterEffectRecordedUse&) noexcept;
} // namespace TerraEngine::Renderer::Vulkan
