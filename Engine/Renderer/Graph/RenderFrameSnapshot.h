// RenderFrameSnapshot.h - immutable worker frame aggregate.

#pragma once

#include "Renderer/VirtualGeometry/Selection/RenderViewSelectionData.h"
#include "Renderer/ShadowWorkPlan.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsTypes.h"
#include "Water/WaterTypes.h"

namespace TerraEngine::Renderer
{
	// Copy the worker generation into backend-owned command storage. This pure
	// mapping is shared by publication and tests so no live animation lookup is
	// required when a light-specific command is later resolved.
	inline RenderItemRecord::PublishedAnimationGeneration
	BuildPublishedAnimationGeneration(const AnimationRenderGenerationRecord& source) noexcept
	{
		RenderItemRecord::PublishedAnimationGeneration result{};
		result.stableInstanceId = source.stableInstanceId;
		result.poseGeneration = source.poseGeneration;
		result.morphGeneration = source.morphGeneration;
		result.deformationContentIdLow = source.deformationContentIdLow;
		result.deformationContentIdHigh = source.deformationContentIdHigh;
		result.paletteGeneration = source.paletteGeneration;
		result.deformablePayloadGeneration = source.deformablePayloadGeneration;
		result.programGeneration = source.programGeneration;
		result.animationPlanGeneration = source.animationPlanGeneration;
		result.rendererGeneration = source.rendererGeneration;
		result.firstGpuWorkPacket = source.firstGpuWorkPacket;
		result.gpuWorkPacketCount = source.gpuWorkPacketCount;
		result.gpuStageMask = source.gpuStageMask;
		result.source = static_cast<std::uint8_t>(source.source);
		result.complete = source.complete;
		return result;
	}

	// Merge only immutable semantic command inputs; unknown evidence forbids reuse.
	TERRAENGINE_API ShadowCasterStampInput BuildShadowCasterStampInput(const RenderItemRecord&,
		const RenderReferenceFrame&, std::uint64_t, std::optional<std::uint64_t> = std::nullopt);

	struct RenderViewTransformRecord
	{
		TerraEngine::UUID objectId = TerraEngine::EMPTY_UUID;
		std::uint64_t viewId = 0U;
		std::uint64_t originGeneration = 0U;
		glm::mat4 currentMatrix{1.0F};
		glm::mat4 previousMatrix{1.0F};
		bool valid = false;
	};

	struct RenderLocalizedPoseMatrices
	{
		glm::mat4 currentMatrix{1.0F};
		glm::mat4 previousMatrix{1.0F};
		bool valid = false;
		bool staleReferenceFrame = false;
	};

	// Value-only identity captured before native preparation. Camera/view lifetimes
	// come from the protected owner; workers never reconstruct them from live ECS.
	// Pass/history generations are owner-issued compatibility epochs, not Vulkan
	// handles or hashes. A completion must match every field before publication.
	struct GraphicsCameraCandidateIdentity
	{
		GraphicsSettings::GraphicsTarget target{};
		GraphicsSettings::GraphicsLifecycleStamp lifecycle{};
		GraphicsSettings::GraphicsRevision settingsRevision = 0;
		std::uint32_t internalWidth = 0, internalHeight = 0;
		std::uint32_t outputWidth = 0, outputHeight = 0;
		std::uint64_t physicalPassGeneration = 0;
		std::uint64_t historyCompatibilityGeneration = 0;
		bool operator==(const GraphicsCameraCandidateIdentity&) const = default;
	};

	// Evidence from an accepted camera presentation. The protected owner assigns
	// a stable view lifetime and keeps these registrations only while eligible.
	struct PublishedGraphicsCameraView
	{
		GraphicsSettings::GraphicsTarget target{};
		std::uint32_t width = 0, height = 0;
		std::uint32_t publicationIndex = 0;
		std::uint32_t spatialAAModeMask = 1u;
		// Absent for legacy registrations. Native qualification supplies this exact
		// footprint before the protected boundary replaces an accepted candidate.
		std::optional<GraphicsCameraCandidateIdentity> candidateIdentity;
	};

	struct RenderFrameSnapshot
	{
		std::uint64_t frameId = 0u;
		// Capture the entire version at a protected edge before selecting view
		// patches. Workers keep the same current and previous states as Vulkan.
		Water::WaterPublication waterPublication;
		std::shared_ptr<const WaterVisibilityIdentityTable> waterVisibilityIdentityTable;
		// This signature covers only inputs that can change the persistent renderable
		// records below. View/camera generations are deliberately excluded. The two
		// renderer construction buffers retain their own signature, allowing a warm
		// frame to reuse vector storage and values without borrowing the published
		// buffer currently visible to diagnostics.
		std::uint64_t renderableSourceSignature = 0u;
		bool reusableRenderableRecords = false;
		std::vector<RenderFrameViewRequest> viewRequests;
		std::vector<RenderFrameRenderableRecord> renderables;
		std::vector<RenderViewTransformRecord> viewTransforms;
		std::vector<ConventionalVisibilityIdentityRecord> conventionalVisibilityIdentityTable;
		std::vector<RenderFrameLightRecord> lights;
		std::vector<RenderFrameResourceRecord> materials;
		std::vector<RenderFrameResourceRecord> meshes;
		std::vector<RenderFrameResourceRecord> textures;
		std::vector<VirtualGeometryViewSelectionState> virtualGeometryViewSelections;
		std::vector<VirtualGeometryViewVisibilitySnapshot> virtualGeometryVisibilitySnapshots;
		std::vector<GeometryRouteDecision> geometryRouteDecisions;
		std::vector<DirectMeshletBatch> directMeshletBatches;
		std::vector<DeformationPageDemand> animatedGeometryPageDemands;
		std::size_t animatedGeometryPageDemandCount = 0u;
		RenderSettings renderSettings;
		// Strong const owners keep a frame's effective settings stable while the
		// next boundary prepares another revision. Camera identity lives inside
		// each snapshot, so preparation can select it without a live ECS lookup.
		std::shared_ptr<const GraphicsSettings::GraphicsSettingsSnapshot> graphicsSettings;
		// Scene View owns independent preview options over the current Game color.
		std::shared_ptr<const GraphicsSettings::GraphicsSettingsSnapshot> sceneGraphicsSettings;
		std::uint64_t sceneAaRevision = 0u;
		std::optional<GraphicsSettings::GraphicsViewIdentity> sceneGraphicsView;
		std::vector<std::shared_ptr<const GraphicsSettings::GraphicsSettingsSnapshot>> cameraGraphicsSettings;
		std::vector<std::shared_ptr<const GraphicsSettings::PostProcessAuthoringFrame>> cameraPostProcessAuthoring;
		// Only the bound editor Game output may consume this qualified preview.
		std::shared_ptr<const GraphicsSettings::GraphicsSettingsSnapshot> gameViewGraphicsSettings;
		std::vector<GraphicsSettings::GraphicsCameraTarget> graphicsCameraIdentities;
		std::vector<PublishedGraphicsCameraView> publishedGraphicsCameraViews;
		// Committed values can outlive a backend rebuild. The current captured
		// lifecycle is needed to reject older native resource qualifications.
		GraphicsSettings::GraphicsLifecycleStamp graphicsSettingsLifecycle{};
		RendererEfficiencyOptionsSnapshot efficiencyOptions{};
		RendererEfficiencyFixtureIntent efficiencyFixtureIntent{};
		std::uint64_t resourceRevision = 0u;
		std::uint64_t sceneRevision = 0u;
		bool valid = true;
		bool containsLiveMutableState = false;
	};

	TERRAENGINE_API void SortSnapshotDeterministically(RenderFrameSnapshot& snapshot);
	TERRAENGINE_API bool SnapshotUsesOnlyResolvedResources(const RenderFrameSnapshot& snapshot);
	TERRAENGINE_API bool SnapshotContainsLiveMutableState(const RenderFrameSnapshot& snapshot);
	TERRAENGINE_API SharedRenderGroupKey BuildSharedRenderGroupKey(const RenderFrameRenderableRecord& renderable, const RenderFrameViewRequest& view) noexcept;
	TERRAENGINE_API PersistentRenderTopology BuildPersistentRenderTopology(const RenderFrameSnapshot& snapshot, std::uint64_t topologyGeneration);
	TERRAENGINE_API DynamicRenderFrameState BuildDynamicRenderFrameState(const RenderFrameSnapshot& snapshot, const PersistentRenderTopology& topology, const RenderFrameViewRequest& view, std::uint64_t frameGeneration);
	TERRAENGINE_API bool ValidateAnimationRenderGenerationRecord(const AnimationRenderGenerationRecord& record);
	TERRAENGINE_API bool CanScheduleGpuAnimatedPageDeformation(const AnimationRenderGenerationRecord& record);
	TERRAENGINE_API std::uint64_t BuildAnimationRenderGenerationHash(const AnimationRenderGenerationRecord& record);
	TERRAENGINE_API std::uint64_t BuildRenderInvalidationGenerationHash(const RenderInvalidationGenerationRecord& record);
	TERRAENGINE_API std::uint64_t BuildSnapshotDeterministicHash(const RenderFrameSnapshot& snapshot);
	TERRAENGINE_API std::uint64_t EstimateSnapshotWorkload(const RenderFrameSnapshot& snapshot);
	TERRAENGINE_API RenderLocalizationResult BuildLocalizedRenderPose(
		const TerraEngine::Scene::WorldPose& pose,
		const RenderReferenceFrame& currentFrame,
		const RenderReferenceFrame* previousFrame = nullptr);
	TERRAENGINE_API RenderLocalizedPoseMatrices BuildLocalizedRenderPoseMatrices(
		const TerraEngine::Scene::WorldPose& pose,
		const RenderReferenceFrame& currentFrame,
		const RenderReferenceFrame* previousFrame = nullptr);
	TERRAENGINE_API bool IsRenderReferenceFrameCurrent(
		const RenderReferenceFrame& expected,
		const RenderReferenceFrame& actual) noexcept;
	TERRAENGINE_API std::vector<DeformationPageDemand> SelectAnimatedGeometryPageDemands(const RenderFrameSnapshot& snapshot);
	TERRAENGINE_API VirtualGeometryViewSelectionState BuildVirtualGeometryViewSelectionState(const RenderFrameViewRequest& view, const std::vector<RenderFrameRenderableRecord>& renderables);
	TERRAENGINE_API std::vector<VirtualGeometryViewSelectionState> BuildVirtualGeometryViewSelectionStates(const RenderFrameSnapshot& snapshot);
	TERRAENGINE_API VirtualGeometryCounterSnapshot BuildVirtualGeometryCounterSnapshot(const VirtualGeometryViewSelectionState& state, VirtualGeometryCounterSource source);
	TERRAENGINE_API VirtualGeometryHiZValidationState BuildDefaultVirtualGeometryHiZValidationState(const VirtualGeometryViewSelectionState& state, std::uint64_t cameraSignature);
	TERRAENGINE_API VirtualGeometryViewVisibilitySnapshot BuildVirtualGeometryViewVisibilitySnapshot(const RenderFrameSnapshot& snapshot, const VirtualGeometryViewSelectionState& state, VirtualGeometryCounterSource source);
	TERRAENGINE_API std::vector<VirtualGeometryViewVisibilitySnapshot> BuildVirtualGeometryViewVisibilitySnapshots(const RenderFrameSnapshot& snapshot);
}
