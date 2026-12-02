// Scratch dedicated water raster owner. Prepare never submits or advances history.
#pragma once
#include "Renderer/Frame/WaterViewPreparation.h"
#include "Water/WaterTypes.h"
#include "Water/WaterAppearanceSettings.h"
#include "WaterShaderAbi.h"
#include "VulkanWaterOceanShape.h"
namespace TerraEngine::Renderer { struct OceanPreparedView; }
#include <memory>
#include <optional>
#include <array>
#include <span>
#include <string>
#include <vk_mem_alloc.h>
#include <volk.h>

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
namespace TerraEngine::TestSupport { class GameViewRateWitnessGpu; namespace WaterVisible { struct NativeStage; } }
#endif
namespace TerraEngine::Renderer::Vulkan
{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	// This ledger covers only allocation-capable entrypoints/owners in this
	// module. Read at a protected quiescent boundary; fields are not a coherent
	// transaction during concurrent preparation. Counters never reset per frame.
	enum class WaterPassPrepareKind : std::uint8_t { SurfacePipeline,OpticsPipeline,OpticsResources,SurfaceFrame,MotionPipeline,VolumePipeline,VolumeFrame,Count };
	enum class WaterPassOwnerKind : std::uint8_t { SurfacePipeline,OpticsPipeline,OpticsResources,SurfaceFrame,VolumeBoundary,VolumePipeline,VolumeFrame,Count };
	struct WaterPassActivitySnapshot
	{
		std::array<std::uint64_t,static_cast<std::size_t>(WaterPassPrepareKind::Count)> prepareCalls{};
		std::array<std::uint64_t,static_cast<std::size_t>(WaterPassOwnerKind::Count)> liveOwners{};
		std::uint64_t meshCommandsIssued=0,computeCommandsIssued=0;
		// Actual receiver-normal image creation/lease events; no fence completion
		// is inferred from these counters. The frame ledger still owns that proof.
		std::uint64_t receiverNormalAllocations=0,receiverNormalReuses=0,receiverNormalFallbacks=0,receiverNormalLiveImages=0;
	};
	// Positive prepares are attempts, not successful allocations; issued commands
	// are recording facts, not accepted submissions or GPU completion. A fresh
	// process with all prepare counts zero has never entered this module's native
	// resource factories. It says nothing about other Water GPU modules.
	WaterPassActivitySnapshot ReadWaterPassActivity() noexcept;
#endif
	enum class WaterIdentityMode : std::uint8_t
	{
		ColorOnlyUnselectable,
		RequireTypedWater
	};
	struct WaterFrameToken
	{
		std::uint64_t frameId = 0, rendererGeneration = 0, backendGeneration = 0, viewId = 0,
					  targetGeneration = 0;
		std::uint64_t publicationRevision = 0, waterEpoch = 0, waterTick = 0;
		std::uint32_t frameSlot = 0;
		bool operator==(const WaterFrameToken&) const = default;
	};
	struct WaterAppearance
	{
		WaterDraft::Float4 scatterAndOpacity{}, absorptionAndIor{};
	};
	// Retained geometry facts for this exact upload. Only the native ledger may
	// supply its owner to Pair after accepted submission; preparation alone is
	// never previous-history proof. Never infer rows from all simulation bodies.
	struct WaterSpillGeometry;
	struct WaterSpillViewKey;
	struct WaterRenderedSurfaceRow
	{
		std::shared_ptr<const Water::WaterPreparedBody> body;
		std::shared_ptr<const Water::WaterRippleMesh> mesh;
		std::shared_ptr<const Water::WaterRippleFrame> frame;
		bool displaced=false;
		std::shared_ptr<const OceanPreparedView> oceanGeometry;
		// Real appended spill mesh in the same retained primitive namespace.
		std::shared_ptr<const WaterSpillGeometry> spillGeometry;
	};
	struct WaterUploadRequest
	{
		Water::WaterPublication publication;
		std::span<const WaterViewPatch> patches;
		WaterDraft::WaterViewGpu view{};
		WaterFrameToken token{};
		Scene::WorldPosition currentReference{}, previousReference{};
		// This must come from the actual previous accepted native view, never
		// automatically from the latest simulation's logical previous state.
		std::shared_ptr<const Water::WaterSurfaceState> previousRenderedWater;
		std::uint64_t previousAcceptedNativeFrameId = 0;
		std::vector<WaterRenderedSurfaceRow> previousRenderedRows;
		std::span<const WaterDraft::UInt4> nativeIdentities;
		std::span<const WaterAppearance> appearance;
		WaterIdentityMode identityMode = WaterIdentityMode::RequireTypedWater;
		std::uint32_t maximumTriangles = 1'048'576;
		// Opt-in only after a compatible spill pipeline can be prepared.
		std::shared_ptr<const WaterSpillViewKey> spillView;
	};
	struct WaterSurfaceUpload
	{
		Scene::WorldPosition currentReference{};
		Water::WaterPublication publication;
		std::shared_ptr<const Water::WaterSurfaceState> previousRenderedWater;
		WaterDraft::WaterViewGpu view{};
		WaterFrameToken token{};
		WaterIdentityMode identityMode = WaterIdentityMode::RequireTypedWater;
		std::vector<WaterDraft::WaterVertexGpu> vertices;

		std::vector<WaterDraft::WaterTriangleGpu> triangles;
		std::vector<WaterDraft::WaterBodyGpu> bodies;
		// Optional source-local optical grids. Indexed by the compact body row.
		// The same immutable words feed surface color and temporal coverage.
		std::vector<std::uint32_t> foamGridWords;
		// Exact source for each compact GPU row, including coincident bodies.
		std::vector<std::shared_ptr<const Water::WaterPreparedBody>> preparedBodyRows;
		std::vector<WaterRenderedSurfaceRow> renderedRows;
		// Empty on the unchanged base path; otherwise exactly one16B record per vertex.
		std::vector<WaterDraft::Float4> spillNormals;
		std::shared_ptr<const WaterSurfaceUpload> spillBase;
	};
	// Worker-safe pure preparation from sealed inputs. No live scene traversal.
	std::shared_ptr<const WaterSurfaceUpload> PrepareWaterSurfaceUpload(
		const WaterUploadRequest&, std::string& reason);

	struct WaterBorrowedImage
	{
		VkImage image = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkFormat format = VK_FORMAT_UNDEFINED;
		VkExtent2D extent{};
		VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
		VkImageUsageFlags usage = 0;
		VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
		std::uint64_t producedFrameId = 0;
		std::uint64_t producedViewId = 0;
	};
	struct WaterRasterTarget
	{
		VkRenderPass renderPass = VK_NULL_HANDLE;
		WaterBorrowedImage color, identity, depth;
		// For 4x only, these are the exact owner's single-sample resolve outputs.
		// Opaque snapshots copy these before the Water pass overwrites them.
		WaterBorrowedImage resolvedColor, resolvedDepth;
		bool waterStaging = false;
		std::uint64_t rendererGeneration = 0, backendGeneration = 0, viewId = 0, targetGeneration = 0;
		std::shared_ptr<const void> owner;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// Set only by the exact Testing framebuffer factory, never a requested flag.
		bool visibleDepthNormalAttachments=false;
#endif
	};
	struct WaterOpticsPipeline;
	struct WaterSurfaceOpticsResources;
	struct WaterPipelineRequest
	{
		VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
		VkDevice device = VK_NULL_HANDLE;
		WaterRasterTarget target;
		std::span<const std::uint32_t> meshWords, fragmentWords;
		VkPipelineCache cache = VK_NULL_HANDLE;
		// Copy actual enabled device features from the protected Vulkan owner.
		// Physical support alone cannot establish a VkDevice feature was enabled.
		bool meshShaderEnabled = false, sampleRateShadingEnabled = false;
		OceanShapeMode oceanFamily=OceanShapeMode::LegacyFinite;
		bool opticsEnabled = false; // Exact active fragment/layout family, part of pipeline cache key.
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// Request and actual enabled-device proof are separate. Both are required
		// before the test-only fragment variant may borrow its private third set.
		bool rateWitnessRequested = false, rateWitnessDeviceEnabled = false;
		bool visibleDepthNormalRequested = false;
#endif
		bool spillNormals = false; // Exact optional b4 mesh descriptor/shader family.
	};
	struct MotionRasterTargets;
	struct MotionRasterPipeline;
	struct WaterPassPipeline;
	struct WaterFrameResources;
	struct WaterStagingResources;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	struct WaterVisiblePipelineSource
	{
		std::shared_ptr<const WaterPassPipeline> owner;
		WaterPipelineRequest configuration;
	};
	bool QualifiesWaterVisibleDepthNormalShader(std::span<const std::uint32_t>,VkSampleCountFlagBits)noexcept;
	std::optional<WaterVisiblePipelineSource> ReadWaterVisiblePipelineSource(std::shared_ptr<const WaterPassPipeline>)noexcept;
	// Borrow existing immutable snapshots/native attachments; allocate no second opaque copy.
	std::shared_ptr<WaterStagingResources> PrepareWaterVisibleStaging(VkPhysicalDevice,VkDevice,VmaAllocator,
		std::shared_ptr<const WaterStagingResources>,const std::array<WaterBorrowedImage,3>&,
		std::shared_ptr<const void> attachmentOwner,std::string&reason);

	void AttachWaterVisibleStage(WaterFrameResources&,std::shared_ptr<TestSupport::WaterVisible::NativeStage>)noexcept;
	std::shared_ptr<TestSupport::WaterVisible::NativeStage> ReadWaterVisibleStage(const WaterFrameResources&)noexcept;

#endif

	struct WaterHistoryBorrowedBuffer {VkBuffer buffer=VK_NULL_HANDLE;VkDeviceSize bytes=0,offset=0;};
	struct WaterHistorySourceBuffers
	{
		std::shared_ptr<const WaterFrameResources> owner;
		std::shared_ptr<const WaterSurfaceUpload> upload;
		WaterRasterTarget target;
		std::array<WaterHistoryBorrowedBuffer,4> buffers{};
		WaterHistoryBorrowedBuffer foamGrid;
	};
	// Actual immutable GPU storage only; this does not certify submission. The
	// native history ledger must independently supply an accepted source owner.
	WaterHistorySourceBuffers ReadWaterHistorySourceBuffers(std::shared_ptr<const WaterFrameResources>) noexcept;

	struct WaterImageState
	{
		VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
		VkPipelineStageFlags stages = 0;
		VkAccessFlags access = 0;
	};
	struct WaterOpaqueInputs
	{
		WaterBorrowedImage color, depth;
		std::shared_ptr<const WaterStagingResources> owner;
		VkCommandBuffer recordedCommand = VK_NULL_HANDLE;
		WaterFrameToken token{};
	};
	struct WaterResolvedOpaqueState
	{
		WaterImageState color, depth;
		WaterFrameToken token{};
		VkCommandBuffer recordedCommand = VK_NULL_HANDLE;
		// Copied only after opaque Hi-Z/depth consumers were actually recorded.
		// The Water stage never regenerates opaque Hi-Z from Water-modified depth.
		bool opaqueDepthConsumersRecorded = false;
	};
	// Native1x/4x staging: own the exact LOAD pass/framebuffer and two immutable
	// opaque snapshots. The parent target ledger retains borrowed output images.
	std::shared_ptr<WaterStagingResources> PrepareWaterStaging(VkPhysicalDevice, VkDevice, VmaAllocator,
		const WaterRasterTarget& borrowedTarget, std::string& reason);
	WaterRasterTarget ReadWaterRasterTarget(std::shared_ptr<const WaterStagingResources>);
	bool RecordWaterOpaqueInputs(VkCommandBuffer, std::shared_ptr<const WaterStagingResources>,
		const WaterFrameToken&, WaterImageState color, WaterImageState identity, WaterImageState depth,
		WaterOpaqueInputs&, const WaterResolvedOpaqueState* resolved = nullptr) noexcept;
	bool BeginWaterSurfacePass(VkCommandBuffer, const WaterStagingResources&) noexcept;
	void EndWaterSurfacePass(VkCommandBuffer) noexcept;
	// Cache this owner by actual render-pass/format/sample/target compatibility.
	std::shared_ptr<WaterPassPipeline> PrepareWaterPassPipeline(
		const WaterPipelineRequest&, std::string& reason);
	// Each returned owner is immutable: retain through the actual command/fence.
	// The caller may prepare another frame/slot without rewriting these buffers.
	std::shared_ptr<WaterFrameResources> PrepareWaterFrameResources(VmaAllocator,
		std::shared_ptr<WaterPassPipeline>, std::shared_ptr<const WaterSurfaceUpload>,
		const WaterBorrowedImage& opaqueColor, const WaterBorrowedImage& opaqueDepth,
		std::shared_ptr<const void> opaqueOwner, std::string& reason,
		std::shared_ptr<MotionRasterPipeline> motion = {},
		std::shared_ptr<const WaterSurfaceOpticsResources> optics = {}

	);
	// Uses the same mesh, private descriptor definitions, and fixed sample-zero
	// equal-depth contract as ordinary native motion. Preparation submits nothing.
	std::shared_ptr<MotionRasterPipeline> PrepareWaterMotionPipeline(
		const std::shared_ptr<WaterPassPipeline>&, std::shared_ptr<const MotionRasterTargets>,
		std::span<const std::uint32_t> mesh, std::span<const std::uint32_t> fragment, std::string& reason);
	std::shared_ptr<const WaterSurfaceUpload> ReadWaterFrameUpload(const WaterFrameResources&) noexcept;
	// A previously accepted command owner is supplied by the native target
	// ledger; this helper checks its exact frame/view/publication before pairing.
	bool PairWaterPreviousAccepted(const WaterSurfaceUpload&, std::uint64_t expectedPreviousFrame,
		WaterUploadRequest&) noexcept;
	#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	// Pure bytecode qualification; no shader module/device/submission is created.
	bool QualifiesWaterRateWitnessShader(std::span<const std::uint32_t>) noexcept;
#endif
	struct WaterRecordedUse
	{
		std::shared_ptr<const WaterFrameResources> owner;
		VkCommandBuffer command = VK_NULL_HANDLE;
		WaterFrameToken token{};
		std::uint32_t meshDispatches = 0, triangles = 0;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		bool rateWitnessRecorded = false; // Actual surface descriptor bind/draw only.
#endif
		WaterIdentityMode identityMode = WaterIdentityMode::RequireTypedWater;
	};
	bool RecordWaterMotionInsidePass(VkCommandBuffer, std::shared_ptr<const WaterFrameResources>,
		const WaterFrameToken&, WaterRecordedUse&) noexcept;
	// Call inside the exact compatible LOAD water pass, after opaque snapshots
	// were transitioned to read-only. Receipt means recorded, never submitted.
	bool RecordWaterSurfaceInsidePass(VkCommandBuffer, std::shared_ptr<const WaterFrameResources>,
		const WaterFrameToken&, WaterRecordedUse&) noexcept;
	// Copied authored values. The scene registrar owns serialization/transactions;
	// native preparation only validates and consumes this immutable value.
	using WaterOpticsControls = Water::WaterAppearanceSettings;
	bool ValidateWaterOpticsControls(const WaterOpticsControls&,std::string& reason) noexcept;
	// Actual captured lighting only; hasContribution=false yields zero sky on a miss.
	struct WaterOpticsLighting
	{
		glm::vec3 cameraLocal{},incomingSunDirection{0,-1,0},sunRadiance{};
		glm::vec3 horizon{},zenith{},ground{},skySunDirection{0,1,0};
		float sunStrength=0,skyIntensity=0,skyExposure=0,skyRotationRadians=0;
		bool skyContribution=false,forceBlackSky=false;
		WaterBorrowedImage environment;VkSampler environmentSampler=VK_NULL_HANDLE;
		std::shared_ptr<const void> environmentOwner;
		float maximumRayMetres=100;
		std::uint32_t reflectionSteps=24,refractionSteps=24;
	};
	struct WaterSurfaceOpticsRequest
	{
		OceanShapeMode oceanFamily=OceanShapeMode::LegacyFinite;
		std::shared_ptr<const WaterSurfaceUpload> upload;
		std::vector<WaterOpticsControls> controls;
		WaterOpticsLighting lighting;
		WaterBorrowedImage opaqueColor,opaqueDepth;
		std::shared_ptr<const void> opaqueOwner;
	};
	// Persistent compute layouts/pipeline; per-frame normal-image leases and
	// immutable optical controls stay retained through the native fence. Image
	// backing can be reused only after every older frame borrower releases it.
	std::shared_ptr<WaterOpticsPipeline> PrepareWaterOpticsPipeline(VkPhysicalDevice,VkDevice,
		std::span<const std::uint32_t> receiverNormalWords,std::string& reason);
	std::shared_ptr<WaterSurfaceOpticsResources> PrepareWaterSurfaceOptics(VmaAllocator,
		std::shared_ptr<WaterOpticsPipeline>,const WaterSurfaceOpticsRequest&,std::string& reason);
	std::span<const std::shared_ptr<const OceanNativeShape>> ReadWaterOceanOpticalAdmissions(const WaterSurfaceOpticsResources&) noexcept;
	bool RecordWaterOpticsPreparation(VkCommandBuffer,std::shared_ptr<const WaterSurfaceOpticsResources>,
		const WaterFrameToken&) noexcept;
	struct WaterVolumePipelineRequest
	{
		OceanShapeMode oceanFamily=OceanShapeMode::LegacyFinite;
		bool volumeRequired=false,sampleRateShadingEnabled=false,meshShaderEnabled=false,independentBlendEnabled=false;
		VkPhysicalDevice physicalDevice=VK_NULL_HANDLE;VkDevice device=VK_NULL_HANDLE;
		WaterRasterTarget target; // Owns exact native color/identity/depth(+4x color resolve).
		std::span<const std::uint32_t> meshWords,multiplyWords,scatterWords;
	};
	struct WaterVolumePipeline;
	struct WaterVolumeFrame;
	struct WaterVolumeFrameRequest
	{
		std::shared_ptr<const OceanWaveProvenance> oceanWaves;
		WaterFrameToken token;
		std::shared_ptr<const Water::WaterSurfaceState> publication;
		// Empty means proven dry/outside: no frame resources or native commands.
		std::shared_ptr<const Water::WaterPreparedBody> classifiedBody;
		Scene::WorldPosition currentReference{},cameraPosition{},surfacePositionAtCamera{};
		glm::vec3 surfaceNormalAtCamera{0,1,0};
		WaterDraft::Matrix4 inverseRasterViewProjection{};
		WaterOpticsControls optics;
		float waterlineTransitionMetres=0.05f;
	};
	// Prepare target-compatible state once, immutable camera/body buffers per frame.
	// Neither function submits, waits, publishes classification, or changes history.
	std::shared_ptr<WaterVolumePipeline> PrepareWaterVolumePipeline(const WaterVolumePipelineRequest&,std::string& reason);
	std::shared_ptr<WaterVolumeFrame> PrepareWaterVolumeFrame(VmaAllocator,std::shared_ptr<WaterVolumePipeline>,
		const WaterVolumeFrameRequest&,std::string& reason);
	// Borrowed exact token; the opaque frame remains retained by the native ledger.
	const WaterFrameToken& ReadWaterVolumeFrameToken(const WaterVolumeFrame&) noexcept;
	struct WaterVolumeRecordedUse
	{
		std::shared_ptr<const WaterVolumeFrame> owner;WaterFrameToken token;VkCommandBuffer command=VK_NULL_HANDLE;
		WaterImageState color,identity,depth,resolvedColor;std::uint32_t fullscreenDraws=0;
	};
	// Outside passes, before mesh Water; per-sample depth stays read-only while
	// two RGB blend draws preserve existing opaque color/identity/depth samples.
	bool RecordWaterVolumePass(VkCommandBuffer,std::shared_ptr<const WaterVolumeFrame>,const WaterFrameToken&,
		WaterImageState color,WaterImageState identity,WaterImageState depth,bool surfaceLoadFollows,WaterVolumeRecordedUse&) noexcept;

} // namespace TerraEngine::Renderer::Vulkan
