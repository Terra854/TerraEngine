// VulkanContextImpl.h â€” Vulkan Backend Implementation Details
//
// Defines the private implementation state for the VulkanContext, encapsulating internal handles and caches.
// It includes definitions for descriptor layouts, pipeline keys, and frame-specific synchronization objects.
// This header serves as the internal bridge between the public VulkanContext API and the detailed Vulkan backend logic.

#pragma once

#include "VulkanContext.h"
#include "VulkanIndexedGeometry.h"
#include "VulkanReadbackLifecycle.h"
#include "VulkanCommonIncludes.h"
#include "VulkanHiZ.h"
#include "VulkanVRS.h"
#include "VulkanUploadPlanning.h"
#include "VulkanLightingUploadPlan.h"
#include "VulkanDescriptorPlanning.h"
#include "VulkanTextureDescriptorAdmission.h"
#include "VulkanHiZDescriptorPlan.h"
#include "VulkanTextureDescriptorRetirement.h"
#include "VulkanCommandRecording.h"
#include "VulkanVirtualGeometryExecutor.h"
#include "VulkanFrameDiagnostics.h"
#include "VulkanSamplerPolicy.h"
#include "Renderer/VirtualGeometry/Visibility/VirtualGeometryVisibility.h"
#include "Renderer/ShadowWorkPlan.h"
#include "VulkanShadowValidationReadback.h"
#include "VulkanLightingDepthEvidence.h"
#include "VulkanShadowPagePreparation.h"
#include "VulkanStaticShadowPolicy.h"
#include "VulkanPostProcessTargets.h"
#include "VulkanPostProcessLensHdr.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"

namespace TerraEngine::Renderer::GraphicsSettings { struct PostProcessColorSettings; }
namespace TerraEngine::Renderer::Vulkan {
	struct PostProcessLookupImages; struct ScreenSpaceRasterResources; struct IndexedMsaa4CreateInfo;
	struct PostProcessPassConfiguration;
	struct MotionRasterTargets;
	struct WaterImageState;
}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
namespace TerraEngine::TestSupport { struct GameViewGraphicsCaptureState; struct GameViewPerformanceRecording; class GameViewRateWitnessGpu; class GameViewHudRateWitness; }
namespace TerraEngine::TestSupport::WaterEventCoverage { struct AnchoredCapture; }
namespace TerraEngine::Renderer::Vulkan { struct TemporalBoundaryPair; struct TemporalPass; struct WaterHistoryRecordedUse; }
#endif
#include "Renderer/GraphicsSettings/PostProcessDiagnostics.h"

#include "Core/Logger/Logger.h"
#include "Window/WindowSystem.h"
#include "Resource/ResourceManager.h"
#include "Resource/VirtualGeometryPagePublication.h"
#include "Resource/ShaderCollection.h"
#include "File Formats/TerraEngineMeshFile.h"
#include "File Formats/TerraEngineMaterialFile.h"
#include "File Formats/TerraEngineTextureFile.h"
#include "File Formats/TerraEngineShaderFile.h"
#include "Scene/SceneManager.h"
#include "UI/UIRenderer.h"

#include <vector>
#include <set>
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <list>
#include <optional>
#include <map>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <limits>
#include <stdexcept>
#include <filesystem>
#include <string_view>
#include <chrono>
#include <compare>

inline const std::vector<const char*> validationLayers = {
	"VK_LAYER_KHRONOS_validation"
};

inline const std::vector<const char*> deviceExtensions = {
	VK_KHR_SWAPCHAIN_EXTENSION_NAME,
	VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
	VK_KHR_MAINTENANCE3_EXTENSION_NAME,
	VK_EXT_MESH_SHADER_EXTENSION_NAME,
	VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME
};

// Queue family indices used to set up graphics/present queues.

struct QueueFamilyIndices {
	std::optional<uint32_t> graphicsFamily;
	std::optional<uint32_t> presentFamily;


	bool isComplete() {
		return graphicsFamily.has_value() && presentFamily.has_value();
	}
};

// Swap chain capabilities returned by physical devices.

struct SwapChainSupportDetails {
	VkSurfaceCapabilitiesKHR capabilities{};
	std::vector<VkSurfaceFormatKHR> formats;
	std::vector<VkPresentModeKHR> presentModes;
	// A failed surface query must never be mistaken for an empty but usable
	// capability set by candidate construction.
	bool valid = false;
};

// GPU buffer wrapper that keeps the VMA allocation alongside the VkBuffer.

struct VulkanBuffer {
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
	VkDeviceSize size = 0U;
	// Host-visible frame-slot buffers stay mapped for their complete allocation
	// lifetime. This removes repeated VMA map/unmap bookkeeping from animation,
	// instance, and other per-frame uploads while explicit flushes still make
	// non-coherent memory visible to the GPU.
	void* mappedData = nullptr;
};

// Conventional graphics shaders read this one 64-byte record through global
// set-0/binding-9. meshDataIndex selects its bindless buffer and textureIndex
// selects one work-packet record, avoiding any change to the frozen mesh push
// constants while retaining immutable animation-generation identity.
struct alignas(16) VulkanGpuAnimationGraphicsRecord {
	std::uint32_t planGeneration = 0U;
	std::uint32_t rendererGeneration = 0U;
	std::uint32_t workPacketIndex = 0U;
	std::uint32_t generationRecordIndex = 0U;
	std::uint32_t paletteMatricesBindlessIndex = std::numeric_limits<std::uint32_t>::max();
	std::uint32_t morphOutputsBindlessIndex = std::numeric_limits<std::uint32_t>::max();
	std::uint64_t paletteOffsetBytes = 0U;
	// This remains the byte offset frozen in GpuAnimationWorkPacket, rather
	// than a float index, so native/HLSL addressing cannot drift.
	std::uint64_t morphOutputOffsetBytes = 0U;
	std::uint32_t jointCount = 0U;
	std::uint32_t morphCount = 0U;
	std::uint32_t paletteEntryCount = 0U;
	std::uint32_t flags = 0U;
	std::uint32_t stageMask = 0U;
	std::uint32_t validMarker = 0U;
};
static_assert(sizeof(VulkanGpuAnimationGraphicsRecord) == 64U,
	"Animation graphics bridge records must remain 64-byte shader ABI values.");

// GPU image wrapper for textures and attachments.

struct VulkanImage {
	VkImage image;
	VmaAllocation allocation;
	VkImageView view;
	VkSampler sampler;
	VkDeviceSize size = 0;
	std::uint32_t sourceMipCount = 1u;
	std::uint32_t residentMipCount = 1u;
	std::uint32_t residentMipOffset = 0u;
	// Retain the exact accepted texture bytes represented by this uploaded image.
	std::shared_ptr<const Texture> sourceOwner;
};

// Mesh buffers cached on the GPU.

struct VulkanMesh {
	// Exact immutable CPU owner and accepted publication qualify these buffers.
	// Reuploads get a new allocation generation; frame slots never change it.
	std::shared_ptr<const Mesh> sourceOwner;
	std::uint64_t cpuPublicationGeneration = 0U, allocationGeneration = 0U;
	VulkanBuffer meshShaderVertexBuffer;
	VulkanBuffer meshletVertexRemapBuffer;
	// Binding 6 always receives this buffer. Non-skinned meshes own one
	// zero-filled skinning record so statically used default shader layouts
	// never observe an unwritten storage-buffer descriptor.
	VulkanBuffer meshSkinningBuffer;
	// Target-major float4 position/normal/tangent deltas. Binding 7 always
	// receives this buffer, including its one-record zero fallback for meshes
	// without morph data, so reflected default layouts never bind VK_NULL_HANDLE.
	VulkanBuffer meshMorphDeltaBuffer;
	VulkanBuffer meshDecodeInfoBuffer;
	VulkanBuffer indexBuffer;
	// Compatibility mesh replay retains the validated CPU topology owner.
	// The packed meshlet buffers above supply all GPU geometry.
	std::shared_ptr<const TerraEngine::Renderer::Vulkan::IndexedCornerGeometry> indexedTopology;
	std::uint64_t indexedAllocationGeneration = 0;

	VulkanBuffer meshletBuffer;
	VulkanBuffer meshletSectionBuffer;
	VulkanBuffer meshletBoundsBuffer;
	uint32_t indexCount;
	VkIndexType indexType;
	uint32_t meshletCount;
	bool hasMeshletBounds = false;
	uint32_t bindlessIndex = 0xFFFFFFFFu;
	std::unordered_map<VkDescriptorSetLayout, VkDescriptorSet> descriptorSetsByLayout;
};

// Pipeline pairing with its layout to avoid redundant lookups.

enum class VulkanRasterRoute : std::uint32_t { MeshTasks, IndexedCorners };
struct VulkanRasterPipelineConfiguration
{
	VulkanRasterRoute route = VulkanRasterRoute::MeshTasks;
	VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
	// Only protected preparation creates the trusted Default VS+FS snapshot.
	std::shared_ptr<const ShaderCollection> preparedCollection;
	VkRenderPass qualifiedPass = VK_NULL_HANDLE;
	std::array<VkFormat, 3> attachmentFormats{};
	// A rate attachment changes the pass-compatible pipeline, even if all
	// three surface image formats and the coverage count remain unchanged.
	bool usesVrsAttachment = false;
	VkExtent2D shadingRateTexelSize{};
	std::uint64_t shadingRateProfileGeneration = 0;
	std::uint64_t physicalPassGeneration = 0;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	// Explicit fixture variant. Its fragment reads the actual hardware rate.
	bool rateWitnessRequested = false;
	std::uint64_t rateWitnessShaderGeneration = 0;
	std::shared_ptr<const std::vector<std::uint32_t>> rateWitnessFragment;
#endif
	// Only an explicitly registered screen MRT pass may own this immutable raw
	// fragment override. Its generation, not file size/hash, qualifies cache reuse.
	std::uint32_t screenSpaceMask = 0;
	std::uint64_t screenSpaceFragmentGeneration = 0;
	std::shared_ptr<const std::vector<std::uint32_t>> screenSpaceFragment;
	std::weak_ptr<const TerraEngine::Renderer::Vulkan::ScreenSpaceRasterResources> screenSpaceRaster;
};

struct IndexedRasterPassCompatibility
{
	VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
	VkFormat colorFormat = VK_FORMAT_UNDEFINED;
	VkFormat identityFormat = VK_FORMAT_UNDEFINED;
	VkFormat depthFormat = VK_FORMAT_UNDEFINED;
	bool usesVrsAttachment = false;
	VkExtent2D shadingRateTexelSize{};
	std::uint64_t shadingRateProfileGeneration = 0;
	std::uint64_t physicalPassGeneration = 0;
	std::uint32_t screenSpaceMask = 0;
	std::uint64_t screenSpaceFragmentGeneration = 0;
	std::shared_ptr<const std::vector<std::uint32_t>> screenSpaceFragment;
	std::weak_ptr<const TerraEngine::Renderer::Vulkan::ScreenSpaceRasterResources> screenSpaceRaster;
};

struct VulkanPipeline {
	VkPipeline pipeline;
	VulkanRasterRoute rasterRoute = VulkanRasterRoute::MeshTasks;
	VkSampleCountFlagBits rasterSamples = VK_SAMPLE_COUNT_1_BIT;
	// A depth-equal auxiliary pass must use the accepted surface winding.
	VkCullModeFlags rasterCullMode = VK_CULL_MODE_BACK_BIT;
	VkFrontFace rasterFrontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	std::shared_ptr<const ShaderCollection> sourceCollection;
	// Identity of the immutable collection actually used to build this pipeline.
	std::uint64_t collectionGeneration = 0;
	VkPipelineLayout layout;
	std::vector<VkDescriptorSetLayout> setLayouts;
	std::vector<std::vector<DescriptorBinding>> bindingsPerSet;
	std::vector<VkPushConstantRange> pushConstants;
	bool supportsDefaultPushConstants = false;
	VkShaderStageFlags defaultPushConstantStages = 0;
	bool hasTaskStage = false;
	// Records the actual two-target fragment/color-mask pipeline choice. Command
	// recording uses it as a bounded invariant before trusting typed picking.
	bool usesConventionalVisibilityIdentity = false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	bool usesRateWitness = false;
#endif
	std::uint32_t screenSpaceMask = 0;
	std::uint64_t screenSpaceFragmentGeneration = 0;
	std::shared_ptr<const std::vector<std::uint32_t>> screenSpaceFragment;
};

// Must match shader definition

struct alignas(16) MaterialData {
	glm::vec4 BaseColorFactor;
	glm::vec4 EmissiveFactor;
	glm::vec4 UVTransform; // xy = scale, zw = offset
	float MetallicFactor;
	float RoughnessFactor;
	float NormalScale;
	float OcclusionStrength;
	float AlphaCutoff;
	uint32_t AlphaMode;
	uint32_t ShadingModel;
	uint32_t Flags;
	uint32_t BaseColorTextureIndex;
	uint32_t NormalTextureIndex;
	uint32_t MaskTextureIndex;
	uint32_t OcclusionTextureIndex;
	uint32_t EmissiveTextureIndex;
	uint32_t ShadowBehavior;
	// DXC starts the following HLSL uint4 at byte 112. Default GLM vectors have
	// four-byte alignment, so reserve the eight bytes that HLSL inserts before
	// terrain fields instead of silently uploading every terrain value too early.
	std::array<std::uint32_t, 2u> TerrainAlignmentPadding{};
	// x=weight map, y=stable-layer-ID map, z=layer count, w=reserved.
	glm::uvec4 TerrainControl;
	std::array<glm::uvec4, 4u> TerrainLayerTextureIndices{};
	std::array<glm::uvec4, 4u> TerrainLayerStableIds{};
	std::array<glm::vec4, 16u> TerrainLayerBaseColorFactors{};
	std::array<glm::vec4, 16u> TerrainLayerUVTransforms{};
};

// These offsets are part of the StructuredBuffer ABI in Default.frag.hlsl.
// Compile-time checks make a future C++ or GLM layout change fail visibly.
static_assert(offsetof(MaterialData, TerrainControl) == 112u);
static_assert(offsetof(MaterialData, TerrainLayerTextureIndices) == 128u);
static_assert(offsetof(MaterialData, TerrainLayerStableIds) == 192u);
static_assert(offsetof(MaterialData, TerrainLayerBaseColorFactors) == 256u);
static_assert(offsetof(MaterialData, TerrainLayerUVTransforms) == 512u);
static_assert(sizeof(MaterialData) == 768u);


struct PipelineKey {
	struct StagePublication {
		ShaderStage stage = ShaderStage::Vertex;
		TerraEngine::UUID shaderId = TerraEngine::EMPTY_UUID;
		std::uint64_t generation = 0U;
		bool operator==(const StagePublication&) const = default;
	};
	TerraEngine::UUID shaderCollectionId;
	uint32_t materialFlags;
	VulkanRasterRoute rasterRoute = VulkanRasterRoute::MeshTasks;
	std::uint32_t rasterSamples = 1;
	std::array<std::uint32_t, 3> rasterAttachmentFormats{};
	bool usesVrsAttachment = false;
	std::uint32_t shadingRateTexelWidth = 0, shadingRateTexelHeight = 0;
	std::uint64_t shadingRateProfileGeneration = 0;
	std::uint64_t physicalPassGeneration = 0;
	std::uint32_t screenSpaceMask = 0;
	std::uint64_t screenSpaceFragmentGeneration = 0;
	std::uint64_t collectionGeneration = 0u;
	std::uint64_t shaderModuleGeneration = 0u;
	// Equality retains every exact ordered publication tuple. Hash collisions
	// may share a bucket but never authorize reuse of an older shader module.
	std::vector<StagePublication> stagePublications;
	std::uint32_t geometryAbiVersion = 0u;
	std::uint32_t geometryPolicy = 0u;
	// Only the default conventional surface pipeline can exchange its ordinary
	// fragment stage for the Vulkan-only identity-output variant.
	bool usesConventionalVisibilityIdentity = false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	std::uint64_t rateWitnessShaderGeneration = 0;
#endif

	bool operator==(const PipelineKey& other) const {
		return shaderCollectionId == other.shaderCollectionId
			&& materialFlags == other.materialFlags
			&& rasterRoute == other.rasterRoute && rasterSamples == other.rasterSamples
			&& rasterAttachmentFormats == other.rasterAttachmentFormats
			&& usesVrsAttachment == other.usesVrsAttachment
			&& shadingRateTexelWidth == other.shadingRateTexelWidth && shadingRateTexelHeight == other.shadingRateTexelHeight
			&& shadingRateProfileGeneration == other.shadingRateProfileGeneration && physicalPassGeneration == other.physicalPassGeneration
			&& screenSpaceMask == other.screenSpaceMask && screenSpaceFragmentGeneration == other.screenSpaceFragmentGeneration
			&& collectionGeneration == other.collectionGeneration
			&& shaderModuleGeneration == other.shaderModuleGeneration
			&& stagePublications == other.stagePublications
			&& geometryAbiVersion == other.geometryAbiVersion
			&& geometryPolicy == other.geometryPolicy
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			&& rateWitnessShaderGeneration == other.rateWitnessShaderGeneration
#endif
			&& usesConventionalVisibilityIdentity == other.usesConventionalVisibilityIdentity;
	}
};


struct PipelineKeyHash {
	std::size_t operator()(const PipelineKey& k) const {
		std::size_t h1 = std::hash<TerraEngine::UUID>{}(k.shaderCollectionId);
		std::size_t h2 = std::hash<uint32_t>{}(k.materialFlags);
		std::size_t hash = h1 ^ (h2 << 1);
		hash ^= std::hash<std::uint32_t>{}(static_cast<std::uint32_t>(k.rasterRoute)) << 7U;
		hash ^= std::hash<std::uint32_t>{}(k.rasterSamples) << 8U;
		for (const auto format : k.rasterAttachmentFormats) hash ^= std::hash<std::uint32_t>{}(format) + (hash << 6U) + (hash >> 2U);
		const auto mix = [&hash](std::uint64_t input) { hash ^= std::hash<std::uint64_t>{}(input) + (hash << 6U) + (hash >> 2U); };
		mix(k.usesVrsAttachment);
		mix(k.shadingRateTexelWidth);
		mix(k.shadingRateTexelHeight);
		mix(k.shadingRateProfileGeneration);
		mix(k.physicalPassGeneration);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		mix(k.rateWitnessShaderGeneration);
#endif
		hash ^= std::hash<std::uint32_t>{}(k.screenSpaceMask) << 9U;
		hash ^= std::hash<std::uint64_t>{}(k.screenSpaceFragmentGeneration) << 10U;
		hash ^= std::hash<std::uint64_t>{}(k.collectionGeneration) << 2u;
		hash ^= std::hash<std::uint64_t>{}(k.shaderModuleGeneration) << 3u;
		for (const auto& stage : k.stagePublications) {
			hash ^= std::hash<TerraEngine::UUID>{}(stage.shaderId) + (hash << 6U) + (hash >> 2U);
			hash ^= std::hash<std::uint64_t>{}(stage.generation) + (hash << 6U) + (hash >> 2U);
			hash ^= std::hash<std::uint32_t>{}(static_cast<std::uint32_t>(stage.stage)) + (hash << 6U) + (hash >> 2U);
		}
		hash ^= std::hash<std::uint32_t>{}(k.geometryAbiVersion) << 4u;
		hash ^= std::hash<std::uint32_t>{}(k.geometryPolicy) << 5u;
		hash ^= std::hash<bool>{}(k.usesConventionalVisibilityIdentity) << 6u;
		return hash;
	}
};

// A combined-image-sampler descriptor must distinguish sampler intent even
// when two aliases share the same VkImageView. UUID identity keeps image
// ownership stable while SamplerKey captures every normalized Vulkan setting.
struct VulkanSampledTextureAliasKey
{
	TerraEngine::UUID textureId = TerraEngine::EMPTY_UUID;
	TerraEngine::Renderer::Vulkan::SamplerKey sampler{};

	[[nodiscard]] constexpr bool operator==(const VulkanSampledTextureAliasKey&) const noexcept = default;
};

struct VulkanSampledTextureAliasKeyHasher
{
	[[nodiscard]] std::size_t operator()(const VulkanSampledTextureAliasKey& key) const noexcept
	{
		const std::size_t textureHash = std::hash<TerraEngine::UUID>{}(key.textureId);
		const std::size_t samplerHash = TerraEngine::Renderer::Vulkan::SamplerKeyHasher{}(key.sampler);
		return textureHash ^ (samplerHash + 0x9e3779b9u + (textureHash << 6u) + (textureHash >> 2u));
	}
};


struct VulkanContext::Impl {
	VkInstance instance = VK_NULL_HANDLE;
	VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
	// Validation is requested by project/export settings before instance
	// creation. Missing SDK layers only disable this flag at startup; they must
	// never keep the engine from booting.
	bool validationLayersRequested = false;
	bool validationLayersEnabled = false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	TerraEngine::Renderer::Vulkan::EmptyFrameValidationRequest emptyFrameValidationRequest{};
	TerraEngine::Renderer::Vulkan::EmptyFrameValidationRequest emptyFrameValidationActiveRequest{};
	TerraEngine::Renderer::Vulkan::EmptyFrameValidationReceipt emptyFrameValidationReceipt{};
	std::atomic<std::uint64_t> emptyFrameValidationErrors{0};
	bool emptyFrameValidationRejectCandidate = false;
	TerraEngine::Renderer::Vulkan::EmptyFrameCandidateCheckpoint emptyFrameValidationCandidateCheckpoint = TerraEngine::Renderer::Vulkan::EmptyFrameCandidateCheckpoint::None;
	bool emptyFrameValidationDisableMaintenance = false;
	std::uint64_t emptyFrameValidationOrdinarySerial = 0;
#endif
	TerraEngine::Renderer::Vulkan::EmptyFrameRecoveryState emptyFrameRecovery;
	VkFence emptyFrameAcquireDrainFence = VK_NULL_HANDLE;
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
	// Cached once during physical-device selection so per-frame animation
	// publication can reject oversized storage-buffer descriptors without a
	// driver query on the render hot path.
	VkDeviceSize maximumStorageBufferRange = 0U;
	// Worker plans use these once-queried task limits without driver calls.
	std::uint32_t maximumTaskGroupsX = 0, maximumTaskGroupsTotal = 0;
	// Sampler anisotropy is optional. These values are captured once from the
	// selected physical device and drive normalized terrain sampler aliases.
	bool samplerAnisotropySupported = false;
	float maximumSamplerAnisotropy = 1.0F;
	float requestedTerrainAnisotropy = 1.0F;
	float effectiveTerrainAnisotropy = 1.0F;
	bool terrainAnisotropyFallbackActive = false;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue graphicsQueue = VK_NULL_HANDLE;
	VkQueue presentQueue = VK_NULL_HANDLE;
	// Every public operation that reads or mutates live Vulkan ownership holds
	// this recursive gate. Renderer methods call one another while preserving the
	// same protected boundary, so recursion is intentional; external resource
	// invalidation and editor callbacks wait until the complete transition ends.
	mutable std::recursive_mutex deviceStateMutex;
	// The protected frame boundary retains the complete immutable producer root.
	// Recording code resolves all per-view inputs from this pointer and must never
	// observe a later RenderSystem construction buffer.
	std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>
		activeRenderFramePublication;
	std::uint64_t recordedGraphicsFrameId = 0;
	std::vector<VulkanContext::RecordedGraphicsView> recordedGraphicsViews;
	// Vulkan queue handles are externally synchronized objects. Asset uploads
	// can submit from worker threads while the coordinator submits/presents an
	// editor frame, so every queue operation and device-wide idle boundary must
	// share this mutex instead of using unrelated per-feature locks.
	std::mutex queueAccessMutex;
	// Vulkan descriptor sets and their pools require external host
	// synchronization. Project-open asset workers can publish textures while the
	// render thread updates depth/Hi-Z bindings, so serialize the whole mutation
	// transaction rather than only individual vkUpdateDescriptorSets calls.
	std::recursive_mutex descriptorHostAccessMutex;
	// These strings are copied into recovery snapshots when the backend first
	// fails. Keeping them CPU-side means diagnostics can still name the GPU
	// after Vulkan handles have become unsafe to query.
	std::string selectedPhysicalDeviceName;
	std::string selectedDriverVersionString;
	std::string selectedApiVersionString;

	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	std::vector<VkImage> swapchainImages;
	VkFormat swapchainImageFormat = VK_FORMAT_UNDEFINED;
	VkFormat depthFormat = VK_FORMAT_UNDEFINED;
	VkExtent2D swapchainExtent;
	std::vector<VkImageView> swapchainImageViews;

	VkRenderPass renderPass = VK_NULL_HANDLE;
	std::vector<VkFramebuffer> framebuffers;
	VkRenderPass emptyFrameRenderPass = VK_NULL_HANDLE;
	std::vector<VkFramebuffer> emptyFrameFramebuffers;

	VkImage depthImage = VK_NULL_HANDLE;
	VmaAllocation depthImageAllocation = VK_NULL_HANDLE;
	VkImageView depthImageView = VK_NULL_HANDLE;

	// A conventional identity attachment stores integer producer data beside the
	// primary color output. It is not sampled or read back in this slice; owning
	// it separately keeps the future readback path independent from presentation.
	struct ConventionalVisibilityIdentityAttachment
	{
		VkImage image = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkImageUsageFlags usage = 0u;
	};
	std::vector<ConventionalVisibilityIdentityAttachment> presentationVisibilityIdentities;

	std::vector<VkCommandPool> commandPools;
	std::vector<VkCommandBuffer> commandBuffers;
	std::vector<VkCommandBuffer> emptyFrameCommandBuffers;
	// Editor UI recording uses pools that are independent from scene rendering.
	// Project-hub frames have no camera and therefore never enter the renderer's
	// BeginFrame cleanup, so sharing its pools would retain one UI command buffer
	// on every frame until a scene render eventually occurred.
	std::vector<VkCommandPool> editorCommandPools;
	std::vector<VkCommandBuffer> editorCommandBuffers;
	VkCommandPool immediateCommandPool = VK_NULL_HANDLE;
	std::mutex immediateCommandMutex;

	VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
	// ImGui owns and frees viewport texture descriptors independently from mesh
	// resources. A dedicated pool prevents editor resize churn from contending
	// with asset-loading descriptor allocations on worker/coordinator paths.
	VkDescriptorPool editorDescriptorPool = VK_NULL_HANDLE;

	std::vector<VkSemaphore> imageAvailableSemaphores;
	// renderFinishedSemaphores are frame-owned offscreen dependencies consumed
	// by the editor UI submit. They are never used directly for presentation.
	std::vector<VkSemaphore> renderFinishedSemaphores;
	// uiSemaphores are present-ready semaphores owned by swapchain image index,
	// so this collection always matches swapchainImages rather than frame slots.
	std::vector<VkSemaphore> uiSemaphores;
	// Each queued present owns a maintenance fence until the presentation engine
	// releases its wait semaphore. Signaled fences move into the reusable pool;
	// pending fences move with a retired swapchain and gate its destruction.
	std::vector<VkFence> presentationCompletionFences;
	std::vector<VkFence> availablePresentationCompletionFences;
	std::vector<VkFence> inFlightFences;
	// PresentationResourceBundle is movable ownership used during recreation.
	// Candidate construction can fail without destroying the last active bundle.
	struct PresentationResourceBundle
	{
		VkSwapchainKHR swapchain = VK_NULL_HANDLE;
		std::vector<VkImage> images;
		VkFormat imageFormat = VK_FORMAT_UNDEFINED;
		VkExtent2D extent{};
		std::vector<VkImageView> imageViews;
		VkRenderPass renderPass = VK_NULL_HANDLE;
		std::vector<VkFramebuffer> framebuffers;
		VkRenderPass emptyFrameRenderPass = VK_NULL_HANDLE;
		std::vector<VkFramebuffer> emptyFrameFramebuffers;
		VkImage depthImage = VK_NULL_HANDLE;
		VmaAllocation depthAllocation = VK_NULL_HANDLE;
		VkImageView depthView = VK_NULL_HANDLE;
		std::vector<ConventionalVisibilityIdentityAttachment> visibilityIdentities;
		std::vector<VkSemaphore> acquireByFrame;
		std::vector<VkSemaphore> editorOffscreenReadyByFrame;
		std::vector<VkSemaphore> presentReadyByImage;
		// Pending fences prove completion of every queued present. Reusable signaled
		// fences are retained too so candidate publication remains allocation-bounded.
		std::vector<VkFence> presentCompletionFences;
		std::vector<VkFence> availablePresentCompletionFences;
		// This proof is valid only when every present queued for this bundle carried
		// a maintenance fence. A preparation failure makes retirement fail closed.
		bool presentCompletionCoverageValid = false;
		std::vector<VkFence> frameFences;
	};
	struct RetiredPresentationResourceBundle
	{
		PresentationResourceBundle resources;
		std::uint64_t generation = 0u;
	};
	TerraEngine::Renderer::Vulkan::PresentationLifecycle presentationLifecycle;
	TerraEngine::Renderer::Vulkan::PresentationRecreationCoordinator presentationRecreation;
	TerraEngine::Renderer::Vulkan::EditorFrameCompletionTracker editorCompletionTracker{3u};
	// The installed-editor harness waits for this one-time marker instead of
	// inferring readiness from resize callbacks or an acquire result.
	std::uint64_t editorPresentationReadyLoggedGeneration = 0u;
	std::optional<TerraEngine::Renderer::Vulkan::AcquiredPresentationImage> acquiredPresentationImage;
	std::uint32_t surfaceMinimumImageCount = 0;
	std::uint32_t requestedSwapchainImageCount = 0;
	std::deque<RetiredPresentationResourceBundle> retiredPresentationBundles;
	static constexpr std::size_t MAX_RETIRED_PRESENTATION_BUNDLES = 2u;
	struct PendingUnextendedAcquireProof
	{
		VkFence fence = VK_NULL_HANDLE;
		std::uint64_t generation = 0u;
		std::uint32_t imageIndex = 0u;
	};
	// Older Vulkan implementations expose no present fence. A later completed
	// acquire of the same image is the portable proof that its prior present ended.
	TerraEngine::Renderer::Vulkan::UnextendedPresentationRetirementTracker unextendedRetirementTracker;
	std::vector<PendingUnextendedAcquireProof> pendingUnextendedAcquireProofs;
	// The extension is optional. Without it, retirement is intentionally
	// bounded while the acquire-history fallback waits for explicit proof.
	bool presentationFencesEnabled = false;
	// Device-side swapchain maintenance must use the same KHR or EXT lineage as
	// the optional surface-maintenance instance extension enabled at startup.
	const char* surfaceMaintenanceExtensionName = nullptr;
	// The extension can be available while one generation loses coverage because
	// allocating or resetting its next fence failed. Track that distinction so a
	// partially fenced generation is never destroyed as though all presents were proven.
	bool presentationCompletionCoverageValid = false;

	VmaAllocator allocator = VK_NULL_HANDLE;
	WindowSystem* windowSystem = nullptr;

	uint32_t currentFrame = 0;
	bool framebufferResized = false;
	bool ClaimFramebufferResizeRebuild()
	{
		// Poll retirement fences at the protected frame boundary. A failed old-
		// swapchain handoff needs every retired bundle gone; a full backlog needs
		// only one free slot before publishing one new retry revision.
		CollectCompletedPresentationResourceBundles();
		if (presentationRecreation.IsWaitingForRetirementProof())
		{
			const bool proofReady = presentationRecreation.OldSwapchainWasConsumed()
				? retiredPresentationBundles.empty()
				: retiredPresentationBundles.size() < MAX_RETIRED_PRESENTATION_BUNDLES;
			if (proofReady) {
				const bool retryPublished = presentationRecreation.RequestRetryAfterRetirement();
				(void)retryPublished;
			}
		}
		// The coordinator coalesces duplicate callbacks by revision. Retain this
		// method as the production boundary used by editor presentation callers.
		return presentationRecreation.Claim().has_value();
	}
	void RecordFramebufferResize(int width, int height)
	{
		const auto safeWidth = static_cast<std::uint32_t>(std::max(width, 0));
		const auto safeHeight = static_cast<std::uint32_t>(std::max(height, 0));
		presentationRecreation.RequestFramebufferExtent({ safeWidth, safeHeight });
		framebufferResized = presentationRecreation.IsRecoveryPending();
	}
	void RequestOutOfDateRecovery()
	{
		presentationRecreation.RequestOutOfDate();
		framebufferResized = true;
	}
	bool RequestSuboptimalRecoveryIfNeeded()
	{
		const bool requested = presentationRecreation.RequestSuboptimalIfExtentChanged();
		framebufferResized = framebufferResized || requested;
		return requested;
	}
	void PublishPresentationRecreationSuccess()
	{
		presentationRecreation.PublishSuccess({ swapchainExtent.width, swapchainExtent.height });
		bool needsUnextendedProof = false;
		for (const RetiredPresentationResourceBundle& retired : retiredPresentationBundles) {
			if (!retired.resources.presentCompletionCoverageValid) {
				needsUnextendedProof = true;
				break;
			}
		}
		// A newer chain supersedes any unreachable anchor from its predecessor. The
		// first present of this generation becomes the release anchor for all old bundles.
		unextendedRetirementTracker.BeginGeneration(
			presentationLifecycle.Generation(), needsUnextendedProof);
		framebufferResized = false;
	}
	static constexpr int MAX_FRAMES_IN_FLIGHT = 3;
	bool initialized = false;
	bool initializationDeferred = false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	// Native tests drive the real swapchain startup cleanup edge.
	bool forceZeroStartupExtentForValidation = false;
#endif
	TerraEngine::Renderer::TextureDescriptorBootstrap textureDescriptorBootstrap;
	bool editorMode = false;

	VkPhysicalDeviceVulkan12Features vulkan12Features{};
	VkPhysicalDeviceVulkan13Features vulkan13Features{};
	VkPhysicalDeviceMeshShaderFeaturesEXT meshShaderFeatures{};
	VkPhysicalDeviceFragmentShadingRateFeaturesKHR vrsFeatures{};
	// Captured once from the selected adapter. Each view qualifies these
	// facts against its own coverage and raster extent before using them.
	TerraEngine::Renderer::GraphicsSettings::GraphicsCameraRasterCapabilities gameViewRasterCapabilities;
	bool sampleZeroMotionFeatures = false;
	// Actual VkDevice feature, independent of optional Testing witnesses.
	bool waterHistoryFragmentStoresEnabled = false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	bool gameViewRateWitnessDeviceEnabled = false;
	bool gameViewMatrixSwapchainReadbackEnabled = false;
	std::shared_ptr<TerraEngine::TestSupport::GameViewGraphicsCaptureState> gameViewGraphicsCapture;
	// One exact normal/current-only comparison can borrow resources per native
	// frame slot. Its lifetime is independent of the ordinary image observer.
	struct WaterTemporalBoundaryCapture
	{
		std::shared_ptr<TerraEngine::Renderer::Vulkan::TemporalBoundaryPair> pair;
		std::shared_ptr<TerraEngine::TestSupport::WaterEventCoverage::AnchoredCapture> anchor;
		VkFence fence = VK_NULL_HANDLE;
		std::uint64_t submissionSerial = 0;
		bool accepted = false;
		bool frameSequenceSampling = false, endBurstSampling = false;
	};
	std::array<WaterTemporalBoundaryCapture, MAX_FRAMES_IN_FLIGHT> waterTemporalBoundaryCaptures;
	std::uint64_t waterTemporalBoundarySerial = 1;
	std::uint64_t waterTemporalBoundaryScene = 0, waterTemporalBoundaryEpoch = 0, waterTemporalBoundaryTick = 0;
	bool CanArmWaterTemporalBoundaryPair(const TerraEngine::Water::WaterSurfaceState&,
		const TerraEngine::Renderer::RenderFramePublication&, const TerraEngine::Renderer::RenderViewPresentationInput&,
		const TerraEngine::Renderer::Vulkan::WaterHistoryRecordedUse*) const noexcept;
	void RetainWaterTemporalBoundaryPair(TerraEngine::Renderer::Vulkan::TemporalPass&, VkCommandBuffer) noexcept;
	void CompleteWaterTemporalBoundaryPair(std::uint32_t frameSlot, VkFence) noexcept;
	// The admitted command consumes its replay permit even if staging fails.
	struct GameViewReplaySubmission
	{
		VkCommandBuffer command = VK_NULL_HANDLE;
		std::uint64_t frameId = 0;
		std::uint32_t publicationIndex = 0;
	} gameViewReplaySubmission;
	void RecordGameViewGraphicsCapture(VulkanContext&, VkCommandBuffer, const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>&,
		const RecordedGraphicsView&, VkImage, VkFormat, VkImageUsageFlags, VkImageLayout,
		std::shared_ptr<const TerraEngine::TestSupport::GameViewPerformanceRecording>,
		std::shared_ptr<const TerraEngine::Renderer::Vulkan::MotionRasterTargets>,
		std::shared_ptr<const TerraEngine::Renderer::Vulkan::WaterHistoryFrame>,
		TerraEngine::Renderer::Vulkan::WaterImageState, std::uint64_t actualWaterTargetGeneration,
		bool waterEdgeWitnessRecorded);
	void SubmitGameViewGraphicsCapture(std::span<const VkCommandBuffer>, std::uint32_t frameSlot, VkFence) noexcept;
	void DiscardGameViewGraphicsCapture(std::span<const VkCommandBuffer>) noexcept;
	void CompleteGameViewGraphicsCapture(std::uint32_t frameSlot, VkFence) noexcept;
	void AcceptGameViewGraphicsEditorSample(std::uint32_t frameSlot, std::uint64_t uiSubmitSerial) noexcept;
	std::shared_ptr<TerraEngine::TestSupport::GameViewRateWitnessGpu> PrepareGameViewGraphicsRateWitness(
		const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>&, const RecordedGraphicsView&,
		std::uint32_t statsSlot, std::uint64_t rateImageGeneration);
	std::shared_ptr<const std::vector<std::uint32_t>> GetGameViewGraphicsWitnessShader();
	bool CanUseGameViewRateWitness(TerraEngine::UUID collection,
		const std::vector<std::uint32_t>& fragment) const;
	bool BeginGameViewGraphicsRateWitness(VkCommandBuffer,
		const std::shared_ptr<TerraEngine::TestSupport::GameViewRateWitnessGpu>&) noexcept;
	bool EndGameViewGraphicsRateWitness() noexcept;
	VkDescriptorSet ResolveGameViewGraphicsRateWitnessDescriptor(const RenderItemRecord&, const Material*) const noexcept;
	std::shared_ptr<TerraEngine::TestSupport::GameViewHudRateWitness> PrepareGameViewGraphicsHudWitness(VkCommandBuffer,
		const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>&, std::uint32_t publicationIndex,
		const TerraEngine::Renderer::Vulkan::PostProcessPassResources&, VkExtent2D outputExtent, std::uint64_t presentationGeneration,
		const TerraEngine::Renderer::Vulkan::PostProcessTargetImage& processedSource, std::uint64_t processingGeneration);
	bool EndGameViewGraphicsHudWitness() noexcept;

#endif
	bool meshShaderSupported = false;
	bool taskShaderSupported = false;
	bool vrsAttachmentRuntimeEnabled = false;


	bool UsesVrsAttachment() const
	{
		// VRS attachments are only safe when the runtime profile, device feature
		// query, and attachment image all agree. Editor scene/game views render
		// through offscreen ImGui textures, so they intentionally keep VRS off to
		// avoid mixing shading-rate tiles with docked viewport presentation.
		return vrsAttachmentRuntimeEnabled
			&& !editorMode
			&& vrsFeatures.attachmentFragmentShadingRate
			&& vrsFeatures.pipelineFragmentShadingRate
			&& vrs.view != VK_NULL_HANDLE;
	}

	// Bindless Resources
	static constexpr uint32_t MAX_BINDLESS_TEXTURES = 1024;
	static constexpr uint32_t MAX_BINDLESS_BUFFERS = 1024;
	static constexpr uint32_t MAX_BINDLESS_MATERIALS = 1024;
	static constexpr uint32_t INVALID_BINDLESS_BUFFER_INDEX = std::numeric_limits<std::uint32_t>::max();
	// Indirect command storage grows from this modest initial allocation. It is
	// deliberately not a draw limit: each frame slot appends the exact command
	// count for every queued view and expands when that count requires it.
	static constexpr std::size_t INITIAL_INDIRECT_DRAW_COMMAND_CAPACITY = 1024u;
	static constexpr uint32_t MAX_GLOBAL_LIGHTS = 1024;
	static constexpr uint32_t MAX_LIGHT_CLUSTERS = kLightingClusterDimX * kLightingClusterDimY * kLightingClusterDimZ;
	static constexpr uint32_t MAX_LIGHT_INDEX_ENTRIES = MAX_LIGHT_CLUSTERS * MAX_GLOBAL_LIGHTS;
	// Each queued view gets an independent slice of the mutable per-pass
	// buffers. The fixed cap bounds VRAM use while covering editor scene/game
	// rendering plus several future offscreen camera targets.
	static constexpr uint32_t MAX_RENDER_SNAPSHOTS_PER_FRAME = 8u;
	// VkImage extents use 32-bit dimensions, so no valid 2D image can require
	// more than 32 pyramid levels. Reserving that fixed stride prevents a Scene
	// View with one mip count from rebuilding descriptor storage still referenced
	// by an unsubmitted Game View command buffer (or vice versa).
	static constexpr uint32_t MAX_HIZ_DESCRIPTOR_MIP_LEVELS = std::numeric_limits<uint32_t>::digits;
	static constexpr uint32_t MAX_SHADOW_RESOURCE_SLOTS = kMaxShadowResourceSlots;
	// Scene View uses a second directional bank when the editor requests it.
	static constexpr uint32_t MAX_DIRECTIONAL_SHADOW_SLOTS = 2u * MAX_SHADOW_RESOURCE_SLOTS;
	static constexpr uint32_t SHADOW_MAP_RESOLUTION = 1024u;
	static constexpr uint32_t POINT_SHADOW_MAP_RESOLUTION = 1024u;
	static constexpr uint32_t LTC_LUT_RESOLUTION = 64u;
	static constexpr VkFormat AMBIENT_OCCLUSION_FORMAT = VK_FORMAT_R32_SFLOAT;

	// First failure is copied without allocation; diagnostics never change coverage.
	struct ShadowPreparationRejection
	{
		const char* stage = nullptr;
		std::uint32_t ordinal = std::numeric_limits<std::uint32_t>::max();
		TerraEngine::UUID objectId = TerraEngine::EMPTY_UUID;
		TerraEngine::UUID meshId = TerraEngine::EMPTY_UUID;
		TerraEngine::UUID materialId = TerraEngine::EMPTY_UUID;

		void Capture(const char* failure, std::uint32_t sourceOrdinal,
			const RenderItemRecord* command = nullptr) noexcept
		{
			if (stage != nullptr) return;
			stage = failure; ordinal = sourceOrdinal;
			if (command != nullptr) {
				objectId = command->objectId; meshId = command->meshId; materialId = command->materialId;
			}
		}
	};

	struct ShadowResourceRequest
	{
		std::uint32_t directionalCount = 0u;
		std::uint32_t sceneDirectionalCount = 0u;
		std::uint32_t sceneDirectionalResolution = SHADOW_MAP_RESOLUTION;
		std::uint32_t spotCount = 0u;
		std::uint32_t areaCount = 0u;
		std::uint32_t pointCount = 0u;


		// Walk only allocated slots. A Scene View slot has the same resolution
		// tier as the corresponding logical slot in the primary bank.
		static constexpr std::uint32_t DirectionalSlot(std::uint32_t logicalSlot, bool sceneBank)
		{
			return logicalSlot + (sceneBank ? MAX_SHADOW_RESOURCE_SLOTS : 0u);
		}

		// The fitted editor bank has one sun. Additional slots use the normal budget tiers.
		std::uint32_t DirectionalRegionSize(std::uint32_t slot) const
		{
			if (slot == DirectionalSlot(0u, true)) return sceneDirectionalResolution;
			return slot % MAX_SHADOW_RESOURCE_SLOTS >= 16u ? SHADOW_MAP_RESOLUTION / 2u : SHADOW_MAP_RESOLUTION;
		}

		std::uint32_t DirectionalCount() const
		{
			return directionalCount + sceneDirectionalCount;
		}

		std::uint32_t PhysicalDirectionalSlot(std::uint32_t ordinal) const
		{
			return ordinal < directionalCount ? ordinal : DirectionalSlot(ordinal - directionalCount, true);
		}

		std::uint32_t Total2DCount() const
		{
			return DirectionalCount() + spotCount + areaCount;
		}


		std::uint32_t TotalCount() const
		{
			return Total2DCount() + pointCount;
		}

		bool operator==(const ShadowResourceRequest&) const = default;
	};


	struct ShadowStorageRegion
	{
		// A region describes one live GPU allocation slot or managed sub-region.
		// The VulkanImage arrays own the actual images; this metadata explains
		// which logical assignment is allowed to use that memory this frame.
		ShadowResourceKind resourceKind = ShadowResourceKind::Unsupported;
		std::uint32_t typedSlot = MAX_SHADOW_RESOURCE_SLOTS;
		std::uint32_t atlasId = 0u;
		std::uint32_t x = 0u;
		std::uint32_t y = 0u;
		std::uint32_t width = SHADOW_MAP_RESOLUTION;
		std::uint32_t height = SHADOW_MAP_RESOLUTION;
		ShadowQualityTier qualityTier = ShadowQualityTier::FullResolution;
		std::uint64_t estimatedBytes = 0u;
		bool live = false;
	};

	// ShadowCacheEntryState names the supported states explicitly so serialization and switches stay readable.
	enum class ShadowCacheEntryState : std::uint32_t
	{
		Invalid = 0u,
		Assigned = 1u,
		Cached = 2u,
		Refreshed = 3u,
		PendingRelease = 4u
	};


	struct ShadowCacheEntry
	{
		// Cache entries are intentionally conservative: missing or changed
		// signatures invalidate reuse and force a redraw instead of sampling a
		// stale shadow. GPU image lifetime remains owned by ShadowStorageRegion.
		TerraEngine::UUID lightId = TerraEngine::EMPTY_UUID;
		ShadowResourceKind resourceKind = ShadowResourceKind::Unsupported;
		std::uint32_t storageRegionId = MAX_SHADOW_RESOURCE_SLOTS;
		std::uint64_t lightSignature = 0u;
		std::uint64_t casterSignature = 0u;
		std::uint64_t viewSignature = 0u;
		std::uint64_t lastTouchedFrameSerial = 0u;
		ShadowCacheEntryState state = ShadowCacheEntryState::Invalid;
		bool valid = false;
	};

	VkDescriptorSetLayout globalDescriptorSetLayout = VK_NULL_HANDLE;
	VkDescriptorPool globalDescriptorPool = VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> globalDescriptorSets;
	VkDescriptorSetLayout hiZDescriptorSetLayout = VK_NULL_HANDLE;
	VkDescriptorPool hiZDescriptorPool = VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> hiZDescriptorSets;
	VkDescriptorSetLayout aoDescriptorSetLayout = VK_NULL_HANDLE;
	VkDescriptorPool aoDescriptorPool = VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> aoDescriptorSets;
	VkSampler fallbackPointShadowSampler = VK_NULL_HANDLE;
	
	std::vector<VulkanBuffer> globalMaterialSSBOs;
	std::vector<VulkanBuffer> globalFrameCullingSSBOs;
	std::vector<VulkanBuffer> globalMeshletCountersSSBOs;
	std::vector<VulkanBuffer> globalLightSSBOs;
	std::vector<VulkanBuffer> lightAnalysisInputSSBOs;
	// Mirrors are owned by physical frame/snapshot/purpose, with view identity
	// validated by the planner. BeginFrame supplies the existing fence proof.
	std::array<std::array<std::array<TerraEngine::Renderer::VulkanLightingUpload::Mirror, 2>, MAX_RENDER_SNAPSHOTS_PER_FRAME>, MAX_FRAMES_IN_FLIGHT> lightingUploadMirrors{};
	std::array<bool, MAX_FRAMES_IN_FLIGHT> lightingUploadFrameSlotSafe{};
	std::array<std::array<bool, MAX_RENDER_SNAPSHOTS_PER_FRAME>, MAX_FRAMES_IN_FLIGHT> renderSnapshotSlotsUsed{};
	std::uint64_t lightingUploadAllocationGeneration = 0;
	std::uint64_t lightingUploadAtomSize = 1;
		std::vector<VulkanBuffer> clusterGridSSBOs;
		std::vector<VulkanBuffer> lightIndexSSBOs;
		std::vector<VulkanBuffer> clusterDepthSSBOs;
	std::vector<VulkanBuffer> lightAnalysisSSBOs;
				std::vector<VulkanBuffer> indirectDrawBuffers;
				// BeginFrame resets only the fence-proven idle slot. During a frame,
				// Scene, Game, and capture views append disjoint command ranges here.
				std::array<std::size_t, MAX_FRAMES_IN_FLIGHT>
					indirectDrawCommandCounts{};
				// Each reusable frame slot owns its uploaded crowd records.  A single
				// bindless index is republished only for the fence-proven idle slot,
				// which keeps one view's instance stream from racing another in flight.
				std::array<VulkanBuffer, MAX_FRAMES_IN_FLIGHT> groupedInstanceBuffers{};
				std::array<VkDeviceSize, MAX_FRAMES_IN_FLIGHT> groupedInstanceCapacities{};
				// Each CPU mirror belongs to the same fence-proven frame slot as its
				// buffer. It is updated only after a complete successful upload, so a
				// later frame can safely identify unchanged and sparse dirty ranges.
				std::array<std::vector<RenderInstanceRecord>, MAX_FRAMES_IN_FLIGHT>
					groupedInstanceUploadMirrors{};
				std::uint32_t groupedInstanceBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
				struct ShadowInstanceStreamResources
				{
					VulkanBuffer buffer{};
					VkDeviceSize capacity = 0;
					std::uint64_t allocationGeneration = 0;
					std::uint32_t bindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
				};
				// Every recorded view retains separate physical frame/snapshot bytes.
				std::array<std::array<ShadowInstanceStreamResources, MAX_RENDER_SNAPSHOTS_PER_FRAME>,
					MAX_FRAMES_IN_FLIGHT> shadowInstanceStreams{};
				std::uint64_t nextShadowInstanceAllocationGeneration = 1;
				std::uint64_t shadowInstanceFailureControlGeneration = 0;
				// GPU virtual geometry packet buffers are owned per frame slot
				// and per view. The public frame snapshot stores value records;
				// this private resource record owns the Vulkan handles and the
				// capacities needed to decide whether a later frame can reuse or
				// must retire an allocation.
				struct VirtualGeometryGpuPacketFrameResources
				{
					struct BindlessBufferPublication
					{
						VkBuffer buffer = VK_NULL_HANDLE;
						VkDeviceSize range = 0u;

						bool operator==(
							const BindlessBufferPublication&) const = default;
					};

					std::uint64_t resourceSerial = 0u;
					std::uint64_t frameId = 0u;
					std::uint32_t viewId = 0u;
					RenderViewType viewType = RenderViewType::Game;
					VulkanBuffer packetBuffer{};
					VulkanBuffer traversalInstanceBuffer{};
					VulkanBuffer traversalRequestBuffer{};
					VulkanBuffer traversalCounterBuffer{};
					VulkanBuffer batchBuffer{};
					VulkanBuffer compactedPacketBuffer{};
					VulkanBuffer generatedSubmissionBuffer{};
					VulkanBuffer counterReadbackBuffer{};
					VulkanBuffer zeroWorkIndirectBuffer{};
					// Visibility compute uses frame-owned scratch records. These buffers
					// are intentionally separate from generated draw arguments so a
					// visibility failure cannot publish indirect execution authority.
					VulkanBuffer visibilityTriangleBuffer{};
					VulkanBuffer visibilitySetupPacketBuffer{};
					VulkanBuffer visibilitySetupMeshletBuffer{};
					VulkanBuffer visibilityDepthBuffer{};
					VulkanBuffer visibilityRecordBuffer{};
					VulkanBuffer resolvedVisibilityBuffer{};
					VulkanBuffer shadingBinBuffer{};
					VulkanBuffer pagePayloadBuffer{};
					// This private set matches the compaction shader's four storage
					// bindings. It is not the global bindless set used by graphics.
					VkDescriptorSet executorDescriptorSet = VK_NULL_HANDLE;
					VkDescriptorSet visibilityComputeRasterDescriptorSet = VK_NULL_HANDLE;
					VkDescriptorSet visibilityTriangleSetupDescriptorSet = VK_NULL_HANDLE;
					VkDescriptorSet visibilityResolveDescriptorSet = VK_NULL_HANDLE;
					VkDescriptorSet visibilityShadingBinsDescriptorSet = VK_NULL_HANDLE;
					BindlessBufferPublication packetPublication{};
					BindlessBufferPublication batchPublication{};
					BindlessBufferPublication compactedPacketPublication{};
					BindlessBufferPublication generatedSubmissionPublication{};
					BindlessBufferPublication counterReadbackPublication{};
					BindlessBufferPublication pagePayloadPublication{};
					// Private descriptor sets are immutable while their exact buffer
					// handles and ranges remain unchanged. These mirrors prevent an
					// identical vkUpdateDescriptorSets call on every rendered frame.
					std::array<BindlessBufferPublication, 7u>
						executorDescriptorPublications{};
					std::array<BindlessBufferPublication, 24u>
						visibilityDescriptorPublications{};
					std::uint32_t packetBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
					std::uint32_t batchBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
					std::uint32_t compactedPacketBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
					std::uint32_t generatedSubmissionBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
					std::uint32_t counterReadbackBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
					std::uint32_t pagePayloadBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
					std::size_t packetCapacity = 0u;
					std::size_t traversalInstanceCapacity = 0u;
					std::size_t traversalRequestCapacity = 0u;
					std::size_t batchCapacity = 0u;
					std::size_t compactedPacketCapacity = 0u;
					std::size_t generatedSubmissionCapacity = 0u;
					bool generatedSubmissionSupportsIndirectAndTransferClear = false;
					std::size_t counterReadbackCapacity = 0u;
					std::size_t visibilityTriangleCapacity = 0u;
					std::size_t visibilitySetupPacketCapacity = 0u;
					std::size_t visibilitySetupMeshletCapacity = 0u;
					std::size_t visibilityDepthCapacity = 0u;
					std::size_t visibilityRecordCapacity = 0u;
					std::size_t resolvedVisibilityCapacity = 0u;
					std::size_t shadingBinCapacity = 0u;
					std::size_t pagePayloadCapacity = 0u;
					// Resource Residency needs asset-owned byte counts even
					// though page-local virtual geometry streams are packed into
					// one per-view Vulkan buffer. This map records the exact
					// byte slices uploaded for each mesh in this frame resource.
					std::unordered_map<TerraEngine::UUID, std::uint64_t> pagePayloadBytesByMesh;
					// Repacking page-local meshlets is CPU-heavy. Each frame slot keeps
					// the signature of the bytes already stored in its Vulkan buffer so
					// an unchanged camera cut can reuse them on the next slot rotation.
					std::uint64_t pagePayloadReuseSignature = 0u;
					std::uint64_t pagePayloadEvidenceSignature = 0u;
					bool pagePayloadCacheValid = false;
					// Stable view cuts can retain their already-uploaded packet, batch, and
					// traversal input tables when this frame slot rotates back into use.
					std::uint64_t packetInputReuseSignature = 0u;
					bool packetInputCacheValid = false;
					// Raster-route classification is part of the retained packet evidence.
					// Cache its aggregate so unchanged views do not rescan every packet only
					// to decide whether the optional compute-raster setup is needed.
					bool productionComputeRasterRequested = false;
					// Compute-raster setup depends on immutable view evidence plus the
					// frame-local deformation group layout. Retain the completed upload
					// proof so a returning frame slot can reuse unchanged input buffers.
					std::uint64_t visibilityInputReuseSignature = 0u;
					std::size_t visibilityInputTriangleCount = 0u;
					std::size_t visibilityInputMeshletCount = 0u;
					bool visibilityInputCacheValid = false;
					std::uint64_t retireAfterFrameId = 0u;
					bool live = false;
				};
					std::array<std::vector<VirtualGeometryGpuPacketFrameResources>, MAX_FRAMES_IN_FLIGHT> virtualGeometryGpuPacketResourcesByFrame{};
					std::deque<VirtualGeometryGpuPacketFrameResources> retiredVirtualGeometryGpuPacketResources{};
					std::array<std::vector<TerraEngine::Renderer::Vulkan::VirtualGeometryPageRetirementPlan>, MAX_FRAMES_IN_FLIGHT> pendingVirtualGeometryPageRetirementsByFrame{};
					std::uint64_t nextVirtualGeometryGpuPacketResourceSerial = 1u;
				// Decoded static pages use persistent buffers rather than the
				// per-view packet mirrors above. A candidate is queued on the
				// submitting frame slot and becomes publishable only after
				// BeginFrame observes that slot's fence.
				struct PersistentVirtualGeometryPageResource
				{
					TerraEngine::UUID assetId = TerraEngine::EMPTY_UUID;
					std::uint32_t pageId = 0xffffffffu;
					std::uint64_t publicationGeneration = 0u;
					std::uint64_t allocationId = 0u;
					std::uint32_t bindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
					VulkanBuffer buffer{};
				};
				std::vector<PersistentVirtualGeometryPageResource> persistentVirtualGeometryPages;
				std::array<std::vector<TerraEngine::Resource::VirtualGeometryPagePublicationCandidate>,
					MAX_FRAMES_IN_FLIGHT> pendingVirtualGeometryPublicationsByFrame{};
				std::uint64_t nextVirtualGeometryPersistentPageAllocationId = 1u;
				std::uint32_t activeVirtualGeometryPacketBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
				std::uint32_t activeVirtualGeometryBatchBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
				std::uint32_t activeVirtualGeometryCompactedPacketBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
				std::uint32_t activeVirtualGeometryGeneratedSubmissionBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
				std::uint32_t activeVirtualGeometryCounterReadbackBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
				std::uint32_t activeVirtualGeometryPagePayloadBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
				// This plan records whether the GPU-driven executor has every live
				// prerequisite. CPU-authored mirrors remain authoritative until it does.
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryExecutorPlan latestVirtualGeometryExecutorPlan{};
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryFailureReceipt latestVirtualGeometryExecutorFailure{};
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryExecutorResources latestVirtualGeometryExecutorResources{};
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryExecutorPipelines virtualGeometryExecutorPipelines{};
				VkDescriptorSetLayout virtualGeometryExecutorDescriptorSetLayout = VK_NULL_HANDLE;
				std::string virtualGeometryExecutorUnavailableReason;
				// ExpandedProduction decoding is deliberately isolated from the packet
				// executor. Each slot owns every buffer the one-request compute ABI may
				// touch, and publication stays disabled until its fence-delayed parity
				// receipt matches the CPU reference.
				struct VirtualGeometryProductionDecodeFrameResources
				{
					VulkanBuffer requestBuffer{};
					VulkanBuffer encodedBuffer{};
					VulkanBuffer decodedBuffer{};
					VulkanBuffer resultReadbackBuffer{};
					VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
					TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryProductionDecodePlan plan{};
					std::uint64_t preparedFrameId = 0u;
					bool completionPending = false;
				};
				std::array<VirtualGeometryProductionDecodeFrameResources, MAX_FRAMES_IN_FLIGHT> virtualGeometryProductionDecodeResourcesByFrame{};
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryProductionDecodePipelines virtualGeometryProductionDecodePipelines{};
				VkDescriptorSetLayout virtualGeometryProductionDecodeDescriptorSetLayout = VK_NULL_HANDLE;
				std::string virtualGeometryProductionDecodeUnavailableReason;
				bool completedVirtualGeometryProductionDecodeEvidence = false;
				std::uint64_t publishedVirtualGeometryProductionDecodeGeneration = 0u;
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryVisibilityPlan latestVirtualGeometryVisibilityPlan{};
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryVisibilityResources latestVirtualGeometryVisibilityResources{};
				TerraEngine::Renderer::Vulkan::VulkanVirtualGeometryVisibilityPipelines virtualGeometryVisibilityPipelines{};
				VkDescriptorSetLayout virtualGeometryVisibilityDescriptorSetLayout = VK_NULL_HANDLE;
				// Composite pipelines are render-pass compatible objects; Scene/Game,
				// capture, and swapchain passes may therefore own distinct handles
				// while sharing one visibility pipeline layout.
				std::unordered_map<VkRenderPass, VkPipeline>
					virtualGeometryCompositePipelines;
				std::string virtualGeometryVisibilityUnavailableReason;
				static constexpr uint32_t kHiZViewCount = 2u;
				static constexpr uint32_t kHiZGameViewIndex = 0u;
				static constexpr uint32_t kHiZSceneViewIndex = 1u;
				// Each view/frame slot owns two Hi-Z pyramids: one stable read
				// image sampled by task shaders, and one write image warmed by
				// the post-depth compute pass. Scene View and Game View must not
				// share these images because their command buffers are recorded
				// separately but submitted together at the end of the editor frame.
				std::array<std::array<std::array<VulkanHiZ, 2>, MAX_FRAMES_IN_FLIGHT>, kHiZViewCount> hiZByViewFrame{};
				std::array<std::array<uint32_t, MAX_FRAMES_IN_FLIGHT>, kHiZViewCount> hiZReadIndexByViewFrame{};
				std::array<std::array<bool, MAX_FRAMES_IN_FLIGHT>, kHiZViewCount> hiZWritePendingSwapByViewFrame{};
				std::array<std::array<TerraEngine::Renderer::Vulkan::EmptyFrameSubmittedHiZState<VulkanHiZHistoryMetadata>, MAX_FRAMES_IN_FLIGHT>, kHiZViewCount> submittedHiZWritesByViewFrame{};
				// RenderFrame discovers the true Scene/Game target sizes, but
				// Vulkan objects may only be recreated at a frame-slot fence
				// boundary. BeginFrame consumes these desired extents before any
				// command buffer binds the global Hi-Z descriptors.
				std::array<glm::uvec2, kHiZViewCount> desiredHiZExtentByView{};
				// Validation reads this frozen copy for the whole CPU frame.
				// GenerateHiZPyramid updates the write history while recording,
				// so using a per-view snapshot avoids same-frame scene/game
				// outputs accidentally validating against another view's pyramid.
				std::array<std::array<VulkanHiZHistoryMetadata, MAX_FRAMES_IN_FLIGHT>, kHiZViewCount> readableHiZHistoryByViewFrame{};
				VulkanVRS vrs;

				uint32_t HiZViewIndexForView(VulkanContext::ViewType view) const
				{
					return (view == VulkanContext::ViewType::Scene) ? kHiZSceneViewIndex : kHiZGameViewIndex;
				}

				VulkanHiZ& HiZForFrame(uint32_t viewIndex, uint32_t frameIndex)
				{
					const uint32_t viewSlot = std::min(viewIndex, kHiZViewCount - 1u);
					const uint32_t slot = std::min(frameIndex, static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT - 1));
					return hiZByViewFrame[viewSlot][slot][std::min(hiZReadIndexByViewFrame[viewSlot][slot], 1u)];
				}

				const VulkanHiZ& HiZForFrame(uint32_t viewIndex, uint32_t frameIndex) const
				{
					const uint32_t viewSlot = std::min(viewIndex, kHiZViewCount - 1u);
					const uint32_t slot = std::min(frameIndex, static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT - 1));
					return hiZByViewFrame[viewSlot][slot][std::min(hiZReadIndexByViewFrame[viewSlot][slot], 1u)];
				}

				VulkanHiZ& WritableHiZForFrame(uint32_t viewIndex, uint32_t frameIndex)
				{
					const uint32_t viewSlot = std::min(viewIndex, kHiZViewCount - 1u);
					const uint32_t slot = std::min(frameIndex, static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT - 1));
					return hiZByViewFrame[viewSlot][slot][std::min(hiZReadIndexByViewFrame[viewSlot][slot] ^ 1u, 1u)];
				}

				void MarkHiZWritePending(uint32_t viewIndex, uint32_t frameIndex)
				{
					const uint32_t viewSlot = std::min(viewIndex, kHiZViewCount - 1u);
					const uint32_t slot = std::min(frameIndex, static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT - 1));
					hiZWritePendingSwapByViewFrame[viewSlot][slot] = true;
				}

				void ConfirmHiZWritesSubmitted(uint32_t frameIndex)
				{
					const uint32_t slot = std::min(frameIndex, static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT - 1));
					for (uint32_t viewSlot = 0u; viewSlot < kHiZViewCount; ++viewSlot)
					{
						if (!hiZWritePendingSwapByViewFrame[viewSlot][slot])
						{
							continue;
						}
						// Submission preserves command-buffer order, so the recorded
						// UNDEFINED-to-GENERAL transition now owns the physical layout.
						VulkanHiZ& submittedHiZ = WritableHiZForFrame(viewSlot, slot);
						submittedHiZ.layoutInitialized = true;
						submittedHiZ.layoutTransitionRecorded = false;
						submittedHiZWritesByViewFrame[viewSlot][slot].Confirm(submittedHiZ.history);
					}
				}

				void DiscardRecordedHiZWrites(uint32_t frameIndex, bool preserveSubmittedPrefix = false)
				{
					const uint32_t slot = std::min(frameIndex, static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT - 1));
					for (uint32_t viewSlot = 0u; viewSlot < kHiZViewCount; ++viewSlot)
					{
						VulkanHiZ& discardedHiZ = WritableHiZForFrame(viewSlot, slot);
						discardedHiZ.layoutTransitionRecorded = false;
						hiZWritePendingSwapByViewFrame[viewSlot][slot] = submittedHiZWritesByViewFrame[viewSlot][slot]
							.DiscardUnsubmitted(preserveSubmittedPrefix, discardedHiZ.history);
					}
				}

				bool PromoteCompletedHiZWrite(uint32_t viewIndex, uint32_t frameIndex)
				{
					const uint32_t viewSlot = std::min(viewIndex, kHiZViewCount - 1u);
					const uint32_t slot = std::min(frameIndex, static_cast<uint32_t>(MAX_FRAMES_IN_FLIGHT - 1));
					if (!hiZWritePendingSwapByViewFrame[viewSlot][slot])
					{
						return false;
					}
					hiZReadIndexByViewFrame[viewSlot][slot] ^= 1u;
					hiZWritePendingSwapByViewFrame[viewSlot][slot] = false;
					submittedHiZWritesByViewFrame[viewSlot][slot].Reset();
					return true;
				}

				VulkanHiZ& CurrentHiZ(uint32_t viewIndex)
				{
					return HiZForFrame(viewIndex, currentFrame);
				}

				const VulkanHiZ& CurrentHiZ(uint32_t viewIndex) const
				{
					return HiZForFrame(viewIndex, currentFrame);
				}
				
	// Shadow resources are tracked by live typed demand. The fixed arrays cap
	// descriptor usage, while activeShadowResourceRequest decides how many
	// images and framebuffers each light family actually owns this frame.
	std::array<VulkanImage, MAX_DIRECTIONAL_SHADOW_SLOTS> directionalShadowDepths{};
	std::array<VulkanImage, MAX_DIRECTIONAL_SHADOW_SLOTS> directionalShadowColors{};
	std::array<VkFramebuffer, MAX_DIRECTIONAL_SHADOW_SLOTS> directionalShadowFramebuffers{};
	std::array<uint32_t, MAX_DIRECTIONAL_SHADOW_SLOTS> directionalShadowTextureIndices{};
	std::array<VulkanImage, MAX_SHADOW_RESOURCE_SLOTS> spotShadowDepths{};
	std::array<VulkanImage, MAX_SHADOW_RESOURCE_SLOTS> spotShadowColors{};
	std::array<VkFramebuffer, MAX_SHADOW_RESOURCE_SLOTS> spotShadowFramebuffers{};
	std::array<uint32_t, MAX_SHADOW_RESOURCE_SLOTS> spotShadowTextureIndices{};
	std::array<VulkanImage, MAX_SHADOW_RESOURCE_SLOTS> areaShadowDepths{};
	std::array<VulkanImage, MAX_SHADOW_RESOURCE_SLOTS> areaShadowColors{};
	std::array<VkFramebuffer, MAX_SHADOW_RESOURCE_SLOTS> areaShadowFramebuffers{};
	std::array<uint32_t, MAX_SHADOW_RESOURCE_SLOTS> areaShadowTextureIndices{};
	std::array<VulkanImage, MAX_SHADOW_RESOURCE_SLOTS> pointShadowCubeDepths{};
	std::array<VulkanImage, MAX_SHADOW_RESOURCE_SLOTS> pointShadowCubeColors{};
	std::array<std::array<VkImageView, 6>, MAX_SHADOW_RESOURCE_SLOTS> pointShadowDepthFaceViewsBySlot{};
	std::array<std::array<VkImageView, 6>, MAX_SHADOW_RESOURCE_SLOTS> pointShadowColorFaceViewsBySlot{};
	std::array<std::array<VkFramebuffer, 6>, MAX_SHADOW_RESOURCE_SLOTS> pointShadowFaceFramebuffersBySlot{};
	ShadowResourceRequest activeShadowResourceRequest{};
	std::array<ShadowStorageRegion, MAX_DIRECTIONAL_SHADOW_SLOTS + MAX_SHADOW_RESOURCE_SLOTS> shadowStorageRegions{};
	std::unordered_map<TerraEngine::UUID, ShadowCacheEntry> shadowCacheEntries{};
	// Exact shadow ownership is protected by deviceStateMutex. A recorded write
	// is provisional until its real graphics submission receives a serial.
	TerraEngine::Renderer::ShadowCachePublicationLedger shadowPublicationLedger{1U};
	// Logical static validity and physical lifetime are independent. A reset
	// revokes hits while recorded/submitted users continue charging their bytes.
	TerraEngine::Renderer::ShadowCachePublicationLedger staticShadowPublicationLedger{1U};
	TerraEngine::Renderer::VulkanStaticShadow::StaticShadowLifetimeTracker staticShadowLifetime;
	struct StaticShadowEntry
	{
		VkDevice device = VK_NULL_HANDLE;
		VmaAllocator allocator = VK_NULL_HANDLE;
		TerraEngine::Renderer::ShadowViewKey finalView{}, staticView{};
		TerraEngine::Renderer::VulkanStaticShadow::StaticShadowAllocationOwner owner{};
		VulkanImage depth;
		std::array<VkImageView, 6> faceViews{};
		std::array<VkFramebuffer, 6> framebuffers{};
		std::array<VkImageLayout, 6> layouts{}; // UNDEFINED until actual recording.
		std::uint64_t contentToken = 0, borrowedColorGeneration = 0;
		double priority = 0;
		bool retiring = false;
		bool layoutEstablished = false;
		std::uint64_t initializationCommand = 0;
		// Protected lifetime policy must authorize destruction before this RAII
		// owner leaves the container; unused partial construction is safe too.
		~StaticShadowEntry();
	};
	std::vector<std::unique_ptr<StaticShadowEntry>> staticShadowEntries;
	std::uint64_t nextStaticShadowAllocationGeneration = 1;
	std::uint64_t staticShadowRequestedBudget = 64ULL * 1024ULL * 1024ULL;
	std::uint64_t staticShadowEffectiveBudget = 64ULL * 1024ULL * 1024ULL;
	bool staticShadowBudgetDraining = false, staticShadowMaintenance4Enabled = false;
	VkRenderPass staticShadowLoadRenderPass = VK_NULL_HANDLE;
	// These bounded rings allocate nothing at submit/fence/discard boundaries.
	std::array<std::uint64_t, 128> staticShadowCompletedSubmissions{};
	std::array<std::uint64_t, 256> staticShadowDiscardedCommands{};
	std::array<TerraEngine::Renderer::RendererEfficiencyStaticShadowUse, 256> staticShadowAcceptedSubmissions{};
	std::size_t staticShadowAcceptedCursor = 0;
	std::size_t staticShadowCompletionCursor = 0, staticShadowDiscardCursor = 0;
	void CaptureStaticShadowAllocations(TerraEngine::Renderer::RendererEfficiencyStaticShadowExecution& execution) const;
	bool QueryStaticShadowRequirements(const TerraEngine::Renderer::ShadowViewKey& view,
		TerraEngine::Renderer::StaticShadowAdmissionRequest& result, std::string& reason);
	bool EnsureStaticShadowLoadRenderPass();
	bool CreateStaticShadowEntry(const TerraEngine::Renderer::StaticShadowAdmissionRequest& reservation,
		std::span<const VkImageView> colorViews, double priority, StaticShadowEntry*& result, std::string& reason);
	void RetireStaticShadowEntries() noexcept;
	void ReleaseCompletedStaticShadowEntries() noexcept;
	bool ReleaseStaticShadowEntriesBeforeColorReplacement() noexcept;
	void ReleaseStaticShadowEntriesForTeardown(bool lost) noexcept;
	// Opt-in fixture copies share primary commands and existing completion
	// receipts. Ordinary frames never reserve staging or export pixel data.
	TerraEngine::Renderer::VulkanShadowValidationReadback shadowValidationReadback;
	// Query and staging ownership follows the same actual primary receipts,
	// while retaining an independent pool for isolated lighting-depth intervals.
	TerraEngine::Renderer::VulkanLightingDepthEvidence lightingDepthEvidence;
	bool lightingDepthEvidenceInitialized = false;
	// Initialization belongs to one actual backend lifetime. Unsupported
	// timestamps or failed installed shader inputs must not trigger file I/O
	// and pipeline creation again on every ordinary render frame.
	bool lightingDepthEvidenceInitializationAttempted = false;
	std::uint32_t lightingDepthTimestampValidBits = 0;
	std::uint64_t shadowAllocationGeneration = 1U;
	std::uint64_t nextShadowCommandSerial = 1U, nextShadowContentToken = 1U, nextShadowSubmitSerial = 1U;
	struct ShadowCommandOwnership
	{
		std::uint64_t serial = 0U;
		std::uint32_t frameIndex = 0U;
		std::uint64_t submitSerial = 0U;
		// Empty during production. Validation aborts one complete recorded frame
		// for this operation/step before the existing native submit boundary.
		std::string validationAbortKey;
		TerraEngine::Renderer::RendererEfficiencyFixtureCorrelation validationAbortCorrelation;
		std::uint64_t validationFrameSerial = 0U;
	};
	std::unordered_map<VkCommandBuffer, ShadowCommandOwnership> shadowCommandOwnership;
	std::string lastShadowValidationAbortKey;
	std::string lastShadowValidationIncompletePointFacesKey, lastShadowValidationResourceRecreationKey;
	// A region's most recent token is only a lookup hint. The ledger still
	// verifies actual submission, blocked overwrites and complete exact inputs.
	std::unordered_map<std::uint64_t, std::uint64_t> shadowPhysicalTokenHints;
	std::array<std::vector<std::uint64_t>, MAX_FRAMES_IN_FLIGHT> shadowSubmitReceiptsByFrame;
	void ConfirmShadowWritesSubmitted(std::uint32_t frameIndex, std::span<const VkCommandBuffer> commands);
	void DiscardRecordedShadowWrites(std::uint32_t frameIndex) noexcept;
	void CompleteShadowWrites(std::uint32_t frameIndex) noexcept;
	void ResetShadowPublication(bool allocationReplaced) noexcept;
	VulkanImage ltcAmplitudeTexture;
	VulkanImage ltcInverseTexture;
	uint32_t ltcAmplitudeTextureIndex = 0u;
	uint32_t ltcInverseTextureIndex = 0u;
	VulkanImage environmentIrradianceTexture;
	VulkanImage prefilteredEnvironmentTexture;
	VulkanImage brdfIntegrationTexture;
	uint32_t environmentIrradianceTextureIndex = 0u;
	uint32_t prefilteredEnvironmentTextureIndex = 0u;
	uint32_t brdfIntegrationTextureIndex = 0u;
	VkRenderPass shadowRenderPass = VK_NULL_HANDLE;
	VkPipelineLayout lightingComputePipelineLayout = VK_NULL_HANDLE;
	VkPipeline clusterGridComputePipeline = VK_NULL_HANDLE;
	VkPipeline clusterDepthMaskComputePipeline = VK_NULL_HANDLE;
	// Both variants preserve the global float2/grid ABI. Device limits are
	// captured once per backend lifetime before selecting the 64-lane variant.
	VkPipeline clusterDepthMaskReferenceComputePipeline = VK_NULL_HANDLE;
	bool clusterDepthDeviceLimitsChecked = false;
	bool clusterDepthCooperativeDeviceSupported = false;
	bool clusterDepthReferenceDeviceSupported = false;
	VkPipeline clusterLightCountComputePipeline = VK_NULL_HANDLE;
	VkPipeline clusterLightPrefixComputePipeline = VK_NULL_HANDLE;
	VkPipeline clusterLightFillComputePipeline = VK_NULL_HANDLE;
	VkPipeline lightAnalysisComputePipeline = VK_NULL_HANDLE;
	VkPipeline hiZComputePipeline = VK_NULL_HANDLE;
	VkPipeline vrsComputePipeline = VK_NULL_HANDLE;
	VkPipeline gtaoComputePipeline = VK_NULL_HANDLE;
	VkPipeline gtaoBlurComputePipeline = VK_NULL_HANDLE;
	VkPipelineLayout hiZPipelineLayout = VK_NULL_HANDLE;
	VkPipelineLayout aoPipelineLayout = VK_NULL_HANDLE;
	VkPipelineLayout vrsPipelineLayout = VK_NULL_HANDLE;
	static constexpr uint32_t kStatsViewCount = 2u;
	std::array<VulkanImage, MAX_FRAMES_IN_FLIGHT> ambientOcclusionRawByFrame{};
	std::array<VulkanImage, MAX_FRAMES_IN_FLIGHT> ambientOcclusionBlurredByFrame{};
	std::array<VulkanImage, MAX_FRAMES_IN_FLIGHT> ambientOcclusionHistoryByFrame{};
	uint32_t ambientOcclusionWidth = 0u;
	uint32_t ambientOcclusionHeight = 0u;
	std::array<bool, MAX_FRAMES_IN_FLIGHT> ambientOcclusionHistoryValidByFrame{};


	struct GpuLightAnalysisViewSnapshot
	{
		std::unordered_map<TerraEngine::UUID, GPULightAnalysisRecord> recordsByLightId;
		std::uint32_t visibleCandidateCount = 0u;
		bool valid = false;
	};


	struct TemporalLightSelectionState
	{
		float lastCompositeScore = 0.0f;
		float lastGpuVisibilityScore = 0.0f;
		float lastScreenInfluence = 0.0f;
		std::uint64_t lastSeenFrameSerial = 0u;
		bool retainedLastFrame = false;
		bool shadowedLastFrame = false;
	};


	struct ViewLightingTemporalState
	{
		std::unordered_map<TerraEngine::UUID, TemporalLightSelectionState> lights;
		std::array<TerraEngine::UUID, MAX_SHADOW_RESOURCE_SLOTS> previousShadowOwners{};
		glm::vec3 lastCameraLocalPosition = glm::vec3(0.0f);
		glm::mat4 lastViewMatrix = glm::mat4(1.0f);
		glm::mat4 lastProjectionMatrix = glm::mat4(1.0f);
		std::uint64_t frameSerial = 0u;
		bool valid = false;
	};


	struct ViewDepthHistoryState
	{
		// Hi-Z is built from a depth buffer rendered earlier. The matching
		// view-projection lets resize and camera-change frames fail open instead
		// of hiding visible meshlets with stale depth.
		glm::mat4 lastViewProjectionMatrix = glm::mat4(1.0f);
		// GTAO samples this owned depth copy instead of borrowing the live scene
		// attachment. Each frame slot has its own image so the GPU never reads
		// and overwrites the same history resource while frames overlap.
		std::array<VulkanImage, MAX_FRAMES_IN_FLIGHT> ambientOcclusionDepthByFrame{};
		std::array<glm::mat4, MAX_FRAMES_IN_FLIGHT> ambientOcclusionDepthViewProjectionByFrame{};
		std::array<bool, MAX_FRAMES_IN_FLIGHT> ambientOcclusionDepthValidByFrame{};
		bool valid = false;
	};


	struct LightBudgetApplicationResult
	{
		std::vector<FrameLightCandidate> uploadedCandidates;
		std::vector<FrameLightCandidate> retainedLights;
		FrameBudgetDiagnosticsSnapshot diagnostics;
	};

	static constexpr uint32_t kMaxStatsFrameSlots = 8u;
	static constexpr uint32_t kStatsSlotCount = kStatsViewCount * kMaxStatsFrameSlots;
	std::array<RenderStatsSnapshot, kStatsViewCount> latestStatsByView{};
	std::array<RenderStatsSnapshot, kStatsSlotCount> pendingStatsBySlot{};
	std::array<FrameBudgetDiagnosticsSnapshot, kStatsViewCount> latestBudgetDiagnosticsByView{};
	std::array<FrameBudgetDiagnosticsSnapshot, kStatsSlotCount> pendingBudgetDiagnosticsBySlot{};
	std::array<LightingDiagnosticsSnapshot, kStatsViewCount> latestLightingDiagnosticsByView{};
	struct GpuTimestampViewSample
	{
		bool valid = false;
		float milliseconds = 0.0f;
		std::uint64_t frameId = 0u;
		std::uint32_t latencyFrames = 0u;
		std::string reason;
	};
	// Virtual-geometry timestamp state is separate from the broad per-view GPU
	// timer. A stage stays unavailable until an executor owns an isolated live
	// Vulkan command; prepared CPU packet mirrors never enter this state as work.
	struct VirtualGeometryGpuTimestampStageSample
	{
		TerraEngine::Renderer::VirtualGeometryBackendStage stage =
			TerraEngine::Renderer::VirtualGeometryBackendStage::Traversal;
		TerraEngine::Renderer::VirtualGeometryBackendRoute route =
			TerraEngine::Renderer::VirtualGeometryBackendRoute::None;
		TerraEngine::Renderer::BackendMeasurementAvailability availability =
			TerraEngine::Renderer::BackendMeasurementAvailability::Unavailable;
		std::uint64_t frameNumber = 0u;
		std::uint32_t viewId = 0u;
		std::uint64_t rendererGeneration = 0u;
		std::uint64_t geometryGeneration = 0u;
		std::uint64_t residencyGeneration = 0u;
		std::uint64_t commandGeneration = 0u;
		std::uint32_t firstQuery = 0u;
		bool timestampWritesRecorded = false;
		bool published = false;
		std::string reason;
	};
	static constexpr uint32_t kGpuTimestampQueriesPerView = 2u;
	static constexpr uint32_t kGpuTimestampQueriesPerFrame = kStatsViewCount * kGpuTimestampQueriesPerView;
	static constexpr uint32_t kVirtualGeometryTimestampQueriesPerStage = 2u;
	static constexpr uint32_t kVirtualGeometryTimestampQueriesPerFrame =
		kStatsViewCount
		* static_cast<uint32_t>(TerraEngine::Renderer::Vulkan::kVulkanVirtualGeometryStageCount)
		* kVirtualGeometryTimestampQueriesPerStage;
	static constexpr uint32_t kTotalGpuTimestampQueriesPerFrame =
		kGpuTimestampQueriesPerFrame + kVirtualGeometryTimestampQueriesPerFrame;
	VkQueryPool gpuTimestampQueryPool = VK_NULL_HANDLE;
	float gpuTimestampPeriodNanoseconds = 0.0f;
	bool gpuTimestampQueriesSupported = false;
	std::uint64_t gpuTimestampQueryPoolGeneration = 0u;
	// Exposure timing uses one physical range per actual frame/snapshot owner.
	// The pool is created on first executed effect, never on the legacy path.
	// One aggregate interval and a separate pair for each native stage.
// The extra Testing pair is bounded by the same actual frame/snapshot owner.
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	static constexpr std::uint32_t kPostProcessStagesPerView = 24u;
#else
	static constexpr std::uint32_t kPostProcessStagesPerView = 23u;
#endif
	static constexpr std::uint32_t kPostProcessTimingSlotCount =
		MAX_FRAMES_IN_FLIGHT * MAX_RENDER_SNAPSHOTS_PER_FRAME * kPostProcessStagesPerView;
	struct PostProcessTimestampSlot
	{
		TerraEngine::Renderer::GraphicsSettings::PostProcessTimingSample sample;
		VkCommandBuffer command = VK_NULL_HANDLE;
		VkFence fence = VK_NULL_HANDLE;
		bool occupied = false;
		bool ended = false;
		bool acceptedUnfenced = false;
	};
	VkQueryPool postProcessTimestampQueryPool = VK_NULL_HANDLE;
	// Shader availability belongs to the backend generation. Extent results
	// are bounded because an editor resize can otherwise grow this indefinitely.
	std::uint64_t spatialAAShaderGeneration = 0u;
	std::uint32_t spatialAAInstalledModes = 1u;
	std::vector<std::pair<glm::uvec2, std::uint32_t>> spatialAAExtentModes;
	std::uint64_t postProcessTimestampPoolGeneration = 0;
	std::uint64_t nextPostProcessTimestampCommandSerial = 1;
	std::uint64_t nextPostProcessTimestampSubmitSerial = 1;
	bool postProcessTimestampPoolAttempted = false;
	std::array<PostProcessTimestampSlot, kPostProcessTimingSlotCount> postProcessTimestampSlots{};
	std::array<TerraEngine::Renderer::GraphicsSettings::PostProcessTimingSample, kPostProcessTimingSlotCount> completedPostProcessTimingSamples{};
	std::array<std::array<bool, kStatsViewCount>, MAX_FRAMES_IN_FLIGHT> pendingGpuTimestampWritesByFrame{};
	std::array<std::array<std::uint64_t, kStatsViewCount>, MAX_FRAMES_IN_FLIGHT> pendingGpuTimestampFrameIdsByFrame{};
	std::array<std::array<GpuTimestampViewSample, kStatsViewCount>, MAX_FRAMES_IN_FLIGHT> completedGpuTimestampSamplesByFrame{};
	std::array<std::array<std::array<VirtualGeometryGpuTimestampStageSample, TerraEngine::Renderer::Vulkan::kVulkanVirtualGeometryStageCount>, kStatsViewCount>, MAX_FRAMES_IN_FLIGHT> virtualGeometryGpuTimestampSamplesByFrame{};
	std::vector<TerraEngine::Renderer::VirtualGeometryBackendExecutionReceipt> completedVirtualGeometryExecutionReceipts;
	std::vector<TerraEngine::Renderer::VirtualGeometryBackendMeasurement> completedVirtualGeometryMeasurements;
	// Capability flags are promoted only after a fence-delayed timestamp receipt,
	// never merely because a pipeline or descriptor set was created.
	std::array<bool, TerraEngine::Renderer::Vulkan::kVulkanVirtualGeometryStageCount> completedVirtualGeometryStageEvidence{};
	std::array<std::vector<FrameLightCandidate>, kStatsSlotCount> pendingLightAnalysisCandidatesBySlot{};
	std::array<GpuLightAnalysisViewSnapshot, kStatsViewCount> latestGpuLightAnalysisByView{};
	std::array<ViewLightingTemporalState, kStatsViewCount> lightingTemporalStateByView{};
	std::array<ViewDepthHistoryState, kStatsViewCount> depthHistoryByView{};
	std::array<ClusterValidationSnapshot, MAX_FRAMES_IN_FLIGHT> pendingClusterValidationByFrame{};
	RenderSnapshotHandle activeRenderSnapshot{};
	RenderSnapshotDiagnosticsSnapshot pendingRenderSnapshotDiagnostics{};
	RenderSnapshotDiagnosticsSnapshot latestRenderSnapshotDiagnostics{};
	TerraEngine::Renderer::BackendFrameBreakdown pendingBackendFrameBreakdown{};
	TerraEngine::Renderer::BackendFrameBreakdown latestBackendFrameBreakdown{};
	TerraEngine::Renderer::RendererRecoverySnapshot latestRendererRecoverySnapshot{};
	// NVIDIA diagnostic checkpoints are optional. When available they identify
	// the last GPU stage reached before a device loss; other vendors continue
	// through the same renderer path with this capability disabled.
	bool diagnosticCheckpointsEnabled = false;
	std::uint64_t backendFrameSerial = 0u;
	std::uint64_t rendererRecoveryFrameSerial = 0u;
	std::uint64_t renderSessionGeneration = 1u;
	// Swapchain recreation replaces render-pass, framebuffer, and extent-bound
	// objects without constructing a new Vulkan device. Publications record this
	// identity so the backend can reject roots prepared for retired objects.
	std::uint64_t backendResourceGeneration = 1u;
	ClusterValidationSnapshot previousClusterValidationSnapshot{};
	bool previousClusterValidationSnapshotValid = false;
	std::filesystem::path clusterValidationCapturePath = std::filesystem::path("Tools") / "LightingValidation" / "results" / "latest-cluster-validation.json";
	// Validation capture is opt-in because it keeps large lighting buffers
	// CPU-visible and reads them back after every frame, which is too
	// expensive for normal editor and game sessions.
	bool clusterValidationCaptureEnabled = false;
	bool globalTaskShaderCullingEnabled = true;
	mutable std::mutex statsMutex;

	std::vector<uint32_t> freeTextureIndices;
	std::unordered_map<TerraEngine::UUID, uint32_t> textureIndexMap;
	uint32_t nextTextureIndex = 0;
	struct CachedTextureSampler
	{
		VkSampler handle = VK_NULL_HANDLE;
		std::size_t aliasReferenceCount = 0u;
	};
	struct SampledTextureAlias
	{
		uint32_t descriptorIndex = 0u;
		VkSampler sampler = VK_NULL_HANDLE;
		std::uint64_t imageViewGeneration = 0u;
	};
	// Sampler objects are shared by normalized policy, while every texture/key
	// pair owns its own stable descriptor slot in the existing 1,024-entry heap.
	std::unordered_map<TerraEngine::Renderer::Vulkan::SamplerKey, CachedTextureSampler,
		TerraEngine::Renderer::Vulkan::SamplerKeyHasher> textureSamplerCache;
	std::unordered_map<VulkanSampledTextureAliasKey, SampledTextureAlias,
		VulkanSampledTextureAliasKeyHasher> sampledTextureAliases;
	std::unordered_map<TerraEngine::UUID, std::uint64_t> textureViewGenerations;

	std::vector<uint32_t> freeMaterialIndices;
	std::unordered_map<TerraEngine::UUID, uint32_t> materialIndexMap;
	std::unordered_map<TerraEngine::UUID, std::shared_ptr<const Material>> materialSourceOwners;
	// These owners describe textures actually uploaded for the material. A null
	// dependency means native fallback pixels were selected, never authored proof.
	std::unordered_map<TerraEngine::UUID, std::vector<std::pair<TerraEngine::UUID, std::shared_ptr<const Texture>>>> materialTextureSourceOwners;
	uint32_t nextMaterialIndex = 0;

	std::vector<uint32_t> freeBufferIndices;
	uint32_t nextBufferIndex = 0;

	bool CreateGlobalDescriptorResources();
	void CreateMaterialBufferResources();
	void CreateCullingBufferResources();
		void CreateLightingBufferResources();
		void CreateIndirectDrawResources();
		void CreateEnvironmentLightingResources();
		void DestroyEnvironmentLightingResources();
		void CreateAmbientOcclusionResources();
		void DestroyAmbientOcclusionResources();
		bool EnsureShadowRenderResources(const ShadowResourceRequest& request);
	// Payload construction is worker-safe. These functions own protected map,
	// write, flush and successful-mirror publication, using existing slot fences.
	bool UploadLightingData(const TerraEngine::Renderer::VulkanLightingUpload::CanonicalBlock& lights,
		RenderViewType view, std::uint32_t output, bool forceFull,
		TerraEngine::Renderer::RendererEfficiencyLightingUploadEvidence& evidence);
	bool UploadLightAnalysisInputData(const TerraEngine::Renderer::VulkanLightingUpload::CanonicalBlock& lights,
		RenderViewType view, std::uint32_t output, bool forceFull,
		TerraEngine::Renderer::RendererEfficiencyLightingUploadEvidence& evidence);
	bool UploadCanonicalLighting(const TerraEngine::Renderer::VulkanLightingUpload::CanonicalBlock& lights,
		TerraEngine::Renderer::VulkanLightingUpload::Purpose purpose, RenderViewType view,
		std::uint32_t output, bool forceFull,
		TerraEngine::Renderer::RendererEfficiencyLightingUploadEvidence& evidence);
	void ResetLightingUploadMirrors();
			bool PrepareDepthForCompute(VkCommandBuffer cmd, VkImage sourceDepthImage, VkImageView depthView, bool updateGlobalDepthDescriptor);
			void RestoreDepthForAttachment(VkCommandBuffer cmd, VkImage sourceDepthImage);
			void StoreAmbientOcclusionDepthHistory(VkCommandBuffer cmd, VkImage sourceDepthImage, VkExtent2D sourceDepthExtent, uint32_t viewIndex, const glm::mat4& viewProjection);
			bool GenerateHiZPyramid(VulkanHiZ& hiZ, VkCommandBuffer cmd, VkImage sourceDepthImage, VkImageView depthView, VkExtent2D sourceDepthExtent, uint32_t snapshotSlotIndex, const VulkanHiZHistoryMetadata& completedHistory, VkImageView coverageDepthSeed = VK_NULL_HANDLE);
			bool GenerateAmbientOcclusion(VkCommandBuffer cmd, const FrameCullingDataGPU& frameData, uint32_t snapshotSlotIndex, VkImageView sampledDepthView);
		void GenerateVRSImage(VkCommandBuffer cmd, VkImageView colorView);
	
		void PublishVirtualGeometryGpuPacketResources(
			VkCommandBuffer commandBuffer,
			const TerraEngine::Renderer::RenderViewPresentationInput& presentation,
			const TerraEngine::Renderer::RenderFramePublication& publication,
			std::uint32_t publicationViewIndex,
			RenderViewType viewType,
			std::uint32_t viewId,
			std::uint64_t frameId,
			std::uint32_t statsSlotIndex,
			std::uint32_t lightDataOffset,
			std::uint32_t clusterDataOffset,
			std::uint32_t lightIndexOffset);
		void DestroyVirtualGeometryGpuPacketResources(VirtualGeometryGpuPacketFrameResources& resources);
		bool EnsureVulkanVirtualGeometryExecutorPipeline();
		void DestroyVulkanVirtualGeometryExecutorPipeline();
		bool EnsureVulkanVirtualGeometryProductionDecodePipeline();
		void DestroyVulkanVirtualGeometryProductionDecodePipeline();
		void PrepareVulkanVirtualGeometryProductionDecode(
			const TerraEngine::Renderer::RenderViewPresentationInput& presentation);
		void CompleteVulkanVirtualGeometryProductionDecode(std::uint32_t frameIndex);
	bool EnsureVulkanVirtualGeometryVisibilityPipelines();
	VkPipeline EnsureVulkanVirtualGeometryCompositePipeline(
		VkRenderPass renderPass);
	void DestroyVulkanVirtualGeometryVisibilityPipelines();
		void ResetMeshletCounters(uint32_t statsSlotIndex);
	

	uint32_t GetSnapshotLightDataOffset(uint32_t slotIndex) const { return slotIndex * MAX_GLOBAL_LIGHTS; }
	uint32_t GetSnapshotLightAnalysisInputOffset(uint32_t slotIndex) const { return slotIndex * MAX_GLOBAL_LIGHTS; }
	uint32_t GetSnapshotClusterDataOffset(uint32_t slotIndex) const { return slotIndex * MAX_LIGHT_CLUSTERS; }

	uint32_t GetSnapshotLightIndexOffset(uint32_t slotIndex) const { return slotIndex * MAX_LIGHT_INDEX_ENTRIES; }

	uint32_t GetSnapshotClusterDepthOffset(uint32_t slotIndex) const { return slotIndex * kLightingClusterDimX * kLightingClusterDimY; }
	// ReserveIndirectDrawCommands returns a non-overlapping current-frame range
	// after growing the slot's backing allocation when the real command count
	// exceeds retained capacity. Call it before recording a view's commands.
	bool ReserveIndirectDrawCommands(
		std::size_t commandCount,
		std::uint32_t& commandOffset);
	void UpdateFrameCullingData(uint32_t statsSlotIndex, const FrameCullingDataGPU& frameData);
	LightBudgetApplicationResult ApplyFrameLightBudgets(
		const TerraEngine::Renderer::RenderViewPresentationInput& presentation,
		RenderViewType viewType);
	MeshletCullingCountersGPU ReadMeshletCounters(uint32_t statsSlotIndex) const;
	uint32_t GetStatsSlotIndex(uint32_t frameIndex, VulkanContext::ViewType view) const;
	void RecordPendingStats(uint32_t statsSlotIndex, const RenderStatsSnapshot& snapshot);
	void RecordPendingBudgetDiagnostics(uint32_t statsSlotIndex, const FrameBudgetDiagnosticsSnapshot& snapshot);
	void RecordPendingLightAnalysisCandidates(uint32_t statsSlotIndex, const std::vector<FrameLightCandidate>& candidates);
	void PublishCompletedFrameStats(uint32_t frameIndex);
	RenderStatsSnapshot GetLatestStats(RenderViewType viewType) const;
	FrameBudgetDiagnosticsSnapshot GetLatestBudgetDiagnostics(RenderViewType viewType) const;
	LightingDiagnosticsSnapshot GetLatestLightingDiagnostics(RenderViewType viewType) const;
	GpuLightAnalysisViewSnapshot GetLatestGpuLightAnalysis(RenderViewType viewType) const;
	void RecordPendingClusterValidationSnapshot(uint32_t frameIndex, const ClusterValidationSnapshot& snapshot);
	ClusterValidationSnapshot ReadCompletedClusterValidationSnapshot(uint32_t frameIndex) const;
	void WriteClusterValidationCapture(const ClusterValidationSnapshot& snapshot, const FrameBudgetDiagnosticsSnapshot& diagnostics) const;

	uint32_t AllocateTextureIndex();
	void UpdateGlobalTexture(uint32_t index, const VulkanImage& image);
	[[nodiscard]] TerraEngine::Renderer::Vulkan::SamplerKey NormalizeTextureSampler(
		const TerraEngine::Terrain::TerrainSurfaceSamplerRequest& request) const noexcept;
	[[nodiscard]] VkSampler AcquireCachedTextureSampler(
		const TerraEngine::Renderer::Vulkan::SamplerKey& key);
	void ReleaseCachedTextureSampler(const TerraEngine::Renderer::Vulkan::SamplerKey& key);
	[[nodiscard]] uint32_t AcquireSampledTextureAlias(
		TerraEngine::UUID textureId,
		const TerraEngine::Renderer::Vulkan::SamplerKey& key);
	// The caller holds the descriptor lock and has already completed GPU readers.
	void WriteSampledTextureAliasesAfterIdle(TerraEngine::UUID textureId, const VulkanImage& image);
	bool RetireSampledTextureAliases(TerraEngine::UUID textureId);
	void WriteGlobalTextureAlias(uint32_t index, VkImageView view, VkSampler sampler);
	// Caller has already proven completion at its existing protected boundary.
	// Failure leaves every owner alive; this helper performs no additional wait.
	bool RetireGlobalTextureDescriptorSlotsAfterIdle(std::span<const std::uint32_t> indices);

	uint32_t AllocateBufferIndex();
	bool UpdateGlobalBuffer(uint32_t index, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize range);
	// Returns actual publication success so a grouped draw cannot trust a silent
	// descriptor rejection after its instance bytes were uploaded.
	bool UpdateGlobalBufferForFrame(
		uint32_t frameIndex,
		uint32_t index,
		VkBuffer buffer,
		VkDeviceSize offset,
		VkDeviceSize range,
		bool frameSlotKnownIdle = false);
	bool UpdateGlobalHiZ(uint32_t frameIndex);
	bool WaitForDescriptorMutationIdle();
	// Failed upload submissions retain their buffers until existing idle or terminal cleanup proves safety.
	std::vector<VulkanBuffer> ambiguousUploadBuffers;
	std::vector<VulkanImage> ambiguousUploadImages;
	void RetainAmbiguousUpload(VulkanImage& image) noexcept;
	void RetainAmbiguousUpload(VulkanBuffer& buffer) noexcept;
	void ReleaseAmbiguousUploadsAfterIdle() noexcept;

	uint32_t AllocateMaterialIndex();

	// Editor / Offscreen Resources

	struct PushConstants {
		alignas(16) glm::mat4 viewProj;
		alignas(16) glm::mat4 model;
		uint32_t materialIndex;
		uint32_t meshDataIndex;
		uint32_t textureIndex;
		uint32_t vrsActive;
		uint32_t taskCullingEnabled;
		uint32_t statsSlotIndex;
		float cullingEpsilon;
		uint32_t lightDataOffset;
		uint32_t clusterDataOffset;
		uint32_t lightIndexOffset;
		uint32_t indirectDrawOffset;
		uint32_t virtualMeshletOffset;
		uint32_t virtualMeshletCount;
		uint32_t selectedVirtualLod;
		uint32_t virtualGeometryFlags;
		uint32_t selectedVirtualClusterOffset;
		uint32_t selectedVirtualClusterCount;
		uint32_t selectedVirtualPageNeedOffset;
		uint32_t selectedVirtualPageNeedCount;
		uint32_t virtualGeometryPacketBufferIndex;
		uint32_t virtualGeometryBatchBufferIndex;
		// Page payload identity is carried in push constants so task, mesh, and
		// fragment stages all agree which virtual-geometry page source produced
		// the currently emitted meshlets.
		uint32_t virtualGeometryPagePayloadBufferIndex;
		uint32_t virtualGeometryPayloadSource;
		uint32_t virtualGeometryEmittedSource;
		uint32_t virtualGeometryPagePayloadByteOffset;
		uint32_t virtualGeometryPagePayloadByteSize;
		uint32_t virtualGeometryPacketDescriptorIndex;
		// Editor-only tint is part of the default mesh push-constant contract so
		// every default shader stage observes the same byte layout.
		alignas(16) glm::vec4 editorTint = glm::vec4(0.0f);
	};
	static_assert(sizeof(PushConstants) == 256u, "Default mesh push constants must stay byte-compatible with Default.task/mesh/frag.hlsl.");


	struct OffscreenResources {
		VkImage image = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		VkSampler sampler = VK_NULL_HANDLE;
		VkImage depthImage = VK_NULL_HANDLE;
		VmaAllocation depthAllocation = VK_NULL_HANDLE;
		VkImageView depthView = VK_NULL_HANDLE;
		// Every Scene, Game, and dedicated capture target owns the typed identity
		// image required by the conventional default fragment variant.
		ConventionalVisibilityIdentityAttachment visibilityIdentity;
		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		// Each offscreen target owns its real framebuffer extent. MCP capture
		// targets can differ from the editor swapchain, so readback must consult
		// this field instead of assuming every target is swapchain-sized.
		VkExtent2D extent{0u, 0u};
		// Vulkan may recycle the same numeric VkImageView/VkSampler handles after a
		// resize. The editor uses this monotonic identity to refresh its ImGui
		// descriptor even when comparing the raw handles would report no change.
		std::uint64_t generation = 0u;
		// Published only after this target records its conventional pass. Async
		// identity copies reject a frame/session mismatch before mapping pixels.
		std::uint64_t identityFrameId = 0u;
		// Color and visibility identity can be produced at different extents.
		// Scaled Game views publish full-size color without a fake ID frame.
		std::uint64_t colorFrameId = 0u;
		std::uint64_t identityRendererGeneration = 0u;
		std::uint64_t identityOriginGeneration = 0u;
		std::uint64_t identitySpatialGeneration = 0u;
		std::uint64_t identityResidencyGeneration = 0u;
		// Published only by actual successful queue submission. Keeping this on
		// the image owner also retains retired descriptor content until retirement.
		std::optional<TerraEngine::Renderer::Vulkan::SceneViewContentStamp> sceneContentStamp;
	};
	OffscreenResources sceneView;
	OffscreenResources gameView;
	OffscreenResources captureView;
	struct RetiredOffscreenResourceSet
	{
		OffscreenResources resources;
		std::optional<VulkanContext::ViewType> editorView;
		std::uint64_t replacementGeneration = 0;
		std::uint64_t retireAfterSerial = 0;
		bool editorDescriptorAcknowledged = false;
	};
	std::deque<RetiredOffscreenResourceSet> retiredOffscreenResources;
	// Recorded content receipts remain private until the exact command reaches
	// a successful queue submit. No pointer to a mutable publication escapes.
	struct PendingSceneViewContent
	{
		VkCommandBuffer command = VK_NULL_HANDLE;
		VkImageView imageView = VK_NULL_HANDLE;
		std::uint64_t targetGeneration = 0;
		TerraEngine::Renderer::Vulkan::SceneViewContentStamp stamp;
	};
	std::vector<PendingSceneViewContent> pendingSceneViewContent;
	std::uint64_t sceneViewContentSerial = 0;
	bool RecordSceneViewContent(VkCommandBuffer command, const OffscreenResources& target,
		const TerraEngine::Renderer::Vulkan::SceneViewContentStamp& stamp) noexcept;
	void MarkSceneViewContentCommandsSubmitted(std::span<const VkCommandBuffer> commands) noexcept;
	void DiscardSceneViewContentCommands(std::span<const VkCommandBuffer> commands) noexcept;
	// Finished-image allocations are separate from raw targets. Their ownership
	// survives viewport descriptor replacement and asynchronous image readback.
	using PostProcessTargetKey = TerraEngine::Renderer::Vulkan::PostProcessTargetKey;
	using PostProcessTargetBundle = TerraEngine::Renderer::Vulkan::PostProcessTargetBundle;
	using PostProcessTargetRequest = TerraEngine::Renderer::Vulkan::PostProcessTargetRequest;
	std::map<PostProcessTargetKey, std::unique_ptr<PostProcessTargetBundle>> postProcessTargets;
	// Unpublished candidates never appear in capture, diagnostics or submission.
	std::map<PostProcessTargetKey, std::unique_ptr<PostProcessTargetBundle>> preparedPostProcessTargets;
	// Transient editor presentation choice. It never changes camera effects.
	bool sceneViewRawPreviewRequested = false;
	std::list<std::unique_ptr<PostProcessTargetBundle>> retiredPostProcessTargets;
	std::uint64_t nextPostProcessTargetGeneration = 1;
	std::array<TerraEngine::Renderer::Vulkan::PostProcessFrameCompletion, MAX_FRAMES_IN_FLIGHT> postProcessFrameCompletion{};
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	TerraEngine::Renderer::Vulkan::PostProcessTargetFailure postProcessTargetFailure = TerraEngine::Renderer::Vulkan::PostProcessTargetFailure::None;
#endif

	VkDescriptorSet offscreenDescriptorSet = VK_NULL_HANDLE;
	VkRenderPass offscreenRenderPass = VK_NULL_HANDLE;
	// Editor scene/game views store linear lighting before ImGui presents them.
	// A higher precision format prevents dark point-light falloff from being
	// quantized into visible bands while still allowing a conservative fallback.
	VkFormat offscreenColorFormat = VK_FORMAT_UNDEFINED;

	std::unordered_map<TerraEngine::UUID, VulkanMesh> meshCache;
	std::uint64_t nextMeshAllocationGeneration = 1U;
	std::uint64_t nextIndexedAllocationGeneration = 1U;
	struct ShadowAuthoredPageResource {
		TerraEngine::UUID meshId = TerraEngine::EMPTY_UUID;
		std::shared_ptr<const Mesh> retainedMesh;
		std::uint64_t cpuPublicationGeneration = 0U, allocationGeneration = 0U;
		std::vector<TerraEngine::Renderer::Vulkan::ShadowAuthoredPageSegment> segments;
		VulkanBuffer payload{};
		std::uint32_t bindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
	};
	std::vector<ShadowAuthoredPageResource> shadowAuthoredPageResources;
	std::uint64_t nextShadowPageAllocationGeneration = 1U;
	std::unordered_map<TerraEngine::UUID, VulkanImage> textureCache;
	// Pipelines keyed by RenderPass then PipelineKey (ShaderID + Flags)
	std::unordered_map<VkRenderPass, std::unordered_map<PipelineKey, VulkanPipeline, PipelineKeyHash>> pipelineCache;
	// Register only actual successfully created native passes and erase on
	// retirement/handle reuse. Requested samples do not prove native state.
	std::unordered_map<VkRenderPass, IndexedRasterPassCompatibility> indexedRasterPasses;
	// A stable device-owned render pass permits reuse across view resizes.
	VkRenderPass indexedMsaaRenderPass = VK_NULL_HANDLE;
	// Both passes have a rate attachment. The first uses single-sample
	// coverage, the second uses four-sample coverage with native resolves.
	std::array<VkRenderPass, 2> gameViewRateRenderPasses{};
	// Opaque four-sample STORE variants live until all targets retire.
	std::array<VkRenderPass, 2> waterMsaaRenderPasses{};
	std::uint64_t indexedMsaaShaderGeneration = 0u;
	bool indexedMsaaShaderReady = false;
	std::uint64_t lensShaderGeneration = 0u;
	std::uint32_t installedCameraEffectMask = 0u;
	std::uint64_t temporalShaderGeneration = 0u;
	bool temporalShadersReady = false;
	struct IndexedRasterPreparationState;
	std::shared_ptr<IndexedRasterPreparationState> indexedRasterPreparation;
	std::uint64_t indexedRasterShaderGeneration = 0;
	bool indexedRasterShaderInstalled = false;

	VulkanImage defaultTexture;
	// This owner is uploaded and transitioned during protected initialization;
	// cleanup revokes the proof before destroying any descriptor/image owners.
	bool defaultTextureShaderReadable = false;
	VulkanImage defaultNormalTexture;
	VulkanImage defaultMaterialMaskTexture;
	std::vector<std::vector<VkCommandPool>> workerCommandPools; // Per-frame command pools for worker threads
	std::vector<std::vector<std::vector<VkCommandBuffer>>> workerCommandBuffers; // Per-frame, per-worker secondary command buffers
	// Exact signatures are attached to individual fence-owned secondary buffers.
	// A buffer remains reusable only while its render-pass inheritance, pipelines,
	// descriptors, push constants, and indirect-buffer identities are unchanged.
	std::unordered_map<VkCommandBuffer, std::uint64_t>
		reusableSecondaryCommandSignatures;
	// Track additional primary command buffers allocated when rendering multiple
	// cameras per frame so they can be freed after the frame fence completes.
	std::vector<std::vector<VkCommandBuffer>> extraPrimaryCommandBuffers;
	std::vector<std::vector<VkCommandBuffer>> pendingPrimaryCommandBuffers;
	// Tracks whether the per-frame pending primary list has already been
	// submitted to the graphics queue. This is separate from editorRenderSubmitted,
	// which only describes the UI wait-semaphore chain.
	std::vector<std::uint8_t> pendingPrimaryCommandBuffersSubmitted;
	std::vector<std::vector<VulkanBuffer>> retiredBuffersByFrame;
	// Animation resources are frame-slot owned, never animator owned. A single
	// descriptor set/resource table services every compatible packet in one
	// immutable generation, which prevents crowd scenes from allocating Vulkan
	// descriptors or submitting queues per animated instance.
	struct VulkanAnimationPoseHistoryIdentity
	{
		std::uint64_t stableInstanceId = 0U;
		std::uint64_t localPoseOffsetBytes = 0U;
		std::uint32_t jointCount = 0U;
		std::uint32_t skeletonGeneration = 0U;
		std::uint32_t programGeneration = 0U;

		auto operator<=>(const VulkanAnimationPoseHistoryIdentity&) const = default;
	};
	struct VulkanAnimationFrameResources
	{
		std::array<VulkanBuffer, TerraEngine::Animation::kGpuAnimationDescriptorBindingCount> buffers{};
		std::array<VkDeviceSize, TerraEngine::Animation::kGpuAnimationDescriptorBindingCount> capacities{};
		TerraEngine::Renderer::Vulkan::VulkanAnimationDescriptorSetPlan descriptorPlan{};
		TerraEngine::Renderer::Vulkan::VulkanAnimationComputeUploadPlan
			computeUploadPlan{};
		std::uint32_t planGeneration = 0U;
		std::uint32_t rendererGeneration = 0U;
		std::uint64_t frameId = 0U;
		std::uint64_t submissionSerial = 0U;
		std::uint32_t recordedDispatchCount = 0U;
		// These set-0/binding-9 slots are owned by the frame resource, not an
		// animator. Conventional graphics shaders receive them through copied
		// push constants and never need the compute-only set-1 descriptors.
		std::uint32_t generationRecordsBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t workPacketsBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t paletteMatricesBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t morphOutputsBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t graphicsBridgeBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		VulkanBuffer graphicsBridgeBuffer{};
		VkDeviceSize graphicsBridgeCapacityBytes = 0U;
		// Hold-last is safe only when this completed frame slot still contains the
		// same animator/layout sequence. A changed packet order or cooked generation
		// forces the local-pose buffer back to its stateless bind-pose sentinel.
		std::vector<VulkanAnimationPoseHistoryIdentity> poseHistoryIdentities;
		// Frame-slot scratch survives its fence cycle. The pose-history vector is
		// rebuilt every active frame, so retaining capacity avoids allocator traffic.
		// The graphics bridge is authored directly in its persistently mapped buffer.
		std::vector<VulkanAnimationPoseHistoryIdentity> poseHistoryScratch;
		// Retaining the immutable cooked payload proves both content identity and
		// lifetime for frame-slot upload reuse. A buffer growth or renderer recovery
		// clears this owner before any later plan can skip its resident upload.
		std::shared_ptr<const TerraEngine::Animation::GpuAnimationResidentPayloads>
			residentPayloadOwner;
		bool live = false;
		bool completionPending = false;
	};
	// CPU fallback palettes are graphics inputs only. Keeping them separate from
	// compute resources prevents a CPU animator from fabricating GPU dispatches
	// or overwriting a Hybrid/GPU palette in the same frame.
	struct VulkanCpuAnimationFrameResources
	{
		VulkanBuffer paletteBuffer{};
		VulkanBuffer morphWeightBuffer{};
		VulkanBuffer graphicsBridgeBuffer{};
		VkDeviceSize paletteCapacityBytes = 0U;
		VkDeviceSize morphWeightCapacityBytes = 0U;
		VkDeviceSize graphicsBridgeCapacityBytes = 0U;
		std::uint32_t paletteBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t morphWeightBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t graphicsBridgeBindlessIndex = INVALID_BINDLESS_BUFFER_INDEX;
		std::uint64_t frameId = 0U;
		std::uint64_t rendererGeneration = 0U;
		// Frame slots return only after their Vulkan fence completes. Reusing these
		// CPU vectors removes three allocations per active frame without sharing
		// mutable upload memory with another in-flight slot.
		std::vector<TerraEngine::Animation::GpuAnimationPaletteRecord>
			paletteUploadScratch;
		std::vector<float> morphWeightUploadScratch;
		std::vector<VulkanGpuAnimationGraphicsRecord> bridgeUploadScratch;
		bool live = false;
	};
	VkDescriptorSetLayout animationDescriptorSetLayout = VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> animationDescriptorSets;
	// Animation compute shares the existing global descriptor set at set 0 and
	// keeps its frame-owned storage buffers at set 1. The pending plan is an
	// immutable render-system publication; it is retained only until the first
	// primary command buffer records it for the current frame slot.
	TerraEngine::Renderer::Vulkan::VulkanAnimationComputePipelines animationComputePipelines{};
	TerraEngine::Renderer::Vulkan::VulkanAnimationCommandPlan pendingAnimationCommandPlan{};
	std::shared_ptr<const TerraEngine::Animation::GpuAnimationPlan> pendingAnimationImmutablePlan;
	// A renderer-side permutation proof allows grouped instance records to use
	// their sealed packet selectors directly instead of resolving every command
	// back through persistent/dynamic pages a second time.
	bool pendingAnimationFullImmutablePlanCoverage = false;
	std::uint64_t pendingAnimationFrameId = 0U;
	bool animationComputeRecordedForCurrentFrame = false;
	bool animationComputeSubmissionMarkedForCurrentFrame = false;
	std::uint32_t recordedAnimationDispatchCountForCurrentFrame = 0U;
	struct VulkanAnimationCompletion
	{
		std::uint64_t frameId = 0U;
		std::uint32_t planGeneration = 0U;
		std::uint32_t rendererGeneration = 0U;
		std::uint64_t submissionSerial = 0U;
		std::uint32_t recordedDispatchCount = 0U;
	};
	std::vector<VulkanAnimationFrameResources> animationFrameResources;
	std::vector<VulkanCpuAnimationFrameResources> cpuAnimationFrameResources;
	std::deque<VulkanAnimationCompletion> completedAnimationGenerations;
	std::shared_ptr<const TerraEngine::Renderer::CpuAnimationDeformationPlan>
		pendingCpuAnimationPlan;
	TerraEngine::Renderer::AnimationGpuBackendExecutionSnapshot
		latestAnimationGpuBackendExecution{};
	std::uint64_t nextAnimationSubmissionSerial = 1U;
	// Graphics sees exactly one current-frame animation bridge buffer. The
	// inactive sentinel preserves dormant/static paths without stale indexing.
	std::uint32_t activeAnimationGraphicsBufferIndex = INVALID_BINDLESS_BUFFER_INDEX;
	std::uint32_t activeCpuAnimationGraphicsBufferIndex =
		INVALID_BINDLESS_BUFFER_INDEX;
	// Animated virtual geometry owns a second compute envelope after animation
	// evaluation. Canonical demanded-page bytes and output arenas are
	// frame-fence owned; no
	// material shader or animator owns Vulkan resources in this path.
	struct VulkanDeformationFrameResources
	{
		std::array<VulkanBuffer,
			TerraEngine::Renderer::Vulkan::
				kVulkanDeformationDescriptorBindingCount> buffers{};
		std::array<VkDeviceSize,
			TerraEngine::Renderer::Vulkan::
				kVulkanDeformationDescriptorBindingCount> capacities{};
		TerraEngine::Renderer::Vulkan::
			VulkanDeformationDescriptorSetPlan descriptorPlan{};
		struct GraphicsGroup
		{
			std::uint64_t stableInstanceId = 0u;
			TerraEngine::UUID meshId = TerraEngine::EMPTY_UUID;
			// The bridge stores each owner/mesh slice contiguously. Draw push
			// constants carry this word offset so shaders never scan other owners.
			std::uint32_t headerWordOffset = 0u;

			bool operator==(const GraphicsGroup&) const noexcept = default;
		};
		struct GraphicsGroupBuildRange
		{
			std::uint64_t stableInstanceId = 0u;
			TerraEngine::UUID meshId = TerraEngine::EMPTY_UUID;
			std::size_t begin = 0u;
			std::size_t count = 0u;
		};
		struct GraphicsGroupKey
		{
			std::uint64_t stableInstanceId = 0u;
			TerraEngine::UUID meshId = TerraEngine::EMPTY_UUID;

			bool operator==(const GraphicsGroupKey&) const noexcept = default;
		};
		struct GraphicsGroupKeyHash
		{
			std::size_t operator()(const GraphicsGroupKey& key) const noexcept
			{
				// Deformation upload already visits every owner/mesh group. Retaining
				// this exact index lets each rendered view perform only a lookup,
				// rather than rebuilding another large map before drawing.
				std::size_t hash = std::hash<std::uint64_t>{}(
					key.stableInstanceId);
				hash ^= std::hash<TerraEngine::UUID>{}(key.meshId)
					+ static_cast<std::size_t>(0x9e3779b9u)
					+ (hash << 6u) + (hash >> 2u);
				return hash;
			}
		};
		// StaticPageUploadRecord contains only cooked demanded-page facts. Pose and
		// frame generations deliberately stay out of this cache so a new animation
		// publication still rebuilds the small dynamic work records every frame.
		struct StaticPageUploadRecord
		{
			TerraEngine::Renderer::StaticPageKey key{};
			std::uint32_t blobBase = 0u;
			std::uint32_t packedVertexByteOffset = 0u;
			std::uint32_t skinRecordByteOffset = 0u;
			std::uint32_t morphDeltaByteOffset = 0u;
			std::uint32_t jointPaletteByteOffset = 0u;
			std::uint32_t vertexCount = 0u;
			std::uint32_t jointCount = 0u;
			std::uint32_t morphTargetCount = 0u;
			float geometricError = 0.0f;
			float deformationError = 0.0f;
			std::array<float, 4u> positionOffset{};
			std::array<float, 4u> positionScale{};
		};
		std::vector<GraphicsGroup> graphicsGroups;
		// Frame-slot scratch retains capacity after its fence completes. Crowd group
		// membership is rebuilt from the immutable plan, but allocator traffic and
		// stable lookup rehashing are avoided on unchanged frames.
		std::vector<GraphicsGroupBuildRange> graphicsGroupBuildScratch;
		std::vector<GraphicsGroup> graphicsGroupsScratch;
		std::vector<std::uint32_t> graphicsBridgeScratch;
		std::unordered_map<GraphicsGroupKey, std::uint32_t,
			GraphicsGroupKeyHash> graphicsGroupOffsets;
		struct GraphicsGroupSlotHint
		{
			std::uint64_t stableInstanceId = 0u;
			TerraEngine::UUID meshId = TerraEngine::EMPTY_UUID;
			std::uint32_t headerWordOffset = 0u;
			bool ambiguous = false;
		};
		// Dense animator slots use direct validated hints. Sparse or multi-mesh
		// owners fall back to the exact owner/mesh hash map above.
		std::vector<GraphicsGroupSlotHint> graphicsGroupSlotHints;
		// This value changes whenever owner/mesh-to-bridge offsets change. Render
		// setup caches combine it with view evidence instead of rescanning the map.
		std::uint64_t graphicsGroupSignature = 0u;
		std::vector<TerraEngine::Renderer::DeformedPageKey> workKeys;
		std::vector<StaticPageUploadRecord> staticPageUploads;
		VkDeviceSize staticPageByteCount = 0u;
		bool staticPageUploadValid = false;
		VulkanBuffer graphicsBridgeBuffer{};
		VkDeviceSize graphicsBridgeCapacityBytes = 0u;
		std::uint32_t currentVerticesBindlessIndex =
			INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t boundsBindlessIndex =
			INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t refinementBindlessIndex =
			INVALID_BINDLESS_BUFFER_INDEX;
		std::uint32_t graphicsBridgeBindlessIndex =
			INVALID_BINDLESS_BUFFER_INDEX;
		std::uint64_t frameId = 0u;
		std::uint64_t rendererGeneration = 0u;
		bool live = false;
	};
	VkDescriptorSetLayout deformationDescriptorSetLayout =
		VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> deformationDescriptorSets;
	std::vector<VulkanDeformationFrameResources>
		deformationFrameResources;
	TerraEngine::Renderer::Vulkan::
		VulkanDeformationComputePipelines deformationComputePipelines{};
	TerraEngine::Renderer::Vulkan::
		VulkanDeformationCommandPlan pendingDeformationCommandPlan{};
	std::shared_ptr<const TerraEngine::Renderer::GpuDeformationPlan>
		pendingDeformationImmutablePlan;
	bool deformationComputeRecordedForCurrentFrame = false;
	std::uint32_t recordedDeformationDispatchCountForCurrentFrame = 0u;
	std::uint32_t activeDeformationGraphicsBufferIndex =
		INVALID_BINDLESS_BUFFER_INDEX;
	std::vector<std::vector<size_t>> workerBufferUsage; // Tracks next available secondary buffer index per worker per frame
	std::atomic_bool swapchainImageAcquired = false;
	// A descriptor-safety flush may submit a runtime prefix and consume the
	// acquire semaphore before EndFrame. Image ownership remains active, while
	// this flag prevents the final submit from waiting the binary semaphore twice.
	std::atomic_bool swapchainAcquireWaitConsumed = false;
	std::atomic_bool skipFrame = false;
	// Vulkan device loss invalidates the live device and its queues. Swapchain
	// recreation cannot repair that state, so latch it once and make frame
	// entry points return quietly instead of retrying failed queue work.
	std::atomic_bool deviceLost = false;
	std::atomic_bool deviceLostLogged = false;
	std::atomic_bool editorRenderSubmitted = false;
	uint32_t acquiredImageIndex = 0;

	// Each record owns every Vulkan object needed by one asynchronous copy. GPU
	// resources remain alive after a client timeout until its fence proves that
	// the queue has stopped using them.
	struct VulkanReadbackRequest {
		// Result delivery moves its strings out; retain independent correlation
		// until the native fence releases physical ownership after a timeout.
		std::string admissionId;
		TerraEngine::Renderer::RenderCaptureResult completion;
		RenderViewType viewType = RenderViewType::Game;
		VkImage sourceImage = VK_NULL_HANDLE;
		VkBuffer stagingBuffer = VK_NULL_HANDLE;
		VmaAllocation stagingAllocation = VK_NULL_HANDLE;
		VkFence fence = VK_NULL_HANDLE;
		VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
		VkCommandPool commandPool = VK_NULL_HANDLE;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
		// The live target can follow the dock size while automation requires an
		// exact output size. Preserve both dimensions until encoding completes.
		std::uint32_t requestedWidth = 0;
		std::uint32_t requestedHeight = 0;
		VkFormat sourceFormat = VK_FORMAT_UNDEFINED;
		std::chrono::steady_clock::time_point submittedAt{};
		std::chrono::milliseconds timeout = std::chrono::milliseconds(2000);
		TerraEngine::Renderer::Vulkan::ReadbackLifecycle lifecycle;
		// Preserve which offscreen image owns this readback. Source kind remains
		// GameView for next-frame captures even though their pixels come from the
		// dedicated target rather than a potentially hidden dock target.
		bool dedicatedRenderTarget = false;
		bool deliveryReady = false;
		bool validationTracked = false;
	};
	TerraEngine::Renderer::Vulkan::ReadbackOperationSlots<VulkanReadbackRequest,
		TerraEngine::Renderer::Vulkan::kReadbackOperationCapacity> inFlightReadbacks;
	// Identity copies are kept separate from image capture so their uint4 ABI and
	// generation checks can fail closed without manufacturing color metadata.
	struct VulkanConventionalVisibilityIdentityReadbackRequest
	{
		TerraEngine::Renderer::ConventionalVisibilityIdentityReadbackResult completion;
		TerraEngine::Renderer::Vulkan::ReadbackLifecycle lifecycle{TerraEngine::Renderer::Vulkan::ReadbackKind::VisibilityIdentity};
		bool deliveryReady = false;
		VkImage sourceImage = VK_NULL_HANDLE;
		VkBuffer stagingBuffer = VK_NULL_HANDLE;
		VmaAllocation stagingAllocation = VK_NULL_HANDLE;
		VkFence fence = VK_NULL_HANDLE;
		VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
		VkCommandPool commandPool = VK_NULL_HANDLE;
	};
	TerraEngine::Renderer::Vulkan::ReadbackOperationSlots<VulkanConventionalVisibilityIdentityReadbackRequest,
		TerraEngine::Renderer::Vulkan::kReadbackOperationCapacity> inFlightConventionalVisibilityIdentityReadbacks;


	bool InitVulkan(WindowSystem& windowSystem);
	void Cleanup(bool skipDeviceIdle = false);
	void ProcessReadbackRequests();
	void PublishCaptureReadbackTerminal(VulkanReadbackRequest& request, TerraEngine::Renderer::Vulkan::ReadbackTerminalReason reason);
	void PublishIdentityReadbackTerminal(VulkanConventionalVisibilityIdentityReadbackRequest& request, TerraEngine::Renderer::Vulkan::ReadbackTerminalReason reason);
	void DestroyReadbackRequestResources(VulkanReadbackRequest& request) noexcept;
	void CancelReadbackRequests(std::string_view errorCategory, std::string_view message, bool publishResults, TerraEngine::Renderer::Vulkan::ReadbackRetirementProof proof);
	void CancelIdentityReadbackRequests(TerraEngine::Renderer::Vulkan::ReadbackRetirementProof proof);
	void RecordReadbackValidationEvent(TerraEngine::Renderer::Vulkan::ReadbackValidationEventKind kind, VkResult result = VK_SUCCESS) noexcept;
	void DestroyReadbackValidationGate();
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	VkSemaphore readbackValidationGate = VK_NULL_HANDLE;
	bool readbackTimelineSemaphoreEnabled = false;
	VkImage readbackValidationSourceImage = VK_NULL_HANDLE;
	VkCommandPool readbackValidationCommandPool = VK_NULL_HANDLE;
	TerraEngine::Renderer::Vulkan::ReadbackLifetimeValidationSnapshot readbackValidationSnapshot;
#endif
	void ProcessConventionalVisibilityIdentityReadbacks();
	void DestroyConventionalVisibilityIdentityReadbackRequestResources(
		VulkanConventionalVisibilityIdentityReadbackRequest& request) noexcept;
	[[nodiscard]] bool HasInFlightReadbackForImage(VkImage image) const;

	void InitEditorMode();
	void CreateOffscreenResources(OffscreenResources& res, VkExtent2D requestedExtent = {});
	void DestroyOffscreenResourceSet(OffscreenResources& resources);
	void DrainRetiredOffscreenResources();
	bool HasRetiredOffscreenPostProcessBorrowers(VkImage image);
	PostProcessTargetBundle* EnsurePostProcessTargets(const PostProcessTargetRequest& request, std::string& reason,
		const std::function<bool(PostProcessTargetBundle&, std::string&)>& preparePasses = {});
	PostProcessTargetBundle* FindPostProcessTargets(const PostProcessTargetKey& key) noexcept;
	std::shared_ptr<TerraEngine::Renderer::Vulkan::PostProcessLookupImages> PreparePostProcessLookups(
		const TerraEngine::Renderer::GraphicsSettings::PostProcessColorSettings& color, std::string& reason);
	std::optional<TerraEngine::Renderer::Vulkan::LensHdrDirtTexture> PreparePostProcessLensDirtTexture(
		bool active, const TerraEngine::UUID& assetId, std::string& reason);
	bool ReleasePostProcessTargets(const PostProcessTargetKey& key, std::string& reason);
	void RecordPostProcessTargetSubmission(const PostProcessTargetKey& key, std::uint64_t generation,
		std::uint32_t frameSlot, VkFence fence) noexcept;
	struct PostProcessSourceOverwrite
	{
		VkCommandBuffer command = VK_NULL_HANDLE;
		VkImage image = VK_NULL_HANDLE;
	};
	std::vector<PostProcessSourceOverwrite> pendingPostProcessSourceOverwrites;
	bool RecordPostProcessSourceOverwrite(VkCommandBuffer command, VkImage image) noexcept;
	void MarkPostProcessCommandsSubmitted(std::span<const VkCommandBuffer> commands,
		std::uint32_t frameSlot, VkFence fence) noexcept;
	void DiscardPostProcessCommands(std::span<const VkCommandBuffer> commands) noexcept;
	void CompletePostProcessDeviceIdle() noexcept;
	bool ObservePostProcessFrameCompletion(std::uint32_t frameSlot, VkFence fence) noexcept;
	void MarkPostProcessEditorDescriptorBorrowed(const PostProcessTargetKey& key, std::uint64_t generation) noexcept;
	void AcknowledgePostProcessEditorDescriptorRetirement(const PostProcessTargetKey& key, std::uint64_t generation) noexcept;
	void RecordPostProcessEditorSubmission(std::uint32_t frameSlot, VkFence fence) noexcept;
	void DrainRetiredPostProcessTargets();
	void DestroyPostProcessTargets() noexcept;
	void RecreateOffscreenResources(); // Handle resize
	void ClearResources();
	bool MarkDeviceLost(VkResult result, std::string_view operation);
	void RecordDiagnosticCheckpoint(VkCommandBuffer commandBuffer, const char* marker) const;
	std::string CollectDiagnosticCheckpointSummary();
	void RecordInitializationFailure(std::string_view result, std::string_view operation);
	VkResult SubmitGraphicsQueue(std::uint32_t submitCount, const VkSubmitInfo* submits, VkFence fence);
	VkResult PresentSwapchain(const VkPresentInfoKHR* presentInfo);
	VkResult WaitGraphicsQueueIdle();
	VkResult WaitDeviceIdle();

	// Grid Renderer
	VkPipeline sceneViewGridPipeline = VK_NULL_HANDLE;
	VkPipelineLayout sceneViewGridPipelineLayout = VK_NULL_HANDLE;
	VkPipeline skyBackgroundPipeline = VK_NULL_HANDLE;
	VkPipelineLayout skyBackgroundPipelineLayout = VK_NULL_HANDLE;
	// Runtime geometry can use the swapchain pass or the HDR processing source.
	// Each compatible render-pass lifetime owns its sky variant independently.
	std::map<VkRenderPass, std::pair<VkPipeline, VkPipelineLayout>> skyBackgroundVariants;
	

	struct GridPushConstants {
		glm::mat4 view;
		glm::mat4 proj;
		glm::mat4 inverseView;
		glm::mat4 inverseProj;
	};

	void CreateSceneViewGridPipeline(VkRenderPass renderPass);
	void RenderSceneViewGrid(VkCommandBuffer cmd,
		const TerraEngine::Renderer::RenderViewPresentationInput& presentation,
		VkExtent2D renderExtent);
	void CreateSkyBackgroundPipeline(VkRenderPass renderPass, std::uint32_t colorAttachmentCount = 0u);
	void RetireSkyBackgroundPipeline(VkRenderPass renderPass);
	static void RetirePostProcessScreenRaster(void* owner,
		const std::shared_ptr<TerraEngine::Renderer::Vulkan::ScreenSpaceRasterResources>& raster) noexcept;
	void RenderSkyBackground(VkCommandBuffer cmd,
		const TerraEngine::Renderer::RenderViewPresentationInput& presentation,
		VkExtent2D renderExtent, VkRenderPass renderPassOverride = VK_NULL_HANDLE);

	// UI Rendering
	VkPipeline staticUiPipeline = VK_NULL_HANDLE;
	VkPipelineLayout staticUiPipelineLayout = VK_NULL_HANDLE;
	VkPipeline instancedUiPipeline = VK_NULL_HANDLE;
	VkPipelineLayout instancedUiPipelineLayout = VK_NULL_HANDLE;
	VkPipeline sdfTextPipeline = VK_NULL_HANDLE;
	VkPipelineLayout sdfTextPipelineLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout uiFontDescriptorSetLayout = VK_NULL_HANDLE;
	// Each live UI upload slot owns immutable mesh input descriptors.
	VkDescriptorSetLayout uiMeshInputLayout = VK_NULL_HANDLE;
	VkDescriptorPool uiMeshInputPool = VK_NULL_HANDLE;
	struct UIMeshUpload
	{
		VulkanBuffer buffer;
		VkDescriptorSet descriptor = VK_NULL_HANDLE;
	};
	VkDescriptorSet uiFontDescriptorSet = VK_NULL_HANDLE;
	VulkanImage uiFontAtlasImage{};
	int uiFontAtlasWidth = 0;
	int uiFontAtlasHeight = 0;
	float uiFontAtlasPixelHeight = 48.0f;
	std::vector<unsigned char> uiFontAtlasSourceBytes;
	std::filesystem::path uiFontAtlasSourcePath;
	bool uiFontAtlasSourceLoadAttempted = false;
	bool uiFontAtlasMissingWarned = false;
	UIRenderer uiTextRenderer;

	// Re-usable UI buffers (resized dynamically)
	// Runtime UI vertices are rewritten by the CPU. Index by frame-fence slot
	// and render snapshot so another view in the same frame cannot overwrite
	// an earlier command. Empty entries allocate no GPU storage.
	std::vector<UIMeshUpload> uiStaticVertexBuffers;
	VulkanBuffer uiInstanceBuffer{};
	std::vector<UIMeshUpload> uiSdfVertexBuffers;

	// Optional pass-owned HUD variants avoid reusing incompatible legacy pipelines.
	void CreateUIPipelines(VkRenderPass renderPass, TerraEngine::Renderer::Vulkan::PostProcessPassResources* outputs = nullptr);
	void RenderUI(VkCommandBuffer cmd, const UIRenderBatch& batch, std::uint32_t snapshotSlotIndex, const TerraEngine::Renderer::Vulkan::PostProcessPassResources* pipelines = nullptr
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		, const TerraEngine::TestSupport::GameViewHudRateWitness* hudWitness = nullptr
#endif
	);

	bool CreateInstance();
	void PopulateDebugMessengerCreateInfo(VkDebugUtilsMessengerCreateInfoEXT& createInfo);
	bool SetupDebugMessenger();
	bool PickPhysicalDevice();
	bool CreateLogicalDevice();

	bool CreateSwapChain(WindowSystem& windowSystem, VkSwapchainKHR oldSwapchain = VK_NULL_HANDLE);
	// Becomes true before vkCreateSwapchainKHR receives a non-null old swapchain.
	// That call is an ownership boundary: failure must not restore/acquire it.
	bool oldSwapchainConsumedByCreateAttempt = false;
	bool CreateImageViews();
	VkFormat FindDepthFormat();
	VkFormat FindSupportedFormat(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features);
	bool CreateDepthResources();
	bool CreateRenderPass();
	bool CreateEmptyFrameFallbackResources();
	bool RecordEmptyRuntimeFallback(VkCommandBuffer& command);
	bool DrainEmptyRuntimeAcquire();
	void SuspendEmptyRuntimeFrame(bool drainAcquire = true);
	bool CreateFramebuffers();
	bool CreateCommandPool();
	bool CreateSyncObjects();
	void InitializeFrameTracking();
	void DestroyFrameSyncObjects();
	void DestroyPresentationImageSyncObjects();
	PresentationResourceBundle TakePresentationResourceBundle();
	void RestorePresentationResourceBundle(PresentationResourceBundle&& bundle);
	void DestroyPresentationResourceBundle(PresentationResourceBundle& bundle);
	void CollectCompletedPresentationResourceBundles();
	bool PreparePresentationCompletionFence(std::uint32_t imageIndex,
		VkPresentInfoKHR& presentInfo, VkSwapchainPresentFenceInfoKHR& completionInfo);
	void ResolveUnenqueuedPresentationFence(bool fencePrepared, VkResult presentResult);
	VkFence PrepareUnextendedAcquireProof();
	void ResolveUnextendedAcquireProof(VkFence proofFence, VkResult acquireResult, std::uint32_t imageIndex);
	void CollectCompletedUnextendedAcquireProofs();
	void RecordUnextendedPresent(std::uint32_t imageIndex, VkResult presentResult);
	bool CreateGpuTimestampQueries();
	bool BeginPostProcessTimestamp(VkCommandBuffer command, std::uint32_t frameSlot,
		std::uint32_t snapshotSlot, const TerraEngine::Renderer::RenderViewPresentationInput& presentation,
		std::uint64_t targetGeneration, std::uint32_t stage = 0);
	void EndPostProcessTimestamp(VkCommandBuffer command, std::uint32_t frameSlot, std::uint32_t snapshotSlot, std::uint32_t stage = 0);
	void MarkPostProcessTimestampCommandsSubmitted(std::span<const VkCommandBuffer> commands,
		std::uint32_t frameSlot, VkFence fence) noexcept;
	void DiscardPostProcessTimestampCommands(std::span<const VkCommandBuffer> commands) noexcept;
	void CompletePostProcessTimestampFrame(std::uint32_t frameSlot, VkFence fence);
	void CompletePostProcessTimestampDeviceIdle();
	void ResolvePostProcessTimestampSlot(PostProcessTimestampSlot& slot);
	void DestroyPostProcessTimestampQueries() noexcept;
	std::vector<TerraEngine::Renderer::GraphicsSettings::PostProcessTimingSample> GetCompletedPostProcessTimings() const;
	void DestroyGpuTimestampQueries();
	void ResolveCompletedGpuTimestamps(uint32_t frameIndex);
	void MarkGpuTimestampBegin(VkCommandBuffer cmd, uint32_t frameIndex, VulkanContext::ViewType view, std::uint64_t frameId);
	void MarkGpuTimestampEnd(VkCommandBuffer cmd, uint32_t frameIndex, VulkanContext::ViewType view);
	void BeginVirtualGeometryTimestampFrame(
		uint32_t frameIndex,
		VulkanContext::ViewType view,
		std::uint64_t frameNumber,
		std::uint32_t viewId,
		std::uint64_t rendererGeneration);
	void MarkVirtualGeometryTimestampBegin(
		VkCommandBuffer cmd,
		uint32_t frameIndex,
		VulkanContext::ViewType view,
		TerraEngine::Renderer::VirtualGeometryBackendStage stage,
		TerraEngine::Renderer::VirtualGeometryBackendRoute route,
		std::uint64_t geometryGeneration,
		std::uint64_t residencyGeneration,
		std::uint64_t commandGeneration);
	void MarkVirtualGeometryTimestampEnd(
		VkCommandBuffer cmd,
		uint32_t frameIndex,
		VulkanContext::ViewType view,
		TerraEngine::Renderer::VirtualGeometryBackendStage stage);
	void ResolveCompletedVirtualGeometryTimestamps(uint32_t frameIndex);

	bool CreateDescriptorPool();

	void CreateDefaultTexture();
	VulkanBuffer CreateBuffer(VkDeviceSize size, VkBufferUsageFlags usage, VmaMemoryUsage memoryUsage, const char* name = nullptr);
	void DestroyBufferImmediate(VulkanBuffer& buffer);
	void RetireBuffer(VulkanBuffer& buffer);
	void PublishVirtualGeometryDecodedPageResources(
		const TerraEngine::Renderer::RenderViewPresentationInput& presentation);
	bool PublishVulkanAnimationResources(const TerraEngine::Animation::GpuAnimationPlan& plan, std::uint32_t rendererGeneration);
	bool PublishVulkanCpuAnimationResources(
		const TerraEngine::Renderer::CpuAnimationDeformationPlan& plan);
	bool EnsureVulkanAnimationDescriptorSets();
	bool EnsureVulkanAnimationComputePipelines();
	void DestroyVulkanAnimationComputePipelines();
	bool EnsureVulkanDeformationDescriptorSets();
	bool EnsureVulkanDeformationComputePipelines();
	void DestroyVulkanDeformationComputePipelines();
	bool PublishVulkanDeformationResources(
		const TerraEngine::Renderer::GpuDeformationPlan& plan);
	void RetireVulkanDeformationFrameResources(
		VulkanDeformationFrameResources& resources);
	void MarkVulkanAnimationGenerationSubmitted(std::uint32_t rendererGeneration);
	void CompleteVulkanAnimationFrameResources(std::uint32_t frameIndex);
	void RetireVulkanAnimationFrameResources(VulkanAnimationFrameResources& resources);
	void RetireVulkanCpuAnimationFrameResources(
		VulkanCpuAnimationFrameResources& resources);
	bool CopyBuffer(VkBuffer srcBuffer, VkBuffer dstBuffer, VkDeviceSize size,
		VkAccessFlags destinationAccess = 0, VkPipelineStageFlags destinationStage = 0);
	VkCommandBuffer BeginSingleTimeCommands();
	bool EndSingleTimeCommands(VkCommandBuffer commandBuffer, std::string_view operation = "immediate command");
	bool TransitionImageLayout(VkImage image, VkFormat format, VkImageLayout oldLayout, VkImageLayout newLayout, uint32_t mipLevels = VK_REMAINING_MIP_LEVELS, uint32_t arrayLayers = 1u);
	bool CopyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height);
	VkImageView CreateImageView(VkImage image, VkFormat format, VkImageAspectFlags aspectFlags, uint32_t mipLevels = 1u);

	VkFormat MapTextureFormat(uint32_t vkFormat);
	void EnsureTexture(TerraEngine::UUID textureId);
	std::vector<VkDescriptorSet> EnsureMaterialDescriptorSets(TerraEngine::UUID shaderCollectionId, TerraEngine::UUID materialId);
	void InvalidateMaterial(TerraEngine::UUID materialId);
	void InvalidateMesh(TerraEngine::UUID meshId);
	void InvalidateTexture(TerraEngine::UUID textureId, bool reloadAfterInvalidate = true,
		bool preserveAliasesForReplacement = false);
	void InvalidateResource(TerraEngine::UUID id, bool reloadTexturesAfterInvalidate = true);
	void EnsureMesh(TerraEngine::UUID meshId);
	// Protected candidate preparation only. This may upload/wait once; ordinary
	// automatic scene draws never call it. Failure preserves the mesh owner.
	bool EnsureIndexedCornerMesh(TerraEngine::UUID meshId,
		std::shared_ptr<const TerraEngine::Renderer::Vulkan::IndexedCornerGeometry> prepared,
		std::string& reason);
	std::optional<VulkanRasterPipelineConfiguration> PrepareDefaultIndexedPipelineConfiguration(
		VkRenderPass pass, VkSampleCountFlagBits samples, std::string& reason);
	bool RegisterIndexedSingleSamplePass(VkRenderPass pass);
	// Protected candidate registration only; no ordinary/default pass is changed.
	bool RegisterIndexedScreenSpacePass(std::shared_ptr<const TerraEngine::Renderer::Vulkan::ScreenSpaceRasterResources> raster, std::string& reason);
	// Call only after actual completion, before releasing the retained raster.
	bool RemoveIndexedScreenSpacePass(const std::shared_ptr<const TerraEngine::Renderer::Vulkan::ScreenSpaceRasterResources>& raster, std::string& reason);
	VkRenderPass EnsureIndexedMsaaRenderPass(std::string& reason);
	bool SupportsIndexedMsaa4(VkFormat colorFormat);
	bool PrepareIndexedMsaaTargets(const OffscreenResources& source,
		TerraEngine::Renderer::Vulkan::PostProcessPassResources& passes, std::string& reason);
	bool PrepareIndexedMsaaTargets(const TerraEngine::Renderer::Vulkan::IndexedMsaa4CreateInfo& options,
		TerraEngine::Renderer::Vulkan::PostProcessPassResources& passes, std::string& reason);
	static bool PrepareExactGameViewRaster(void* context, const PostProcessTargetBundle&,
		const TerraEngine::Renderer::Vulkan::PostProcessPassConfiguration&,
		TerraEngine::Renderer::Vulkan::PostProcessPassResources&, std::string& reason);
	// Worker topology preparation can defer this protected device candidate
	// until a later frame. A terminal failure never publishes a partial view.
	bool PrepareIndexedRasterView(const TerraEngine::Renderer::RenderFramePublication& publication,
		std::uint32_t viewIndex, VkRenderPass pass, VkSampleCountFlagBits samples,
		VulkanRasterPipelineConfiguration& configuration, std::string& reason, bool& preparationPending);
	bool PrepareIndexedTemporalVariants(const TerraEngine::Renderer::RenderFramePublication& publication,
		std::uint32_t viewIndex, VkRenderPass rasterPass, const VulkanRasterPipelineConfiguration& indexed,
		TerraEngine::Renderer::Vulkan::PostProcessPassResources& passes, std::string& reason);

	// Protected native preparation publishes an all-or-owner-fallback binding
	// set. Destruction requires the caller's existing descriptor-idle proof.
	TerraEngine::Renderer::Vulkan::PreparedShadowPageSet EnsureShadowAuthoredPagePayload(
		const TerraEngine::Renderer::Vulkan::ShadowPageCutRequest& request, bool allowUpload = true);
	void DestroyShadowAuthoredPagePayloads(TerraEngine::UUID meshId = TerraEngine::EMPTY_UUID);
	std::optional<PipelineKey> BuildPipelineKey(
		TerraEngine::UUID shaderCollectionId,
		uint32_t materialFlags,
		bool usesConventionalVisibilityIdentity = false,
		const VulkanRasterPipelineConfiguration& raster = {}) const;
	void EnsurePipeline(TerraEngine::UUID shaderCollectionId, VkRenderPass renderPass,
		uint32_t materialFlags, bool usesConventionalVisibilityIdentity = false,
		const VulkanRasterPipelineConfiguration& raster = {});
	bool UsesConventionalVisibilityAttachments(VkRenderPass pass) const;
	bool CreateConventionalVisibilityIdentityAttachment(
		VkExtent2D extent, ConventionalVisibilityIdentityAttachment& attachment);
	void DestroyConventionalVisibilityIdentityAttachment(
		ConventionalVisibilityIdentityAttachment& attachment);
	VkDescriptorSet EnsureMeshDescriptorSet(TerraEngine::UUID meshId, const VulkanPipeline& pipeline);

	VkDescriptorType MapDescriptorType(DescriptorType type);
	VkShaderStageFlags StageVisibilityToVulkan(StageVisibilityMask visibility);
	void DestroyPipelines();
	bool BuildPipelineLayouts(const ShaderCollection& collection, std::vector<VkDescriptorSetLayout>& setLayouts, std::vector<std::vector<DescriptorBinding>>& bindingsPerSet, std::vector<VkPushConstantRange>& pushConstants, bool& supportsDefaultPushConstants,
		VkShaderStageFlags fallbackGeometryStages = VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_TASK_BIT_EXT);
	void EnsureWorkerPools(uint32_t frameIndex, size_t workerCount);
	VkCommandBuffer AcquireWorkerCommandBuffer(uint32_t frameIndex, size_t workerIndex);
	VkCommandBuffer AcquirePrimaryCommandBuffer(uint32_t frameIndex);
	void DestroyWorkerPools();

	bool CheckValidationLayerSupport();
	std::vector<const char*> GetRequiredExtensions();
	bool IsDeviceSuitable(VkPhysicalDevice device);
	int RateDeviceSuitability(VkPhysicalDevice device);
	bool CheckDeviceExtensionSupport(VkPhysicalDevice device);
	QueueFamilyIndices FindQueueFamilies(VkPhysicalDevice device);
	SwapChainSupportDetails QuerySwapChainSupport(VkPhysicalDevice device);
	VkSurfaceFormatKHR ChooseSwapSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& availableFormats);
	VkPresentModeKHR ChooseSwapPresentMode(const std::vector<VkPresentModeKHR>& availablePresentModes);
	VkExtent2D ChooseSwapExtent(const VkSurfaceCapabilitiesKHR& capabilities, WindowSystem& windowSystem);

	void CleanupSwapChain();
	void RecreateSwapChain();

	static VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity, VkDebugUtilsMessageTypeFlagsEXT messageType, const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData, void* pUserData);
	VkResult CreateDebugUtilsMessengerEXT(VkInstance instance, const VkDebugUtilsMessengerCreateInfoEXT* pCreateInfo, const VkAllocationCallbacks* pAllocator, VkDebugUtilsMessengerEXT* pDebugMessenger);
	void DestroyDebugUtilsMessengerEXT(VkInstance instance, VkDebugUtilsMessengerEXT debugMessenger, const VkAllocationCallbacks* pAllocator);
};
