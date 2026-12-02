// Protected backend commit preserves streaming publication, BeginFrame, consume, render and EndFrame ordering.
#include "RenderFrameSealing.h"
#include "RenderFrameState.h"
#include "Renderer/Graph/RenderFrameScratchValidation.h"
#include "Renderer/RHI/Vulkan/VulkanContext.h"
#include "Renderer/GraphicsSettings/PostProcessColorSettings.h"
#include "Renderer/GraphicsSettings/PostProcessEffectSettings.h"
#include "Renderer/GraphicsSettings/PostProcessViewAuthoring.h"
#include "Resource/ResourceManager.h"
#include "Core/Logger/Logger.h"
#include "Profiling/Profiler.h"
#include "Profiling/ProfilerScope.h"
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/PostProcessing/GameViewGraphicsReplayAdmission.h"
#include "Tests/Support/Water/WaterPerformanceReadiness.h"
#include "Scene/SceneManager.h"
#endif
// A protected capture borrows the same recorded rows for registration and
// resource qualification. The backend commit keeps their storage alive.
struct FrameRecordedGraphicsOutputs
{
	VulkanContext* backend;
	std::span<const VulkanContext::RecordedGraphicsView> recorded;
};

std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication> RenderSystem::CommitFrameBackend(
	const std::optional<TerraEngine::Profiling::ProfilerFramePublicationEvidence>& pendingProfilerPublicationEvidence,
	const std::vector<std::pair<RenderViewType, TerraEngine::Renderer::VisibleStreamingTouchSet>>& pendingStreamingTouchSets,
	const TerraEngine::Renderer::RenderFrameSnapshot& renderFrameSnapshot, FrameViewObservations& observations,
	std::deque<TerraEngine::Renderer::RenderCaptureRequest>& captureRequestsForReadback,
	const TerraEngine::Renderer::Vulkan::VulkanRendererPreparationSummary& rendererPreparationSummary,
	const TerraEngine::Renderer::BackendCapabilityProfile& backendCapabilities,
	std::uint64_t snapshotRendererGeneration, TerraEngine::Renderer::RenderDiagnosticsSummary& renderGraphDiagnostics)
{
	auto& resourceManager = ResourceManager::Instance();
	const auto& visibleCommandCache = lifetimeState->visibleCommandCache;
	const auto& shadowDrawListCache = lifetimeState->shadowDrawListCache;
	auto& sceneCaptureProcessed = observations.sceneCaptureProcessed;
	auto& gameCaptureProcessed = observations.gameCaptureProcessed;
	auto& completedSceneCaptureIdentitySnapshot = observations.completedSceneCaptureIdentitySnapshot;
	auto& completedGameCaptureIdentitySnapshot = observations.completedGameCaptureIdentitySnapshot;
	if(pendingProfilerPublicationEvidence.has_value())
	{
		TerraEngine::Profiling::Profiler::Instance()
			.RecordFramePublicationEvidence(*pendingProfilerPublicationEvidence);
	}
	for(const auto& [viewType, touchSet] : pendingStreamingTouchSets)
	{
		const char* viewReason = viewType == RenderViewType::Scene
			? "visible scene view renderable" : "visible game view renderable";
		resourceManager.PublishVisibleStreamingTouches(
			touchSet, activeRenderFrameId, viewReason);
	}
	std::vector<std::uint32_t> startupHeldViews;
	if(!editorModeEnabled)
		if(auto* native = dynamic_cast<VulkanContext*>(rhi.get()))
			if(const auto startupPublication = renderFramePublicationStore.Load())
			{
				// Prepare optional camera authoring before acquiring. Until its exact
				// owner reaches a sealed frame, EndFrame uses its real black fallback;
				// an empty present is never reported as an authored camera draw.
				PreparePostProcessAuthoringViews(*startupPublication, *native, true);
				std::lock_guard lock(graphicsSettingsState->mutex);
				for(std::uint32_t index = 0; index < startupPublication->presentationInputs.size(); ++index)
				{
					const auto& actual = startupPublication->presentationInputs[index];
					if(actual.output.kind != RenderOutputKind::MainRuntimeView) continue;
					if(std::any_of(graphicsSettingsState->runtimeAuthoringStartup.begin(),
						graphicsSettingsState->runtimeAuthoringStartup.end(), [&](const auto& startup) {
							return startup.waiting && !startup.finished && startup.lifecycle == graphicsSettingsState->lifecycle
								&& startup.target.camera == actual.graphicsCamera && startup.target.view == actual.graphicsView;
						})) startupHeldViews.push_back(index);
				}
			}
	rhi->SetGlobalTaskShaderCullingEnabled(taskShaderCullingEnabled);
	{
		TERRAENGINE_PROFILE_SCOPE("RenderSystem: RHI Begin Frame", TerraEngine::Profiling::ProfilerModuleId::CpuEngine);
		rhi->BeginFrame();
	}
	// BeginFrame first retires and clears the reused backend frame slot. Publish
	// the sealed all-view plan only after that reset; publishing it earlier would
	// let Vulkan erase pending compute work before the first view records it.
	const bool backendAccepted = rhi->ConsumeRenderFramePublication(renderFramePublicationStore.Load());
	if(!backendAccepted)
	{
		TERRAENGINE_LOG(LogLevel::Error,
			"Render backend rejected frame " << activeRenderFrameId
				<< " immutable publication before command recording.");
	}
	const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>
		sealedPublication = renderFramePublicationStore.Load();
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	bool replayHeldNormalView = false;
	// Copy readiness at the protected render-system boundary. Native fence
	// completion never takes a live scene or resource manager lock.
	if (backendAccepted && sealedPublication && TerraEngine::TestSupport::WaterPerformance::Enabled())
	{
		const auto request = resourceManager.GetRequestDiagnostics();
		const auto& sceneManager = SceneManager::Instance();
		TerraEngine::TestSupport::WaterPerformance::SetProtectedInputs(sealedPublication,
			sceneManager.GetActiveScene(), sceneManager.GetSceneRoot(),
			{true, request.admitting, request.epoch, request.pending, request.physicalTasks});
	}
#endif
	for(std::uint32_t publicationViewIndex = 0u;
		backendAccepted && sealedPublication != nullptr
		&& publicationViewIndex < sealedPublication->views.size(); ++publicationViewIndex)
	{
		TERRAENGINE_PROFILE_SCOPE("RenderSystem: RHI Render Prepared View", TerraEngine::Profiling::ProfilerModuleId::CpuEngine);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		// Keep UI/Scene presenting while readback waits. No hidden temporal
		// history frame may advance between the frozen sequence samples.
		if (!TerraEngine::TestSupport::AdmitGameViewGraphicsReplayFrame(
			sealedPublication->presentationInputs[publicationViewIndex], sealedPublication->frameId, publicationViewIndex))
		{
			replayHeldNormalView = true;
			continue;
		}
#endif
		if(std::find(startupHeldViews.begin(), startupHeldViews.end(), publicationViewIndex) != startupHeldViews.end())
			continue;
		rhi->RenderFrame(sealedPublication, publicationViewIndex);
	}
	// Capture target generations are backend-owned and become authoritative only
	// after the corresponding offscreen view has been rendered. Attach that exact
	// tuple before exposing the retained identity table to asynchronous picking.
	if(sceneCaptureProcessed)
	{
		const auto metadata = rhi->GetConventionalVisibilityIdentityTargetMetadata(
			RenderViewType::Scene, true);
		if(metadata && metadata->frameId == completedSceneCaptureIdentitySnapshot.frameId
			&& metadata->rendererGeneration
				== completedSceneCaptureIdentitySnapshot.rendererGeneration
			&& metadata->originGeneration
				== completedSceneCaptureIdentitySnapshot.originGeneration
			&& metadata->spatialGeneration
				== completedSceneCaptureIdentitySnapshot.spatialGeneration
			&& metadata->residencyGeneration
				== completedSceneCaptureIdentitySnapshot.residencyGeneration)
			completedSceneCaptureIdentitySnapshot.targetGeneration =
				metadata->targetGeneration;
	}
	if(gameCaptureProcessed)
	{
		const auto metadata = rhi->GetConventionalVisibilityIdentityTargetMetadata(
			RenderViewType::Game, true);
		if(metadata && metadata->frameId == completedGameCaptureIdentitySnapshot.frameId
			&& metadata->rendererGeneration
				== completedGameCaptureIdentitySnapshot.rendererGeneration
			&& metadata->originGeneration
				== completedGameCaptureIdentitySnapshot.originGeneration
			&& metadata->spatialGeneration
				== completedGameCaptureIdentitySnapshot.spatialGeneration
			&& metadata->residencyGeneration
				== completedGameCaptureIdentitySnapshot.residencyGeneration)
			completedGameCaptureIdentitySnapshot.targetGeneration =
				metadata->targetGeneration;
	}
	if (!captureRequestsForReadback.empty())
	{
		std::lock_guard<std::mutex> lock(statsMutex);
		for (TerraEngine::Renderer::RenderCaptureRequest& captureRequest : captureRequestsForReadback)
		{
			submittedCaptureReadbackRequests.push_back(std::move(captureRequest));
		}
	}
	if (TerraEngine::Renderer::RenderDiagnosticsRequested())
	{
		renderGraphDiagnostics.backendFallbacks.push_back(
			"Visible draw command cache hits: "
			+ std::to_string(visibleCommandCache.hitCount)
			+ "/"
			+ std::to_string(visibleCommandCache.hitCount + visibleCommandCache.missCount));
		renderGraphDiagnostics.backendFallbacks.push_back(
			"Shadow draw list cache hits: "
			+ std::to_string(shadowDrawListCache.hitCount)
			+ "/"
			+ std::to_string(shadowDrawListCache.hitCount + shadowDrawListCache.missCount));
		renderGraphDiagnostics.backendFallbacks.push_back(
			"Persistent render packet cache hits: "
			+ std::to_string(rendererPreparationSummary.renderPacketCache.cacheHits)
			+ "/"
			+ std::to_string(rendererPreparationSummary.renderPacketCache.packetCount));
	}
	{
		TERRAENGINE_PROFILE_SCOPE("RenderSystem: RHI End Frame", TerraEngine::Profiling::ProfilerModuleId::CpuEngine);
		rhi->EndFrame();
	}
	// Prepare the complete fixed-exposure target set from the actual sealed
	// camera outputs. New settings can become visible at the next protected
	// capture only after every eligible view's native candidate succeeds.
	using namespace TerraEngine::Renderer::GraphicsSettings;
	auto* vulkan = dynamic_cast<VulkanContext*>(rhi.get());
	const auto recorded = backendAccepted && vulkan && sealedPublication
		? vulkan->ReadRecordedGraphicsViews(sealedPublication->frameId) : std::vector<VulkanContext::RecordedGraphicsView>{};
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	if (sealedPublication && TerraEngine::TestSupport::IsGameViewGraphicsReplayEnabled())
		for (std::uint32_t index = 0; index < sealedPublication->presentationInputs.size(); ++index)
			if (std::none_of(recorded.begin(), recorded.end(), [index](const auto& row) { return row.publicationIndex == index; }))
				TerraEngine::TestSupport::DiscardGameViewGraphicsReplayFrame(sealedPublication->frameId, index);
#endif
	// A withheld editor viewport can sample its target only after Vulkan has
	// recorded a matching normal view. Indexed topology preparation can leave a
	// view unrecorded for several frames while its workers and uploads settle.
	if (editorModeEnabled && initialSceneHiddenViews.load(std::memory_order_relaxed) != 0u)
	{
		using State = RenderSystemLifetimeState::InitialSceneState;
		std::uint8_t readyViews = 0u;
		for (const auto& view : recorded)
		{
			const auto kind = sealedPublication->presentationInputs[view.publicationIndex].output.kind;
			if (kind == RenderOutputKind::SceneView) readyViews |= State::SceneView;
			if (kind == RenderOutputKind::GameView) readyViews |= State::GameView;
		}
		initialSceneHiddenViews.fetch_and(static_cast<std::uint8_t>(~readyViews), std::memory_order_release);
	}
	const bool hasDedicatedCapture = sealedPublication && std::any_of(sealedPublication->presentationInputs.begin(),
		sealedPublication->presentationInputs.end(), [](const auto& view) {
			return view.output.kind == RenderOutputKind::OffscreenTexture;
		});
	if(vulkan && sealedPublication && backendAccepted)
	{
		const auto& views = sealedPublication->presentationInputs;
		const auto plannedScene = std::find_if(views.begin(), views.end(), [](const auto& view) {
			return view.output.kind == RenderOutputKind::SceneView;
		});
		if(plannedScene == views.end())
		{
			// A synchronous camera capture can run between editor frames. It
			// doesn't close the existing Scene viewport or retire its settings.
			if(!hasDedicatedCapture) RegisterSceneViewGraphicsOutput({}, 1u);
		}
		else if(const auto accepted = std::find_if(recorded.begin(), recorded.end(), [&](const auto& view) {
			return view.publicationIndex == static_cast<std::size_t>(plannedScene - views.begin());
		}); accepted != recorded.end())
		{
			const glm::uvec2 extent{accepted->width, accepted->height};
			RegisterSceneViewGraphicsOutput(extent, vulkan->ReadSpatialAAModeMask(extent));
		}
		// A planned viewport with a skipped submission retains its last scope.
	}
	if(sealedPublication && backendAccepted)
	{
		auto cameraViews = TerraEngine::Renderer::CollectPublishedGraphicsCameraTargets(*sealedPublication);
		for(auto& view : cameraViews)
		{
			const auto evidence = std::find_if(recorded.begin(), recorded.end(), [&](const auto& admitted) {
				return admitted.publicationIndex == view.publicationIndex;
			});
			view.width = evidence == recorded.end() ? 0 : evidence->width;
			view.height = evidence == recorded.end() ? 0 : evidence->height;
			if(view.width != 0 && view.height != 0 && vulkan)
				view.spatialAAModeMask = vulkan->ReadSpatialAAModeMask({view.width, view.height});
		}
		std::erase_if(cameraViews, [](const auto& view) { return view.width == 0 || view.height == 0; });
		auto& owner = *graphicsSettingsState;
		std::lock_guard lock(owner.mutex);
		for(auto& view : cameraViews)
		{
			auto& identity = *view.target.view;
			// A camera or extent change retires the prior view generation even
			// when Vulkan reuses the same physical output index for both views.
			const auto known = std::find_if(owner.publishedCameraViews.begin(), owner.publishedCameraViews.end(), [&](const auto& previous) {
				const auto& prior = *previous.target.view;
				return previous.target.camera == view.target.camera && prior.viewType == identity.viewType
					&& prior.outputKind == identity.outputKind && prior.outputId == identity.outputId
					&& previous.width == view.width && previous.height == view.height;
			});
			if(known != owner.publishedCameraViews.end()) identity.lifetimeGeneration = known->target.view->lifetimeGeneration;
			else if(identity.lifetimeGeneration == 0) identity.lifetimeGeneration = owner.nextCameraViewLifetime++;
			// Record physical ownership only for the exact already-bound camera.
			// First-frame registrations establish a lifetime for later receipts.
			const auto& presentation = sealedPublication->presentationInputs[view.publicationIndex];
			const auto evidence = std::find_if(recorded.begin(), recorded.end(), [&](const auto& admitted) {
				return admitted.publicationIndex == view.publicationIndex;
			});
			if (evidence != recorded.end() && evidence->physicalPassGeneration != 0
				&& presentation.graphicsView == view.target.view && presentation.graphicsSettings)
			{
				view.candidateIdentity = TerraEngine::Renderer::GraphicsCameraCandidateIdentity{
					view.target, presentation.graphicsSettings->lifecycle, presentation.graphicsSettings->revision,
					evidence->internalWidth, evidence->internalHeight, view.width, view.height,
					evidence->physicalPassGeneration, evidence->historyCompatibilityGeneration};
			}
		}
		if(hasDedicatedCapture
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			|| replayHeldNormalView
#endif
		)
		{
			for(const auto& previous : owner.publishedCameraViews)
			{
				if(!previous.target.camera || !previous.target.view || previous.target.view->outputKind == RenderOutputKind::OffscreenTexture) continue;
				const auto& prior = *previous.target.view;
				const auto& camera = *previous.target.camera;
				if(std::find(renderFrameSnapshot.graphicsCameraIdentities.begin(), renderFrameSnapshot.graphicsCameraIdentities.end(), camera)
					== renderFrameSnapshot.graphicsCameraIdentities.end()) continue;
				if(std::any_of(cameraViews.begin(), cameraViews.end(), [&](const auto& fresh) { return fresh.target == previous.target; })) continue;
				bool plannedOutput = false, plannedPriorCamera = false;
				for(const auto& planned : sealedPublication->presentationInputs)
				{
					const auto& output = planned.output;
					if(output.kind != prior.outputKind || output.diagnosticsView != prior.viewType || output.outputId != prior.outputId) continue;
					plannedOutput = true;
					const bool nativeRuntimeExtent = output.kind == RenderOutputKind::MainRuntimeView && output.targetSize == glm::uvec2{};
					plannedPriorCamera |= planned.graphicsCamera == camera && (nativeRuntimeExtent
						|| output.targetSize == glm::uvec2{previous.width, previous.height});
				}
				if(plannedOutput && !plannedPriorCamera) continue;
				// Retain the existing authority without inventing a native row for
				// this capture frame. Genuine replacements still use recorded rows.
				auto retained = previous;
				retained.publicationIndex = std::numeric_limits<std::uint32_t>::max();
				cameraViews.push_back(std::move(retained));
			}
		}
		if(vulkan && !recorded.empty()) vulkan->RetireInactiveCameraPostProcessTargets(cameraViews);
		owner.publishedCameraViews = std::move(cameraViews);
		std::optional<std::uint32_t> gameModes;
		for(const auto& admitted : recorded)
		{
			const auto& view = sealedPublication->presentationInputs[admitted.publicationIndex];
			const auto& output = view.output;
			if(output.kind != RenderOutputKind::GameView && output.kind != RenderOutputKind::MainRuntimeView) continue;
			owner.publishedGameExtent = {admitted.width, admitted.height};
			// Query the intersection of views that will inherit a Game AA
			// change. The Scene receiver and explicit camera AA own their values.
			if(output.diagnosticsView != RenderViewType::Game || !vulkan
				|| (view.graphicsCamera && owner.controller.CameraOverrides(*view.graphicsCamera, GraphicsSettingId::AntiAliasingMode)))
				continue;
			const auto modes = vulkan->ReadSpatialAAModeMask({admitted.width, admitted.height});
			gameModes = gameModes ? (*gameModes & modes) : modes;
		}
		if(gameModes || (!hasDedicatedCapture
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			&& !replayHeldNormalView
#endif
		)) owner.publishedGameSpatialAAModeMask = gameModes;
	}
	if(vulkan && sealedPublication && backendAccepted && !recorded.empty())
		PreparePostProcessAuthoringViews(*sealedPublication, *vulkan);
	PrepareFrameGraphicsSettingsResources(sealedPublication, {vulkan, recorded});
	TerraEngine::Renderer::ApplyVirtualGeometryCapabilityDiagnostics(
		renderGraphDiagnostics,
		CollectVirtualGeometryCapabilityDiagnostics(
			*rhi,
			backendCapabilities,
			{
				activeRenderFrameId,
				renderFrameSnapshot.viewRequests.front().outputId,
				snapshotRendererGeneration
			}));

	return sealedPublication;
}

void RenderSystem::PrepareFrameGraphicsSettingsResources(
	const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>& sealedPublication,
	const FrameRecordedGraphicsOutputs& outputs)
{
	using namespace TerraEngine::Renderer::GraphicsSettings;
	auto& resourceManager = ResourceManager::Instance();
	auto* vulkan = outputs.backend;
	const auto recorded = outputs.recorded;
	// Game, Scene and preview use the same candidate storage. Prepare only
	// the first pending owner and publish through its existing receipt.
	const auto pending = GetPendingGraphicsSettingsResourcePreparation();
	if(pending && sealedPublication && !recorded.empty())
	{
		// Resource preparation consumes the same validated write footprint as
		// publication, including an explicit request to write an equal value.
		const auto& intent = pending->acceptedIntent;
		const bool processingChanged = intent && std::any_of(intent->affectedSettings.begin(), intent->affectedSettings.end(),
			IsCameraPostProcessSetting);
		const bool managed = intent && intent->provenance.origin == GraphicsRequestOrigin::ManagedGameplay;
		if(intent && !processingChanged && !managed)
		{
			// Shadow filtering uses a published Vulkan uniform and the terrain
			// sampler path consumes the committed quality on the next view. With
			// a real view accepted on this generation these require no temporary
			// image allocation at this boundary.
			CompleteGraphicsSettingsResourcePreparation(pending->requestId, pending->lifecycle,
				pending->lifecycle.backendResourceGeneration == sealedPublication->backendResourceGeneration);
		}
		else if(processingChanged || managed)
		{
			std::vector<std::pair<std::uint32_t, GraphicsSettingsSnapshot>> views;
			std::shared_ptr<const GameViewManagedReconciliation> joinedPreview;
			std::optional<std::uint32_t> joinedPreviewIndex;
			bool waitingForAssets = false;
			// Scene View owns its raster independently. A Scene-only frame cannot
			// certify a new Game raster that no active Game/capture output consumes.
			const bool hasCameraConsumer = std::any_of(sealedPublication->presentationInputs.begin(), sealedPublication->presentationInputs.end(),
				[&](const auto& view) { return view.output.kind != RenderOutputKind::SceneView
					&& (pending->snapshot.target.scope == GraphicsScope::Game || view.graphicsCamera == pending->snapshot.target.camera); });
			bool prepared = vulkan && pending->lifecycle.backendResourceGeneration == sealedPublication->backendResourceGeneration;
			std::string reason;
			auto failure = GraphicsRequestReason::PreparationFailed;
			if(prepared)
			{
				auto& owner = *graphicsSettingsState;
				{
					std::lock_guard lock(owner.mutex);
					for(const auto& admitted : recorded)
					{
						const auto& view = sealedPublication->presentationInputs[admitted.publicationIndex];
						if(view.graphicsCamera && !view.graphicsView) continue;
						if(pending->snapshot.target.scope == GraphicsScope::Camera
							&& (view.graphicsCamera != pending->snapshot.target.camera || !view.graphicsView)) continue;
						const GraphicsTarget target = view.graphicsCamera && view.graphicsView
							? GraphicsTarget{GraphicsScope::Camera, view.graphicsCamera, view.graphicsView} : GraphicsTarget{};
						views.emplace_back(admitted.publicationIndex, owner.controller.ProjectCandidateForView(*pending, target));
					}
				}
				for(auto& [index, proposed] : views)
					if(sealedPublication->presentationInputs[index].output.kind == RenderOutputKind::SceneView)
						proposed = ProjectSceneViewGraphicsSettings(proposed);
				std::lock_guard lock(owner.mutex);
				const auto displayed = owner.gameView.CurrentContext();
				if (managed && displayed.target && displayed.target->camera && displayed.lifecycle == pending->lifecycle)
				{
					const auto exact = std::find_if(views.begin(), views.end(), [&](const auto& row) {
						const auto& view = sealedPublication->presentationInputs[row.first];
						return view.output.kind == RenderOutputKind::GameView && view.graphicsCamera == displayed.target->camera
							&& view.graphicsView == displayed.target->view;
					});
					if (exact != views.end())
					{
						auto& proposed = exact->second;
						const auto& view = sealedPublication->presentationInputs[exact->first];
						const auto& authored = view.graphicsAuthoring;
						std::vector<GraphicsSettingId> affected;
						const bool game = intent->target.scope == GraphicsScope::Game;
						const bool restore = intent->provenance.source == GraphicsRequestSource::PreferencesRestore;
						if (authored && authored->source && authored->target == *displayed.target)
						{
							// Reuse the captured layer inputs. Resolving against an already
							// blended image would apply weighted volumes twice.
							auto input = std::make_shared<PostProcessViewAuthoringInput>(*authored->source);
							if (game) input->inheritedBase = std::make_shared<GraphicsSettingsSnapshot>(pending->snapshot);
							for (const auto field : intent->affectedSettings)
							{
								const auto value = std::find_if(proposed.values.begin(), proposed.values.end(), [field](const auto& entry) { return entry.id == field; });
								if (value == proposed.values.end()) continue;
								if (!game)
								{
									std::erase_if(input->layers.runtimeCameraOverrides, [field](const auto& old) { return old.id == field; });
									if (intent->operation != GraphicsRequestOperation::Reset) input->layers.runtimeCameraOverrides.push_back(*value);
								}
								else if (restore)
								{
									const auto* descriptor = FindGraphicsSetting(*owner.catalog, field);
									if (!descriptor || !descriptor->cameraScope || !descriptor->gameScope || !descriptor->available) continue;
									std::erase_if(input->layers.playerOverrides, [field](const auto& old) { return old.id == field; });
									if (std::find(input->layers.playerAllowedSettings.begin(), input->layers.playerAllowedSettings.end(), field)
										== input->layers.playerAllowedSettings.end()) input->layers.playerAllowedSettings.push_back(field);
									const auto restored = std::find_if(pending->snapshot.values.begin(), pending->snapshot.values.end(),
										[field](const auto& entry) { return entry.id == field; });
									if (restored != pending->snapshot.values.end()) input->layers.playerOverrides.push_back(*restored);
									affected.push_back(field);
								}
							}
							auto resolved = PreparePostProcessViewAuthoring(std::move(input));
							if (!resolved.candidate)
							{
								prepared = false;
								failure = resolved.reason;
								reason = std::move(resolved.detail);
							}
							else
							{
								auto& resolvedProfile = resolved.candidate->resolved;
								proposed.values = std::move(resolvedProfile.settings.values);
								proposed.customPostProcessStages = authored->settings->customPostProcessStages;
								if (game)
									for (const auto field : intent->affectedSettings)
										if (std::find(resolvedProfile.gameInherited.begin(), resolvedProfile.gameInherited.end(), field) != resolvedProfile.gameInherited.end())
											affected.push_back(field);
							}
						}
						else if (game)
						{
							for (const auto field : intent->affectedSettings)
								if (!owner.controller.CameraOverrides(*displayed.target->camera, field)) affected.push_back(field);
						}
						if (prepared)
						{
							GraphicsAAConfiguration aa;
							if (ResolveGraphicsAAConfiguration(proposed.values, aa) == GraphicsRequestReason::None)
							{
								proposed.sampleCount = aa.sampleCount;
								proposed.outputWidth = displayed.outputWidth;
								proposed.outputHeight = displayed.outputHeight;
								proposed.internalWidth = ResolveGraphicsAAInternalDimension(displayed.outputWidth, aa);
								proposed.internalHeight = ResolveGraphicsAAInternalDimension(displayed.outputHeight, aa);
							}
							auto context = displayed;
							context.base = std::make_shared<GraphicsSettingsSnapshot>(proposed);
							std::sort(affected.begin(), affected.end());
							affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
							auto staged = owner.gameView.StageManaged({intent, std::move(context), std::move(affected)});
							if (staged.reason != GraphicsRequestReason::None)
							{ prepared = false; failure = staged.reason; reason = std::move(staged.detail); }
							else if (staged.candidate)
							{ joinedPreview = std::move(staged.candidate); joinedPreviewIndex = exact->first; }
						}
					}
				}
				for(const auto& [index, proposed] : views)
				{
					if (!prepared) break;
					const auto color = ResolvePostProcessColorSettings(proposed.values);
					PostProcessEffectSettings effects;
					if(ResolvePostProcessEffectSettings(proposed.values, effects) != GraphicsRequestReason::None)
					{
						prepared = false;
						reason = "The requested camera effect values could not be resolved.";
						break;
					}
					const auto off = TerraEngine::EMPTY_UUID;
					for(const auto& id : {color.grading ? color.curve : off, color.grading ? color.lut : off,
						effects.lensDirt.Active() ? effects.lensDirt.texture : off})
					{
						if(id == TerraEngine::EMPTY_UUID || resourceManager.AcquireTextureSnapshot(id)) continue;
						auto load = std::find_if(owner.pendingPostProcessLookups.begin(), owner.pendingPostProcessLookups.end(),
							[&](const auto& entry) { return entry.first == id; });
						if(load == owner.pendingPostProcessLookups.end())
						{
							const auto path = resourceManager.GetRegisteredAssetPath(id, AssetType::Texture);
							if(path.empty())
							{
								prepared = false;
								reason = "A requested post-processing texture asset is unregistered.";
								break;
							}
							// The existing worker loader owns texture decoding. Poll its
							// receipt on the next frame without blocking this boundary.
							owner.pendingPostProcessLookups.emplace_back(id, resourceManager.LoadTextureAsync(path));
							load = std::prev(owner.pendingPostProcessLookups.end());
						}
						if(!load->second.valid() || (load->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready
							&& load->second.get() != id))
						{
							prepared = false;
							reason = "A requested post-processing texture asset could not be loaded.";
							break;
						}
						waitingForAssets = true;
					}
					if(!prepared) break;
				}
			}
			if(!waitingForAssets || !prepared)
			{
				bool qualifiedPostProcess = false;
				std::optional<RenderGraphicsSettingsState::SceneProjectionQualification> qualifiedScene;
				bool waitingForGeometry = false;
				if(prepared)
					for(const auto& [index, proposed] : views)
					{
						const auto settings = TerraEngine::Renderer::BuildPostProcessGraphSettings(proposed);
						const auto actual = std::find_if(recorded.begin(), recorded.end(), [&](const auto& view) {
							return view.publicationIndex == index;
						});
						if (actual != recorded.end() && (settings.variableRateShading || (settings.coverageAA && settings.temporalResolve)))
						{
							GraphicsAAConfiguration aa;
							if (ResolveGraphicsAAConfiguration(proposed.values, aa) != GraphicsRequestReason::None)
							{ prepared = false; failure = GraphicsRequestReason::InvalidValue; break; }
							const auto capabilities = vulkan->ReadGraphicsCatalogCapabilities(!editorModeEnabled).cameraRaster;
							const auto qualification = QualifyGameViewRasterConfiguration(aa, capabilities,
								sealedPublication->backendResourceGeneration, ResolveGraphicsAAInternalDimension(actual->width, aa),
								ResolveGraphicsAAInternalDimension(actual->height, aa));
							if (qualification != GraphicsRasterQualification::Qualified)
							{
								prepared = false;
								failure = GraphicsRequestReason::Unsupported;
								reason = GraphicsRasterQualificationDetail(qualification);
								break;
							}
						}
						if (settings.RequiresEffectGeometry())
						{
							const bool ready = vulkan->PrepareIndexedRasterCandidate(*sealedPublication, index,
									proposed, reason, waitingForGeometry);
							if (waitingForGeometry) break;
							if (!ready) { prepared = false; break; }
							qualifiedPostProcess = true;
						}
						if(!settings.HasCameraPasses()) continue;
						if(settings.spatialAA)
						{
							if(actual == recorded.end()
								|| (vulkan->ReadSpatialAAModeMask({actual->width, actual->height}) & (1u << settings.antiAliasingMode)) == 0)
							{
								prepared = false;
								failure = GraphicsRequestReason::Unsupported;
								reason = "The requested spatial AA mode does not support an affected native view.";
								break;
							}
						}
						if(!vulkan->PreparePostProcessCandidate(sealedPublication->presentationInputs[index], proposed, reason))
						{
							prepared = false;
							break;
						}
						qualifiedPostProcess = true;
						const auto& output = sealedPublication->presentationInputs[index].output;
						if(editorModeEnabled && output.kind == RenderOutputKind::SceneView)
						{
							auto& owner = *graphicsSettingsState;
							std::lock_guard lock(owner.mutex);
							const auto& scene = owner.scene;
							if(!scene.registered || scene.view.outputId != output.outputId || scene.view.outputKind != output.kind
								|| scene.extent != glm::uvec2(proposed.outputWidth, proposed.outputHeight))
							{
								prepared = false; failure = GraphicsRequestReason::StaleLifetime;
								reason = "The native Scene projection no longer matches its registered viewport."; break;
							}
							// This is real Scene resource preparation, not certification
							// of the absent Game raster or a claim of rendered pixels.
							auto certified = std::make_shared<GraphicsSettingsSnapshot>(proposed);
							certified->postProcessResourceGeneration = sealedPublication->backendResourceGeneration;
							qualifiedScene = RenderGraphicsSettingsState::SceneProjectionQualification{scene.view, scene.epoch,
								scene.controller.Snapshot()->revision, pending->snapshot.revision, scene.extent, std::move(certified), pending->snapshot.values};
						}
					}
				if (prepared && !waitingForGeometry && joinedPreview && joinedPreviewIndex)
				{
					const auto& projected = *joinedPreview->snapshot;
					const auto plan = TerraEngine::Renderer::BuildPostProcessGraphSettings(projected);
					const auto index = *joinedPreviewIndex;
					const bool geometryReady = !plan.RequiresEffectGeometry() || vulkan->PrepareIndexedRasterCandidate(
						*sealedPublication, index, projected, reason, waitingForGeometry);
					prepared = geometryReady && vulkan->PreparePostProcessCandidate(sealedPublication->presentationInputs[index], projected, reason);
					if (prepared)
					{
						auto& owner = *graphicsSettingsState;
						std::lock_guard lock(owner.mutex);
						auto qualified = owner.gameView.QualifyManaged(joinedPreview, sealedPublication->backendResourceGeneration, sealedPublication->frameId);
						joinedPreview = std::move(qualified.candidate);
						prepared = bool(joinedPreview);
						if (!prepared) { failure = qualified.reason; reason = std::move(qualified.detail); }
					}
				}
				if(!reason.empty() && !waitingForGeometry)
					TERRAENGINE_LOG(LogLevel::Warning, "Graphics settings resource preparation failed: " << reason);
				if((!prepared || waitingForGeometry) && vulkan) vulkan->DiscardPostProcessCandidates();
				if(!waitingForGeometry && (!views.empty() || !prepared))
				{
					const auto qualification = editorModeEnabled && prepared && !hasCameraConsumer
						&& pending->snapshot.target.scope == GraphicsScope::Game && pending->activation == GraphicsActivation::Rebuild && processingChanged
						&& std::all_of(intent->affectedSettings.begin(), intent->affectedSettings.end(), IsCameraPostProcessSetting)
						? GraphicsResourceQualification::DeferredWithoutConsumers : GraphicsResourceQualification::Required;
					if(qualification == GraphicsResourceQualification::DeferredWithoutConsumers && qualifiedScene)
					{
						// Keep this private Scene participant with the same canonical
						// completion; protected publication adopts both or neither.
						auto& owner = *graphicsSettingsState; std::lock_guard lock(owner.mutex);
						owner.resourceCompletions.push_back({pending->requestId, pending->lifecycle, prepared, qualifiedPostProcess,
							failure, std::move(joinedPreview), std::move(reason), qualification, std::move(qualifiedScene)});
					}
					else CompleteGraphicsSettingsResourcePreparation(pending->requestId, pending->lifecycle, prepared,
						prepared && qualifiedPostProcess, failure, std::move(joinedPreview), std::move(reason), qualification);
				}
			}
		}
	}
	else if(vulkan && sealedPublication)
	{
		// Scene work shares native candidate storage with Game. Only one owner
		// prepares and publishes in a given protected transaction.
		if(const auto pendingScene = GetPendingSceneViewGraphicsSettingsResourcePreparation())
		{
			const auto scene = std::find_if(recorded.begin(), recorded.end(), [&](const auto& row) {
				return sealedPublication->presentationInputs[row.publicationIndex].output.kind == RenderOutputKind::SceneView;
			});
			if(scene != recorded.end())
			{
				const auto plan = TerraEngine::Renderer::BuildPostProcessGraphSettings(pendingScene->snapshot);
				const bool effectGeometry = plan.RequiresEffectGeometry();
				const bool compatible = !plan.spatialAA
					|| (vulkan->ReadSpatialAAModeMask({scene->width, scene->height}) & (1u << plan.antiAliasingMode)) != 0u;
				std::string failure;
				bool waitingForGeometry = false;
				const bool geometryReady = !effectGeometry || (compatible && vulkan->PrepareIndexedRasterCandidate(
					*sealedPublication, scene->publicationIndex, pendingScene->snapshot, failure, waitingForGeometry));
				const bool prepared = compatible && geometryReady && vulkan->PreparePostProcessCandidate(
					sealedPublication->presentationInputs[scene->publicationIndex], pendingScene->snapshot, failure);
				if (!waitingForGeometry)
				{
					if(!failure.empty()) TERRAENGINE_LOG(LogLevel::Warning, failure);
					if(!prepared) vulkan->DiscardPostProcessCandidates();
					CompleteSceneViewGraphicsSettingsResourcePreparation(pendingScene->requestId, pendingScene->lifecycle,
						prepared, prepared && (effectGeometry || plan.HasCameraPasses()),
						compatible ? GraphicsRequestReason::PreparationFailed : GraphicsRequestReason::Unsupported);
				}
			}
		}
		else if (const auto preview = GetPendingGameViewGraphicsSettingsPreparation())
		{
			// Use the active Game image's exact owner. Preparing another
			// camera on the same physical output must not publish this edit.
			const auto game = std::find_if(recorded.rbegin(), recorded.rend(), [&](const auto& row) {
				const auto& view = sealedPublication->presentationInputs[row.publicationIndex];
				return view.output.kind == RenderOutputKind::GameView;
			});
			if (game != recorded.rend() && preview->context.target && preview->snapshot)
			{
				const auto& view = sealedPublication->presentationInputs[game->publicationIndex];
				const auto& target = *preview->context.target;
				const bool exact = target.camera == view.graphicsCamera && target.view == view.graphicsView
					&& preview->context.lifecycle.backendResourceGeneration == sealedPublication->backendResourceGeneration
					&& preview->context.outputWidth == game->width && preview->context.outputHeight == game->height;
				std::string failure;
				bool waitingForGeometry = false;
				bool prepared = false;
				auto reason = exact ? GraphicsRequestReason::PreparationFailed : GraphicsRequestReason::StaleLifetime;
				if (exact)
				{
					const auto plan = TerraEngine::Renderer::BuildPostProcessGraphSettings(*preview->snapshot);
					const bool compatible = !plan.spatialAA
						|| (vulkan->ReadSpatialAAModeMask({game->width, game->height})
							& (1u << plan.antiAliasingMode)) != 0u;
					const bool geometryReady = !plan.RequiresEffectGeometry() || (compatible
						&& vulkan->PrepareIndexedRasterCandidate(*sealedPublication, game->publicationIndex,
							*preview->snapshot, failure, waitingForGeometry));
					prepared = compatible && geometryReady
						&& vulkan->PreparePostProcessCandidate(view, *preview->snapshot, failure);
					if (!compatible)
					{
						reason = GraphicsRequestReason::Unsupported;
						failure = "The spatial AA mode is unavailable at the Game View output extent.";
					}
				}
				else
					failure = "The displayed Game camera or viewport changed while preparing the preview.";
				if (!waitingForGeometry)
				{
					if (!prepared) vulkan->DiscardPostProcessCandidates();
					CompleteGameViewGraphicsSettingsPreparation({preview->candidateId, prepared,
						prepared ? sealedPublication->backendResourceGeneration : 0,
						sealedPublication->frameId, prepared ? GraphicsRequestReason::None : reason, std::move(failure)});
				}
			}
		}
	}
}
