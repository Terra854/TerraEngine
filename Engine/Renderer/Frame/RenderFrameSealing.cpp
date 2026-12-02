#include "Renderer/VirtualGeometry/Selection/VirtualGeometryGpuPlan.h"
#include "Renderer/VirtualGeometry/Selection/VirtualGeometrySelection.h"
#include "Tests/Support/RendererEfficiency/Renderer/RendererEfficiencyFixtureControls.h"
#include "Core/Logger/Logger.h"
#include "Profiling/Profiler.h"
#include "RenderPreparationTasks.h"
#include "Renderer/ShadowWorkPlan.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterSourceRenderDemand.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include "Renderer/Graph/PostProcessPresentationSettings.h"
#include "Renderer/RHI/Vulkan/WaterContactRenderPreparation.h"

#include <new>
// View lowering creates immutable selector/presentation owners consumed by the sealing stage.
#include "RenderFrameSealing.h"
#include "Tests/Support/RendererEfficiency/Renderer/RendererEfficiencyFixtureDepthControls.h"
#include "Profiling/ProfilerScope.h"
#if defined(TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION)
#include "Tests/Support/Water/WaterPoolPreviewProbe.h"
#include "Water/WaterSystem.h"
#endif
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/Water/WaterNativeTrace.h"
#include "Tests/Support/Water/WaterPerformanceReadiness.h"
#include "Water/WaterWaveField.h"
#include <chrono>
#endif
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
namespace
{
	// These are CPU function intervals, never native submission or display proof.
	// Worker rows are emitted only after joining, outside all measured intervals.
	struct WaterCpuPreparationInterval
	{
		std::chrono::steady_clock::time_point begin{},end{};
		bool attempted=false,executed=false;
	};
	void EmitWaterCpuPreparation(const TerraEngine::Renderer::RenderFramePublication& publication,
		const char* stage,const WaterCpuPreparationInterval& interval,
		const TerraEngine::Renderer::RenderViewPresentationInput* view=nullptr,
		glm::uvec2 requestedExtent={},
		const TerraEngine::Renderer::Vulkan::WaterContactVisualState* priorContacts=nullptr,
		std::optional<std::uint32_t> reusedOceanGeometries={}) noexcept
	{
		TerraEngine::TestSupport::WaterNativeTrace::Observe("water-performance-cpu-prepared",[&]{
			using J=nlohmann::json;const auto u=[](std::uint64_t n){return std::to_string(n);};
			const auto label=[](const char* name){const auto* value=std::getenv(name);return value?value:"";};
			J row{{"receiptSchema","water-cpu-preparation-v1"},{"proofScope","CpuPreparationOnly"},{"stage",stage},
				{"runNonce",label("TERRAENGINE_WATER_PERFORMANCE_RUN_NONCE")},{"runId",label("TERRAENGINE_WATER_PERFORMANCE_RUN_ID")},
				{"bootId",label("TERRAENGINE_WATER_PERFORMANCE_BOOT_ID")},{"frame",u(publication.frameId)},
				{"renderer",u(publication.rendererSessionGeneration)},{"backend",u(publication.backendResourceGeneration)},
				{"sceneGeneration",u(publication.sceneGeneration)},{"executed",interval.attempted},
				{"measurementStatus",interval.executed?"Measured":interval.attempted?"Incomplete":"Elided"},
				{"durationNs",nullptr},{"beginNs",nullptr},{"endNs",nullptr},{"clock","steady_clock_nanoseconds"},
				{"view",nullptr},{"settingsRevision",nullptr},{"sourceTarget",nullptr},
				{"sourceTargetAvailable",false},{"sourceTargetReason","Native target is assigned after CPU sealing"},
				{"water",nullptr},{"waves",J::array()},{"graphicsViewLifetime",nullptr},{"projectGeneration",nullptr},{"playSessionGeneration",nullptr}};
			if(interval.executed){const auto ns=[](auto point){return std::chrono::duration_cast<std::chrono::nanoseconds>(point.time_since_epoch()).count();};
				row["beginNs"]=std::to_string(ns(interval.begin));row["endNs"]=std::to_string(ns(interval.end));
				row["durationNs"]=std::to_string(std::chrono::duration_cast<std::chrono::nanoseconds>(interval.end-interval.begin).count());}
			const auto& water=publication.waterPublication.current;
			if(water){row["water"]={{"sceneGeneration",u(water->sceneGeneration)},{"publicationRevision",u(water->publicationRevision)},
				{"epoch",u(water->time.epoch)},{"tick",u(water->time.tick)},{"seconds",water->time.seconds}};
				for(const auto& body:water->bodies)if(body&&body->outdoor&&body->outdoor->waveField){const auto& wave=*body->outdoor->waveField;
					row["waves"].push_back({{"objectId",TerraEngine::ToHexString(body->identity.objectId)},
						{"sceneGeneration",u(wave.identity.sceneGeneration)},{"objectGeneration",u(wave.identity.objectGeneration)},
						{"authoredRevision",u(wave.identity.authoredRevision)},{"componentGeneration",u(wave.componentGeneration)},
						{"transformRevision",u(wave.transformRevision)},{"exactBodyOwner",wave.identity==body->identity&&wave.componentGeneration==body->componentGeneration&&wave.transformRevision==body->transformRevision},
						{"swellBands",wave.swell.size()},{"windBands",wave.wind.size()}});
					auto& resources=row["waves"].back()["resources"];resources=J::array();for(const auto& resource:body->resources)resources.push_back({{"assetId",TerraEngine::ToHexString(resource.assetId)},{"generation",u(resource.generation)}});}}
			if(std::string_view(stage)=="SharedContactVisual"){
				row["actors"]=nullptr;row["priorContactVisual"]=nullptr;
				if(const auto& actors=publication.waterPublication.actors){row["actors"]={{"inputGeneration",u(actors->inputGeneration)},
					{"contactInputGeneration",u(actors->contactInputGeneration)},{"surfaceRevision",u(actors->surfaceRevision)},
					{"contactOwnerPresent",bool(actors->contacts)}};
					if(actors->contacts)row["actors"]["contacts"]={{"inputGeneration",u(actors->contacts->inputGeneration)},
						{"exactCurrentWater",actors->contacts->surface==water},{"completedRows",actors->contacts->completed.size()},
						{"sourceRows",actors->contacts->rows.size()}};}
				if(priorContacts){row["priorContactVisual"]={{"events",priorContacts->events.size()},{"waterRevision",nullptr}};
					if(priorContacts->water){row["priorContactVisual"]["waterRevision"]=u(priorContacts->water->publicationRevision);
						row["priorContactVisual"]["epoch"]=u(priorContacts->water->time.epoch);row["priorContactVisual"]["tick"]=u(priorContacts->water->time.tick);}}
			}
			row["reusedOceanGeometries"]=reusedOceanGeometries?J(*reusedOceanGeometries):J(nullptr);
			if(view){row["view"]=u(view->referenceFrame.viewId);row["outputKind"]=std::uint32_t(view->output.kind);
				row["viewType"]=std::uint32_t(view->output.diagnosticsView);row["outputId"]=view->output.outputId;
				row["referenceFrame"]=u(view->referenceFrame.frameId);row["poseSequence"]=u(view->poseSequence);
				row["requestedExtent"]={requestedExtent.x,requestedExtent.y};
				if(view->graphicsView)row["graphicsViewLifetime"]=u(view->graphicsView->lifetimeGeneration);
				if(view->graphicsSettings){row["settingsRevision"]=u(view->graphicsSettings->revision);row["projectGeneration"]=u(view->graphicsSettings->lifecycle.projectGeneration);row["playSessionGeneration"]=u(view->graphicsSettings->lifecycle.playSessionGeneration);}}
			// Shared contact preparation is charged once per publication, not once
			// per camera. No view/settings/target identity is invented for that row.
			return row;
		});
	}
}
#endif
// Preserve typed output order and transfer existing owning arrays without a second frame copy.
TerraEngine::Renderer::RenderViewPresentationInput RenderSystem::MakeFramePresentationInput(
	RenderViewBuildState&& frame, const RenderOutputRequest& output)
{
		// Transfer only presentation state and backend-neutral evidence. Command
		// materialization intentionally stays out of this new contract: the
		// compact selection and typed submission ranges below describe geometry.
		// The caller has finished the view build, so moving its vectors preserves
		// single ownership and avoids a crowd-sized copy at the queue boundary.
		TerraEngine::Renderer::RenderViewPresentationInput input{};
		input.output = output;
		input.referenceFrame = frame.referenceFrame;
		input.poseSequence = frame.poseSequence;
		input.viewMatrix = frame.viewMatrix;
		input.projectionMatrix = frame.projectionMatrix;
		input.cameraLocalPosition = frame.cameraLocalPosition;
		input.graphicsCamera = frame.graphicsCamera;
		input.graphicsView = frame.graphicsView;
		input.directionalShadowAnchor = frame.directionalShadowAnchor;
		// Pass the canonical center and the exact tier chosen for caster culling.
		// Vulkan allocates that tier and rebases sampling into the current view.
		input.directionalShadowSceneCoverage = frame.directionalShadowSceneCoverage;
		input.deltaTimeSeconds = frame.deltaTimeSeconds;
		input.globalTaskShaderCullingEnabled = frame.globalTaskShaderCullingEnabled;
		input.cullingEpsilon = frame.cullingEpsilon;
		input.activePreset = frame.activePreset;
		input.customOverrideActive = frame.customOverrideActive;
		input.settings = frame.settings;
		input.efficiencyOptions = frame.efficiencyOptions;
		input.efficiencyFixtureIntent = frame.efficiencyFixtureIntent;
		if (input.efficiencyFixtureIntent.controlsApplied && input.efficiencyFixtureIntent.depthControls
			&& input.efficiencyFixtureIntent.depthControls->oracleRecipe) {
			// This conversion already runs in the view preparation job (or the
			// explicitly requested inline reference). Only immutable owned controls
			// are read; no GPU mapping or live scene mutation happens on the worker.
			const auto& recipe=*input.efficiencyFixtureIntent.depthControls->oracleRecipe;
			auto pixels=std::make_shared<std::vector<std::uint32_t>>(std::size_t(recipe.extent.width)*recipe.extent.height);
			if (TerraEngine::Renderer::LightingDepthReduction::MaterializeDepthRecipe(recipe,*pixels))
				input.efficiencyDepthOracleInput=std::move(pixels);
			else {
				input.efficiencyFixtureIntent.controlsApplied=false;
				input.efficiencyFixtureIntent.controlReason="Captured isolated depth recipe could not materialize atomically.";
			}
		}
		input.renderOptimization = frame.renderOptimization;
		input.groupedInstanceRecords = std::move(frame.groupedInstanceRecords);
		input.groupedSubmissions = std::move(frame.groupedSubmissions);
		input.drawResourcePreparationCommandIndices =
			std::move(frame.drawResourcePreparationCommandIndices);
		input.sky = frame.sky;
		input.lightCandidates = std::move(frame.lightCandidates);
		input.editorContextTint = frame.editorContextTint;
		input.sceneViewGridVisible = frame.sceneViewGridVisible;
		input.sceneViewOrthographic = frame.sceneViewOrthographic;
		input.shadowDrawLists = std::move(frame.shadowDrawLists);
		input.uiBatch = std::move(frame.uiBatch);
		input.virtualGeometryPacketEvidenceSignature =
			frame.virtualGeometryPacketEvidenceSignature;
		input.virtualGeometryVisibilitySetupSignature =
			frame.virtualGeometryVisibilitySetupSignature;
		input.retainedVirtualGeometryGpuEvidence =
			std::move(frame.retainedVirtualGeometryGpuEvidence);
		if(input.retainedVirtualGeometryGpuEvidence == nullptr)
		{
			// Standalone frame data owns its packet vectors. Transfer them in this
			// path; cached evidence remains shared through the immutable root.
			input.virtualGeometryPackets = std::move(frame.virtualGeometryGpuPackets);
			input.virtualGeometryBatches = std::move(frame.virtualGeometryGpuBatches);
			input.virtualGeometryFrameSets = std::move(frame.virtualGeometryGpuFrameSets);
			input.virtualGeometryCompactionDispatches =
				std::move(frame.virtualGeometryGpuCompactionDispatches);
			input.virtualGeometryGeneratedSubmissions =
				std::move(frame.virtualGeometryGeneratedSubmissions);
			input.virtualGeometryCounterReadbacks =
				std::move(frame.virtualGeometryCounterReadbacks);
			input.virtualGeometryFallbackRecords =
				std::move(frame.virtualGeometryGpuFallbackRecords);
		}
		input.virtualGeometryVisibilityDiagnosticsRequested =
			frame.virtualGeometryVisibilityDiagnosticsRequested;
		input.virtualGeometryPageRetirements =
			std::move(frame.virtualGeometryPageRetirements);
		input.virtualGeometryDecodedPageUploads =
			std::move(frame.virtualGeometryDecodedPageUploads);
		return input;
	}

// Preserve typed output order and transfer existing owning arrays without a second frame copy.
void RenderSystem::QueueFramePreparedSubmission(const FrameVisibilityInputs& inputs,
	std::vector<PreparedRenderSubmission>& preparedRenderSubmissions, RenderViewBuildState&& preparedFrame,
	RenderOutputRequest output, const std::vector<RenderItemRecord>& commands,
	const TerraEngine::Renderer::Frame::VisibleCommandCacheRecord* cachedRecord)
{
	const auto& retainedRenderTopology = inputs.retainedRenderTopology;
	const auto& renderableDrawCommands = inputs.renderableDrawCommands;

		PreparedRenderSubmission prepared{};
		prepared.output = std::move(output);
		prepared.selection.outputKind = prepared.output.kind;
		prepared.selection.viewType = prepared.output.diagnosticsView;
		prepared.selection.outputId = prepared.output.outputId;
		prepared.selection.generation = std::max<std::uint64_t>(
			1u, activeRenderFrameId);
		prepared.presentation = MakeFramePresentationInput(
			std::move(preparedFrame), prepared.output);
		// Pin the same captured settings root used by graph preparation. Workers
		// resolve explicit output identities and never consult the live controller.
		TerraEngine::Renderer::RenderFrameViewRequest settingsView;
		settingsView.outputKind = prepared.output.kind;
		settingsView.viewType = prepared.output.diagnosticsView;
		settingsView.outputId = prepared.output.outputId;
		settingsView.targetSize = prepared.output.targetSize;
		settingsView.graphicsCamera = prepared.presentation.graphicsCamera;
		settingsView.graphicsView = prepared.presentation.graphicsView;
		TerraEngine::Renderer::BindPostProcessPresentationSettings(
			inputs.renderFrameSnapshot,settingsView,prepared.presentation);
		if(prepared.output.kind == RenderOutputKind::SceneView)
		{
			prepared.presentation.sceneAaRevision = inputs.renderFrameSnapshot.sceneAaRevision;
			prepared.presentation.graphicsView.reset();
			const auto& scene = inputs.renderFrameSnapshot.sceneGraphicsSettings;
			// Resize registration and captured settings must agree before assigning
			// a Scene view lifetime. A first mismatched-size frame has no such proof.
			if(scene && prepared.output.targetSize.x == scene->outputWidth
				&& prepared.output.targetSize.y == scene->outputHeight)
				prepared.presentation.graphicsView = inputs.renderFrameSnapshot.sceneGraphicsView;
		}
		const bool reuseCachedViewLanes = cachedRecord != nullptr
			&& prepared.presentation.editorContextTint == glm::vec4(0.0f)
			&& cachedRecord->stableOrdinals.size() == commands.size()
			&& cachedRecord->selectedLods.size() == commands.size()
			&& cachedRecord->routeSelectors.size() == commands.size()
			&& cachedRecord->editorTints.size() == commands.size()
			&& cachedRecord->commandLanes != nullptr
			&& cachedRecord->commandLanes->size() == commands.size();
		if(reuseCachedViewLanes)
		{
			// A revision-validated cache record already owns the exact compact lanes
			// produced by visibility selection. The first hit resolves stable indices
			// into lifetime keys; later frames share both immutable arrays directly.
			prepared.presentation.retainedCommandLanes = cachedRecord->commandLanes;
			if(cachedRecord->retainedViewSelection == nullptr
				|| cachedRecord->retainedCommandSelectionIndices == nullptr)
			{
				auto retainedSelection = std::make_shared<TerraEngine::Renderer::
					RenderViewSelectionPayload>();
				auto commandSelectionIndices =
					std::make_shared<std::vector<std::uint32_t>>();
				retainedSelection->visibleOrdinals.reserve(commands.size());
				retainedSelection->selectedLods.reserve(commands.size());
				retainedSelection->routeSelectors.reserve(commands.size());
				retainedSelection->packetTemplateIdentities.reserve(commands.size());
				retainedSelection->tintSelectors.reserve(commands.size());
				retainedSelection->editorTints.reserve(commands.size());
				commandSelectionIndices->reserve(commands.size());
				for(std::size_t index = 0u; index < commands.size(); ++index)
				{
					std::uint32_t visibleSelection = TerraEngine::Renderer::
						RenderSlotGenerationKey::kInvalidOrdinal;
					const std::uint32_t renderableIndex =
						cachedRecord->stableOrdinals[index];
					const std::uint32_t identityIndex = renderableIndex
						< renderableDrawCommands.size()
							? renderableDrawCommands[renderableIndex].
								conventionalVisibilityIdentityIndex : 0u;
					if(identityIndex != 0u)
					{
						const std::uint32_t ordinal = identityIndex - 1u;
						const std::shared_ptr<const TerraEngine::Renderer::
							RenderPersistentTopologyRoot>& slotTopology =
								retainedRenderTopology.slotAllocator.topology;
						const std::size_t pageIndex = ordinal
							/ TerraEngine::Renderer::kRenderPublicationPageCapacity;
						const std::size_t slotIndex = ordinal
							% TerraEngine::Renderer::kRenderPublicationPageCapacity;
						const TerraEngine::Renderer::RenderPersistentSlot* persistentSlot =
							slotTopology != nullptr && pageIndex < slotTopology->pages.size()
								&& slotTopology->pages[pageIndex] != nullptr
								&& slotIndex < slotTopology->pages[pageIndex]->slots.size()
									? &slotTopology->pages[pageIndex]->slots[slotIndex] : nullptr;
						if(persistentSlot != nullptr && persistentSlot->IsComplete())
						{
							visibleSelection = static_cast<std::uint32_t>(
								retainedSelection->visibleOrdinals.size());
							retainedSelection->visibleOrdinals.push_back(persistentSlot->key);
							retainedSelection->selectedLods.push_back(
								cachedRecord->selectedLods[index]);
							retainedSelection->routeSelectors.push_back(
								cachedRecord->routeSelectors[index]);
							retainedSelection->packetTemplateIdentities.push_back(
								persistentSlot->packetTemplateIdentity);
							const glm::vec4& editorTint = cachedRecord->editorTints[index];
							retainedSelection->tintSelectors.push_back(
								editorTint == glm::vec4(0.0f) ? 0u : 1u);
							retainedSelection->editorTints.push_back(editorTint);
						}
					}
					commandSelectionIndices->push_back(visibleSelection);
				}
				cachedRecord->retainedViewSelection = std::move(retainedSelection);
				cachedRecord->retainedCommandSelectionIndices =
					std::move(commandSelectionIndices);
			}
			prepared.selection.retainedPayload = cachedRecord->retainedViewSelection;
			prepared.presentation.retainedCommandSelectionIndices =
				cachedRecord->retainedCommandSelectionIndices;
		}
		else
		{
			prepared.presentation.commandLanes.reserve(commands.size());
			prepared.presentation.commandSelectionIndices.reserve(commands.size());
			for(const RenderItemRecord& command : commands)
			{
				prepared.presentation.commandLanes.push_back(
					MakeRenderViewCommandLane(command));
				std::uint32_t visibleSelection = TerraEngine::Renderer::
					RenderSlotGenerationKey::kInvalidOrdinal;
				if(command.conventionalVisibilityIdentityIndex != 0u)
				{
					const std::uint32_t ordinal =
						command.conventionalVisibilityIdentityIndex - 1u;
					const std::shared_ptr<const TerraEngine::Renderer::RenderPersistentTopologyRoot>&
						slotTopology = retainedRenderTopology.slotAllocator.topology;
					const std::size_t pageIndex = ordinal
						/ TerraEngine::Renderer::kRenderPublicationPageCapacity;
					const std::size_t slotIndex = ordinal
						% TerraEngine::Renderer::kRenderPublicationPageCapacity;
					const TerraEngine::Renderer::RenderPersistentSlot* persistentSlot =
						slotTopology != nullptr && pageIndex < slotTopology->pages.size()
							&& slotTopology->pages[pageIndex] != nullptr
							&& slotIndex < slotTopology->pages[pageIndex]->slots.size()
								? &slotTopology->pages[pageIndex]->slots[slotIndex] : nullptr;
					if(persistentSlot != nullptr && persistentSlot->IsComplete())
					{
						visibleSelection = static_cast<std::uint32_t>(
							prepared.selection.visibleOrdinals.size());
						prepared.selection.visibleOrdinals.push_back(persistentSlot->key);
						prepared.selection.selectedLods.push_back(command.selectedVirtualLod);
						prepared.selection.routeSelectors.push_back(
							static_cast<std::uint32_t>(command.geometryRoute));
						prepared.selection.packetTemplateIdentities.push_back(
							persistentSlot->packetTemplateIdentity);
						prepared.selection.tintSelectors.push_back(
							command.editorTint == glm::vec4(0.0f) ? 0u : 1u);
						prepared.selection.editorTints.push_back(command.editorTint);
					}
				}
				prepared.presentation.commandSelectionIndices.push_back(visibleSelection);
			}
		}
		preparedRenderSubmissions.push_back(std::move(prepared));
	}

// Preserve typed output order and transfer existing owning arrays without a second frame copy.
void RenderSystem::CopyFrameVirtualGeometryPayload(RenderViewBuildState& target,
	const TerraEngine::Renderer::Frame::VisibleCommandBuildResult& source)
{
		target.virtualGeometryPacketEvidenceSignature = source.packetEvidenceSignature;
		if(source.cachedRecord != nullptr) {
			// The cache owns immutable evidence for at least this prepared view's
			// lifetime. Share it through backend submission instead of cloning several
			// packet tables that no stage is permitted to mutate.
			target.retainedVirtualGeometryGpuEvidence =
				source.cachedRecord->retainedGpuEvidence;
			target.virtualGeometryGpuPackets.clear();
			target.virtualGeometryGpuBatches.clear();
			target.virtualGeometryGpuFrameSets.clear();
			target.virtualGeometryGpuCompactionDispatches.clear();
			target.virtualGeometryGeneratedSubmissions.clear();
			target.virtualGeometryCounterReadbacks.clear();
			target.virtualGeometryGpuFallbackRecords.clear();
		}
		else {
			target.retainedVirtualGeometryGpuEvidence.reset();
			target.virtualGeometryGpuPackets = source.GpuPacketRecords();
			target.virtualGeometryGpuBatches = source.GpuBatchDescriptors();
			target.virtualGeometryGpuFrameSets = source.GpuPacketFrameSets();
			target.virtualGeometryGpuCompactionDispatches =
				source.GpuCompactionDispatches();
			target.virtualGeometryGeneratedSubmissions =
				source.GeneratedSubmissions();
			target.virtualGeometryCounterReadbacks = source.GpuCounterReadbacks();
			target.virtualGeometryGpuFallbackRecords = source.GpuFallbackRecords();
		}
		// The compute visibility mirror is intentionally opt-in. Ordinary dense VG
		// already renders through mesh tasks, so rebuilding CPU triangles and full
		// pixel buffers without a diagnostics consumer only duplicates frame work.
		target.virtualGeometryVisibilityDiagnosticsRequested =
			TerraEngine::Renderer::RenderDiagnosticsRequested()
			|| std::any_of(source.GpuPacketFrameSets().begin(),
				source.GpuPacketFrameSets().end(),
				[](const GpuVirtualGeometryPacketFrameSet& frameSet) {
					return frameSet.debugMode
						!= VirtualGeometryDebugVisualizationMode::None;
				});
	}

// Preserve typed output order and transfer existing owning arrays without a second frame copy.
void RenderSystem::ApplyFrameSceneContextTint(RenderViewBuildState& target, std::vector<RenderItemRecord>& commands)
{
		if (!sceneViewContextTintEnabled || sceneViewContextFocusedObjectIds.empty())
		{
			return;
		}

		// Prefab context mode keeps the opened prefab branch in normal material
		// color and gently washes every surrounding scene command toward white.
		// This runs only on the Scene View command list before submission.
		const glm::vec4 contextTint(1.0f, 1.0f, 1.0f, 0.25f);
		target.editorContextTint = contextTint;
		// Focus membership is editor state outside immutable scene visibility
		// evidence. Force compute-raster setup to rebuild when context tint is active.
		target.virtualGeometryVisibilitySetupSignature = 0u;
		for (RenderItemRecord& command : commands)
		{
			command.editorTint = sceneViewContextFocusedObjectIds.contains(command.objectId)
				? glm::vec4(0.0f)
				: contextTint;
		}
	}

// The caller owns each captured input through synchronous completion and admitted-child settlement.
std::shared_ptr<TerraEngine::Renderer::RenderFramePublication> RenderSystem::BeginFramePublication(
	const TerraEngine::Renderer::RenderFrameSnapshot& renderFrameSnapshot, const FrameCaptureRoots& roots,
	const TerraEngine::Renderer::Frame::RetainedRenderTopologyState& retainedRenderTopology,
	TerraEngine::Renderer::RenderDiagnosticsSummary& renderGraphDiagnostics)
{
	const auto snapshotRendererGeneration = roots.protectedRendererGeneration;
	const auto protectedBackendResourceGeneration = roots.protectedBackendResourceGeneration;
	const auto protectedSceneGeneration = roots.protectedSceneGeneration;
	const auto& gpuPresentation = roots.gpuPresentation;
		// Renderer recovery creates a new publication session.  Resetting before
		// building the candidate guarantees a pre-loss root is never paired with
		// post-recovery Vulkan resources.
		const std::uint64_t publicationSessionGeneration =
			std::max<std::uint64_t>(1u, snapshotRendererGeneration);
		if(renderFramePublicationStore.SessionGeneration()
			!= publicationSessionGeneration)
		{
			renderFramePublicationStore.ResetForSession(
				publicationSessionGeneration);
		}
		const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>
			previousPublication = renderFramePublicationStore.Load();
		auto publication = std::make_shared<TerraEngine::Renderer::RenderFramePublication>();
		publication->frameId = activeRenderFrameId;
		publication->referenceFrames.reserve(
			renderFrameSnapshot.viewRequests.size());
		for (const TerraEngine::Renderer::RenderFrameViewRequest& request :
			renderFrameSnapshot.viewRequests)
		{
			publication->referenceFrames.push_back(request.referenceFrame);
		}
		publication->rendererSessionGeneration = publicationSessionGeneration;
		publication->backendResourceGeneration = protectedBackendResourceGeneration;
		publication->sceneGeneration = protectedSceneGeneration;
		publication->waterPublication = renderFrameSnapshot.waterPublication;
		// Start from the last accepted render root. A rejected frame cannot
		// age or duplicate contact marks for the next candidate.
		if (previousPublication)
			publication->waterContactVisual = previousPublication->waterContactVisual;
		publication->waterVisibilityIdentityTable = renderFrameSnapshot.waterVisibilityIdentityTable;
		publication->animationPresentationGeneration = gpuPresentation != nullptr
			? gpuPresentation->presentationGeneration : 0u;
		publication->expectedPreviousGeneration = previousPublication != nullptr
			? previousPublication->generation : 0u;
		publication->generation = publication->expectedPreviousGeneration + 1u;
		renderGraphDiagnostics.publicationGeneration = publication->generation;
		renderGraphDiagnostics.rendererSessionGeneration = publicationSessionGeneration;
		const std::shared_ptr<const TerraEngine::Renderer::RenderPersistentTopologyRoot>
			allocatorTopology = retainedRenderTopology.slotAllocator.topology;
		if(allocatorTopology == nullptr
			|| allocatorTopology->rendererSessionGeneration != publicationSessionGeneration)
			throw std::runtime_error(
				"Renderer slot allocator has no topology root for the active session.");
		if(retainedPersistentTopologyRoot != nullptr)
		{
			const std::size_t sharedPageCount = std::min(
				retainedPersistentTopologyRoot->pages.size(), allocatorTopology->pages.size());
			for(std::size_t pageIndex = 0u; pageIndex < sharedPageCount; ++pageIndex)
			{
				if(retainedPersistentTopologyRoot->pages[pageIndex]
					== allocatorTopology->pages[pageIndex])
					++publication->receipt.reusedPersistentPages;
			}
		}
		retainedPersistentTopologyRoot = allocatorTopology;
		publication->persistent = allocatorTopology;

	return publication;
}

// The caller owns each captured input through synchronous completion and admitted-child settlement.
void RenderSystem::PrepareFrameBackendWork(const std::shared_ptr<TerraEngine::Renderer::RenderFramePublication>& publication,
	const FrameCaptureRoots& roots, std::shared_ptr<TerraEngine::Renderer::CpuAnimationDeformationPlan>& cpuDeformationPlan,
	TerraEngine::Renderer::DeformationBackendWorkPlan& selectedDeformation)
{
	const bool hasDenseAnimationPublication = roots.hasDenseAnimationTopologyCandidate;
	const auto denseAnimationOwnerCount = roots.denseAnimationOwnerCount;
	const auto& immutableGpuAnimationPlan = roots.immutableGpuAnimationPlan;
                TerraEngine::Renderer::AnimationBackendWorkPlan animationBackendWork;
		{
			TERRAENGINE_PROFILE_SCOPE("RenderSystem: Build Animation Backend Work",
				TerraEngine::Profiling::ProfilerModuleId::CpuEngine);
			animationBackendWork = hasDenseAnimationPublication
				? TerraEngine::Renderer::BuildDenseAnimationBackendWorkPlan(
					activeRenderFrameId, denseAnimationOwnerCount,
					immutableGpuAnimationPlan)
				: TerraEngine::Renderer::BuildAnimationBackendWorkPlan(
					activeRenderFrameId, *publication->dynamic,
					immutableGpuAnimationPlan);
		}
		if(cpuDeformationPlan != nullptr)
		{
			animationBackendWork.cpuOrFallbackAnimatorCount =
				cpuDeformationPlan->records.size();
			animationBackendWork.cpuDeformationPlan = std::move(cpuDeformationPlan);
		}
		const bool backendWorkValid = activeRenderFrameId != 0u
			&& animationBackendWork.frameId == activeRenderFrameId
			&& animationBackendWork.valid
			&& selectedDeformation.frameId == activeRenderFrameId
			&& selectedDeformation.valid
			&& (!selectedDeformation.immutablePlan
				|| selectedDeformation.immutablePlan->IsComplete());
		if(!backendWorkValid)
		{
			TERRAENGINE_LOG(LogLevel::Error,
				"Renderer rejected selected animation or deformation work for frame "
					<< activeRenderFrameId << ".");
		}
		auto backendWork = std::make_shared<
			TerraEngine::Renderer::RenderBackendWorkPublication>();
		backendWork->frameId = activeRenderFrameId;
		backendWork->animationWork = std::move(animationBackendWork);
		backendWork->deformationWork = std::move(selectedDeformation.immutablePlan);
		backendWork->valid = backendWorkValid;
		publication->backendWork = std::move(backendWork);
}

// The caller owns each captured input through synchronous completion and admitted-child settlement.
void RenderSystem::LowerFrameViewPublications(const std::shared_ptr<TerraEngine::Renderer::RenderFramePublication>& publication,
	std::vector<PreparedRenderSubmission>& preparedRenderSubmissions,
	const TerraEngine::Renderer::RenderFrameSnapshot& renderFrameSnapshot,
	std::vector<TerraEngine::Renderer::RenderPassNode>& renderGraphPasses)
{
		// Each Water view reads the same immutable scene publication and its own
		// frozen camera. Expensive Ocean topology can run alongside other view
		// preparation. The protected owner moves only complete results below.
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		const bool waterCpuTiming=TerraEngine::TestSupport::WaterPerformance::Enabled();
		WaterCpuPreparationInterval contactCpu;
#endif
		const auto& water = publication->waterPublication.current;
		const bool hasWater = water && !water->bodies.empty();
		// A source can be visible above dry terrain. Its geometry has no
		// Water Body patch or visibility index, but needs the same LOAD pass.
		const bool hasSourceEffects = TerraEngine::Water::HasWaterSourceRenderDemand(publication->waterPublication);
		const auto& actors = publication->waterPublication.actors;
		// Age and deduplicate the bounded marks once in the captured render
		// preparation, before independent camera jobs consume the immutable set.
		const auto priorContactVisual = std::move(publication->waterContactVisual);
		if (hasWater && (priorContactVisual || (actors && actors->contacts)))
		{
			try
			{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				if(waterCpuTiming){contactCpu.begin=std::chrono::steady_clock::now();contactCpu.attempted=true;}
#endif
				auto prepared = TerraEngine::Renderer::Vulkan::PrepareWaterContactVisualState(water, actors, priorContactVisual);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				if(waterCpuTiming){contactCpu.end=std::chrono::steady_clock::now();contactCpu.executed=true;}
#endif
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				// Report the actual detached result before a view or fence can
				// be mistaken for evidence that an optical mark was admitted.
				TerraEngine::TestSupport::WaterNativeTrace::Observe("water-contacts-visual-prepared", [&] {
					std::size_t marks = 0;
					if (actors && actors->contacts)
						for (const auto& row : actors->contacts->rows)
							marks += row.observedMarks.size();
					return nlohmann::json{{"frame", publication->frameId}, {"waterRevision", water->publicationRevision},
						{"waterEpoch", water->time.epoch}, {"waterTick", water->time.tick}, {"reason", std::uint32_t(prepared.reason)},
						{"incomingMarks", marks}, {"events", prepared.state ? prepared.state->events.size() : 0},
						{"unverifiedMarks", prepared.state ? prepared.state->unverifiedMarks : 0}};
				});
#endif
				if (prepared.reason == TerraEngine::Renderer::Vulkan::WaterContactVisualReason::Ready)
					publication->waterContactVisual = std::move(prepared.state);
			}
			catch (const std::bad_alloc&)
			{
				// Optional optical data can be dropped without losing the Water surface or the view.
			}
		}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if(waterCpuTiming)EmitWaterCpuPreparation(*publication,"SharedContactVisual",contactCpu,nullptr,{},priorContactVisual.get());
		std::vector<WaterCpuPreparationInterval> viewCpu;
		std::vector<glm::uvec2> viewCpuExtents;
		if(waterCpuTiming){viewCpu.resize(preparedRenderSubmissions.size());viewCpuExtents.resize(preparedRenderSubmissions.size());}
#endif
		const bool hasContactEffects = static_cast<bool>(publication->waterContactVisual);
		const bool needsOceanGeometry = hasWater && std::any_of(water->bodies.begin(), water->bodies.end(),
			[](const auto& body) { return body && body->enabled && body->outdoor && body->outdoor->ocean; });
		// Capture the accepted immutable root on this protected boundary only
		// when Ocean geometry needs it. Workers never read the mutable store.
		auto previousWaterPublication=needsOceanGeometry?renderFramePublicationStore.Load():std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>{};
		if(previousWaterPublication&&(previousWaterPublication->generation!=publication->expectedPreviousGeneration
			||previousWaterPublication->rendererSessionGeneration!=publication->rendererSessionGeneration
			||previousWaterPublication->backendResourceGeneration!=publication->backendResourceGeneration
			||previousWaterPublication->sceneGeneration!=publication->sceneGeneration
			||previousWaterPublication->frameId>=publication->frameId))previousWaterPublication.reset();
		std::vector<TerraEngine::Renderer::WaterPreparedView> waterViews;
		if (hasWater)
		{
			waterViews.resize(preparedRenderSubmissions.size());
			const auto viewCount = preparedRenderSubmissions.size();
			// Use the shared renderer task group to reserve completion records
			// before enqueueing. It joins all child views before moving outputs.
			// One view and inexpensive finite bodies stay on the current thread.
			TerraEngine::Renderer::Frame::RunRenderChunkedWork(viewCount,
				needsOceanGeometry ? viewCount : 1u, 2u, "Ocean view preparation",
				[&](std::size_t begin, std::size_t end) {
					for (auto slot = begin; slot < end; ++slot)
					{
						const auto& view = preparedRenderSubmissions[slot].presentation;
						const auto request = std::find_if(renderFrameSnapshot.viewRequests.begin(),
							renderFrameSnapshot.viewRequests.end(), [&](const auto& candidate) {
								return candidate.outputKind == view.output.kind
									&& candidate.viewType == view.output.diagnosticsView
									&& candidate.referenceFrame.MatchesGeneration(view.referenceFrame);
							});
						if (request == renderFrameSnapshot.viewRequests.end())
							continue;
						std::span<const TerraEngine::Renderer::WaterViewPatch> previousPatches;
						if(previousWaterPublication){
							const auto prior=std::find_if(previousWaterPublication->presentationInputs.begin(),previousWaterPublication->presentationInputs.end(),[&](const auto& old){
								const bool settingsMatch=bool(old.graphicsSettings)==bool(view.graphicsSettings)
									&&(!view.graphicsSettings||(old.graphicsSettings->lifecycle==view.graphicsSettings->lifecycle&&old.graphicsSettings->revision==view.graphicsSettings->revision));
								return old.output.kind==view.output.kind&&old.output.diagnosticsView==view.output.diagnosticsView
									&&old.output.outputId==view.output.outputId&&old.output.targetSize==view.output.targetSize
									&&old.graphicsCamera==view.graphicsCamera&&old.graphicsView==view.graphicsView&&settingsMatch
									&&TerraEngine::Renderer::CanReuseOceanGeometryReference(view.referenceFrame,old.referenceFrame)
									&&old.poseSequence==view.poseSequence&&old.cameraLocalPosition==view.cameraLocalPosition
									&&old.viewMatrix==view.viewMatrix&&old.projectionMatrix==view.projectionMatrix;
							});
							if(prior!=previousWaterPublication->presentationInputs.end())previousPatches=prior->waterPatches;
						}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
						if(waterCpuTiming){viewCpuExtents[slot]=request->targetSize;viewCpu[slot].begin=std::chrono::steady_clock::now();viewCpu[slot].attempted=true;}
#endif
						waterViews[slot] = TerraEngine::Renderer::PrepareWaterView(water, view.referenceFrame,
							view.projectionMatrix * view.viewMatrix, view.cameraLocalPosition, request->targetSize, previousPatches);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
						if(waterCpuTiming){viewCpu[slot].end=std::chrono::steady_clock::now();viewCpu[slot].executed=true;}
#endif
					}
				});
		}
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if(waterCpuTiming)for(std::size_t slot=0;slot<preparedRenderSubmissions.size();++slot)
			EmitWaterCpuPreparation(*publication,"WaterView",viewCpu[slot],&preparedRenderSubmissions[slot].presentation,viewCpuExtents[slot],nullptr,
				viewCpu[slot].executed?std::optional<std::uint32_t>(waterViews[slot].reusedOceanGeometries):std::nullopt);
#endif
		std::size_t waterSlot = 0;
		for(PreparedRenderSubmission& prepared : preparedRenderSubmissions)
		{
			const std::uint32_t viewIndex = static_cast<std::uint32_t>(publication->views.size());
			std::vector<TerraEngine::Renderer::RenderSubmissionRange> ranges =
				TerraEngine::Renderer::BuildRenderSubmissionRanges(
					prepared.selection, viewIndex);
			publication->submissionRanges.insert(publication->submissionRanges.end(),
				std::make_move_iterator(ranges.begin()),
				std::make_move_iterator(ranges.end()));
			if (hasWater)
			{
				auto& preparedWater = waterViews[waterSlot++];
				prepared.presentation.waterPatches = std::move(preparedWater.patches);
				prepared.presentation.waterVolume = std::move(preparedWater.volume);
			}
			publication->views.push_back(std::move(prepared.selection));
			publication->presentationInputs.push_back(std::move(prepared.presentation));
		}
		for (const auto& request : renderFrameSnapshot.viewRequests)
		{
			const auto settings = TerraEngine::Renderer::SelectGraphicsSettingsForView(renderFrameSnapshot, request);
			const auto processing = settings && settings->lifecycle == renderFrameSnapshot.graphicsSettingsLifecycle
				? TerraEngine::Renderer::BuildPostProcessGraphSettings(*settings)
				: TerraEngine::Renderer::PostProcessGraphSettings{};
			// Only this retained output/reference can commission a Water stage.
			const bool cameraEffectStaging = (hasSourceEffects || hasContactEffects) &&
				request.outputKind != RenderOutputKind::ValidationOnly &&
				(request.viewType == RenderViewType::Game || request.viewType == RenderViewType::Scene ||
					request.outputKind == RenderOutputKind::MainRuntimeView);
			const bool waterRequired = (hasWater || cameraEffectStaging) &&
				std::any_of(publication->presentationInputs.begin(), publication->presentationInputs.end(),
					[&](const auto& view) {
						return (view.RequiresWaterStaging() || cameraEffectStaging) && request.outputKind == view.output.kind &&
							request.viewType == view.output.diagnosticsView &&
							request.referenceFrame.MatchesGeneration(view.referenceFrame);
					});
			TerraEngine::Renderer::AppendPostProcessRenderPasses(renderGraphPasses, request, processing, waterRequired);
		}
		// Resource readiness crosses the backend boundary once as compact identities.
		// Per-view ranges resolve these shared rows by stable resource UUID instead of
		// retaining the worker-only snapshot's mesh, material, or texture vectors.
		std::vector<TerraEngine::Renderer::RenderResourcePreparationRecord>
			resourcePreparationRecords;
		resourcePreparationRecords.reserve(
			renderFrameSnapshot.meshes.size()
			+ renderFrameSnapshot.materials.size()
			+ renderFrameSnapshot.textures.size());
		const auto appendResourcePreparation = [&resourcePreparationRecords,
			&renderFrameSnapshot](
			const std::vector<TerraEngine::Renderer::RenderFrameResourceRecord>& records)
		{
			for(const TerraEngine::Renderer::RenderFrameResourceRecord& record : records)
			{
				if(record.resourceId == TerraEngine::EMPTY_UUID)
				{
					continue;
				}
				resourcePreparationRecords.push_back({
					record.resourceId,
					std::max<std::uint64_t>(1u, renderFrameSnapshot.resourceRevision),
					0u,
					record.resident,
					record.usingFallback});
			}
		};
		appendResourcePreparation(renderFrameSnapshot.meshes);
		appendResourcePreparation(renderFrameSnapshot.materials);
		appendResourcePreparation(renderFrameSnapshot.textures);
		publication->resourcePreparation =
			TerraEngine::Renderer::BuildRenderResourcePreparationTable(
				resourcePreparationRecords,
				std::max<std::uint64_t>(1u, renderFrameSnapshot.resourceRevision));
}

// The caller owns each captured input through synchronous completion and admitted-child settlement.
TerraEngine::Profiling::ProfilerFramePublicationEvidence RenderSystem::FinalizeFramePublication(
	std::shared_ptr<TerraEngine::Renderer::RenderFramePublication> publication,
	TerraEngine::Renderer::Vulkan::VulkanRendererPreparationSummary& rendererPreparationSummary,
	const std::vector<TerraEngine::Renderer::RenderPassNode>& renderGraphPasses,
	const TerraEngine::Renderer::BackendCapabilityProfile& backendCapabilities,
	const FrameCaptureRoots& roots, const FramePublicationTimings& timings)
{
	const auto publicationSessionGeneration = publication->rendererSessionGeneration;
	auto& rendererPreparationCache = lifetimeState->rendererPreparationCache;
	const auto& animationPresentationFrame = roots.animationPresentationFrame;
	const auto& backendPreparationStart = timings.backendPreparationStart;
	const auto& backendPreparationEnd = timings.backendPreparationEnd;
	const auto& publicationSealStart = timings.publicationSealStart;
	const auto& persistentPublicationEnd = timings.persistentPublicationEnd;
	const auto& dynamicPublicationEnd = timings.dynamicPublicationEnd;
	const auto& viewPublicationEnd = timings.viewPublicationEnd;
		// Read only the completed immutable roots. Each task writes its own light
		// list, and settlement precedes publication; no new scene flush is needed.
		std::vector<std::future<void>> shadowStreamFutures;
		TerraEngine::Tasks::ScopedTaskSettlement<void> shadowStreamSettlement(shadowStreamFutures);
		try
		{
			for (auto& presentation : publication->presentationInputs)
				for (auto& shadow : presentation.shadowDrawLists)
				{
					const auto seal = [&publication, &presentation, &shadow]() {
						shadow.instanceInputs = TerraEngine::Renderer::BuildShadowPreparedInstanceInputs(
							*publication, presentation, shadow);
					};
					if (presentation.efficiencyOptions.options.validationPreparation
						== TerraEngine::Renderer::RendererEfficiencyPreparation::Concurrent)
						shadowStreamSettlement.CreateAndEnqueue(ThreadPool::instance(), seal);
					else shadowStreamSettlement.RunInline(seal);
				}
			shadowStreamSettlement.GetAll();
		}
		catch (...)
		{
			shadowStreamSettlement.Wait();
			for (auto& presentation : publication->presentationInputs)
				for (auto& shadow : presentation.shadowDrawLists) shadow.instanceInputs.reset();
		}
		const TerraEngine::Renderer::SealedRenderFramePublication sealedPublication =
			TerraEngine::Renderer::SealRenderFramePublication(
				std::move(publication), publicationSessionGeneration);
		const std::shared_ptr<const TerraEngine::Renderer::RenderFramePublication>&
			sealedRoot = sealedPublication.Publication();
		const TerraEngine::Renderer::RenderPublicationReceipt publicationReceipt =
			renderFramePublicationStore.TryPublish(sealedPublication,
				publicationSessionGeneration);
		if(sealedRoot != nullptr && publicationReceipt.IsSuccess())
		{
			TERRAENGINE_PROFILE_SCOPE("RenderSystem: Prepare Backend Work Caches",
				TerraEngine::Profiling::ProfilerModuleId::CpuEngine);
			rendererPreparationSummary = rendererPreparationCache.BuildFramePreparation(
				*sealedRoot,
				renderGraphPasses,
				backendCapabilities,
				TerraEngine::Renderer::RenderDiagnosticsRequested());
		}
		const auto protectedPublicationEnd = std::chrono::steady_clock::now();
#if defined(TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION)
		// The protected backend owner can observe retained Water after its locks
		// are released. The renderer still emits separate admission and fence proof.
		if (sealedRoot && publicationReceipt.IsSuccess() && sealedRoot->waterPublication.current)
		{
			static const auto previewProbe = [] {
				std::string reason;
				return TerraEngine::TestSupport::WaterPreview::CreateOwnedPreviewProbe(reason);
			}();
			if (previewProbe)
				previewProbe->ObserveProtected(TerraEngine::Water::WaterSystem::Instance(), sealedRoot->frameId);
		}
#endif
		// Profiler evidence is copied only while recording is active. Missing
		// producers stay unavailable; successful and rejected publications both
		// retain their exact generation/outcome tuple for diagnosis.
		TerraEngine::Profiling::ProfilerFramePublicationEvidence evidence{};
		evidence.availabilityMask = 0x7fu;
		evidence.frameGeneration = sealedRoot != nullptr ? sealedRoot->generation : 0u;
		evidence.sceneGeneration = sealedRoot != nullptr ? sealedRoot->sceneGeneration : 0u;
		evidence.renderSessionGeneration = publicationSessionGeneration;
		evidence.topologyGeneration = sealedRoot != nullptr && sealedRoot->persistent != nullptr
			? sealedRoot->persistent->generation : 0u;
		evidence.dynamicGeneration = sealedRoot != nullptr && sealedRoot->dynamic != nullptr
			? sealedRoot->dynamic->generation : 0u;
		evidence.renderOutcome = static_cast<std::uint32_t>(
			publicationReceipt.outcome);
		evidence.rejectionReason = publicationReceipt.IsSuccess()
			? 0u : evidence.renderOutcome;
		evidence.persistentReuseCount = publicationReceipt.reusedPersistentPages;
		evidence.persistentRebuildCount = sealedRoot != nullptr && sealedRoot->persistent != nullptr
			? static_cast<std::uint32_t>(sealedRoot->persistent->pages.size()) - std::min<std::uint32_t>(
				publicationReceipt.reusedPersistentPages,
				static_cast<std::uint32_t>(sealedRoot->persistent->pages.size())) : 0u;
		evidence.dynamicRebuildCount = publicationReceipt.changedDynamicPages;
		evidence.dynamicReuseCount = sealedRoot != nullptr && sealedRoot->dynamic != nullptr
			? static_cast<std::uint32_t>(sealedRoot->dynamic->pages.size()) - std::min<std::uint32_t>(
				publicationReceipt.changedDynamicPages,
				static_cast<std::uint32_t>(sealedRoot->dynamic->pages.size())) : 0u;
		evidence.viewSelectionRebuildCount = sealedRoot != nullptr
			? static_cast<std::uint32_t>(sealedRoot->views.size()) : 0u;
		const auto elapsedNanoseconds = [](const auto begin, const auto end) {
			return static_cast<std::uint64_t>(std::max<std::int64_t>(0,
				std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count()));
		};
		evidence.disjointTimingNanoseconds[0] = elapsedNanoseconds(
			publicationSealStart, persistentPublicationEnd);
		evidence.disjointTimingNanoseconds[1] = elapsedNanoseconds(
			persistentPublicationEnd, dynamicPublicationEnd);
		evidence.disjointTimingNanoseconds[2] = elapsedNanoseconds(
			dynamicPublicationEnd, viewPublicationEnd);
		evidence.disjointTimingNanoseconds[4] = elapsedNanoseconds(
			viewPublicationEnd, protectedPublicationEnd);
		evidence.disjointTimingNanoseconds[5] = elapsedNanoseconds(
			backendPreparationStart, backendPreparationEnd);
		if(animationPresentationFrame != nullptr
			&& animationPresentationFrame->authority != nullptr)
		{
			const auto& authority = *animationPresentationFrame->authority;
			evidence.authorityGeneration = authority.authorityGeneration;
			evidence.presentationGeneration =
				animationPresentationFrame->presentationGeneration;
			evidence.animationOutcome = static_cast<std::uint32_t>(
				authority.receipt.outcome);
			evidence.authorityReuseCount = authority.receipt.reusedPages;
			evidence.authorityRebuildCount = authority.receipt.changedPages;
		}
		evidence.viewCount = sealedRoot != nullptr ? static_cast<std::uint32_t>(std::min<std::size_t>(
			sealedRoot->presentationInputs.size(),
			TerraEngine::Profiling::ProfilerFramePublicationEvidence::kMaximumViews)) : 0u;
		for(std::size_t index = 0u; index < evidence.viewCount; ++index)
		{
			const RenderOptimizationSummary& source =
				sealedRoot->presentationInputs[index].renderOptimization;
			auto& destination = evidence.views[index];
			destination.viewType = static_cast<std::uint32_t>(
				sealedRoot->views[index].viewType);
			destination.frameGeneration = sealedRoot->generation;
			destination.topologyGeneration = source.topologyGeneration;
			destination.viewGeneration = sealedRoot->views[index].generation;
			destination.rendererGeneration = source.rendererGeneration;
			destination.topologyBuildNanoseconds = source.topologyBuildNanoseconds;
			destination.dynamicMaterializationNanoseconds =
				source.dynamicMaterializationNanoseconds;
			destination.instanceStreamUploadNanoseconds =
				source.instanceStreamUploadNanoseconds;
			destination.groupedCommandRecordingNanoseconds =
				source.groupedCommandRecordingNanoseconds;
			destination.visibleInstanceCount = source.visibleInstanceCount;
			destination.groupedInstanceCount = source.groupedInstanceCount;
			destination.fallbackInstanceCount = source.fallbackInstanceCount;
			destination.groupedSubmissionCount = source.groupedSubmissionCount;
			destination.fallbackSubmissionCount = source.fallbackSubmissionCount;
			destination.avoidedSubmissionCount = source.avoidedSubmissionCount;
			destination.instanceStreamBytes = source.instanceStreamBytes;
			destination.instanceStreamCapacityBytes = source.instanceStreamCapacityBytes;
			destination.topologyReuseHits = source.topologyReuseHits;
			destination.topologyInvalidations = source.topologyInvalidations;
			destination.viewEvidenceReuseHits = source.viewEvidenceReuseHits;
			destination.viewEvidenceInvalidations = source.viewEvidenceInvalidations;
			destination.rejectedIncompleteKeyCount =
				source.rejectedIncompleteKeyCount;
			destination.rejectedUnsupportedVariantCount =
				source.rejectedUnsupportedVariantCount;
			destination.rejectedOutOfRangeCount = source.rejectedOutOfRangeCount;
			destination.rejectedStaleGenerationCount =
				source.rejectedStaleGenerationCount;
			destination.fallbackAllocationFailureCount =
				source.fallbackAllocationFailureCount;
			destination.fallbackRecoveryCount = source.fallbackRecoveryCount;
			destination.valid = source.valid != 0u;
		}

		if(!publicationReceipt.IsSuccess())
		{
			TERRAENGINE_LOG(LogLevel::Error,
				"Render frame publication was rejected for frame " << activeRenderFrameId
					<< ": " << publicationReceipt.DiagnosticText());
		}
	return evidence;
}

// Preserve original ordered view evidence and exact immutable publication identity.
void RenderSystem::OrderFramePreparedViews(TerraEngine::Renderer::RenderFrameSnapshot& renderFrameSnapshot,
	std::vector<PreparedRenderSubmission>& preparedRenderSubmissions)
{	if (renderFrameSnapshot.efficiencyFixtureIntent.controlsApplied && !renderFrameSnapshot.efficiencyFixtureIntent.viewOrder.empty())
	{
		std::vector<std::size_t> actualSlots;
		std::vector<TerraEngine::Renderer::RendererEfficiencyFixtureViewOrderEntry> actual;
		for (std::size_t index = 0; index < preparedRenderSubmissions.size(); ++index)
		{
			const auto& output = preparedRenderSubmissions[index].output;
			if (output.kind == RenderOutputKind::SceneView || output.kind == RenderOutputKind::GameView || output.kind == RenderOutputKind::MainRuntimeView)
			{ actualSlots.push_back(index); actual.push_back({output.diagnosticsView, output.outputId}); }
		}
		std::vector<std::size_t> order; std::string reason;
		if (TerraEngine::Renderer::ResolveRendererEfficiencyFixtureViewOrder(renderFrameSnapshot.efficiencyFixtureIntent, actual, order, reason))
		{
			// Move the actual presentation owners before sealing ranges and snapshot
			// slots. RHI iteration and vkQueueSubmit now consume this exact order.
			std::vector<PreparedRenderSubmission> reordered; reordered.reserve(preparedRenderSubmissions.size());
			for (const auto index : order) reordered.push_back(std::move(preparedRenderSubmissions[actualSlots[index]]));
			for (std::size_t index = 0; index < preparedRenderSubmissions.size(); ++index)
				if (std::find(actualSlots.begin(), actualSlots.end(), index) == actualSlots.end()) reordered.push_back(std::move(preparedRenderSubmissions[index]));
			preparedRenderSubmissions = std::move(reordered);
		}
		else { renderFrameSnapshot.efficiencyFixtureIntent.controlsApplied = false; renderFrameSnapshot.efficiencyFixtureIntent.controlReason = reason; }
	}
}

// Preserve original ordered view evidence and exact immutable publication identity.
void RenderSystem::PublishFrameAnimatedVisibility(const TerraEngine::Renderer::RenderFrameSnapshot& renderFrameSnapshot,
	std::span<const RenderableEntry> renderables, const std::vector<PreparedRenderSubmission>& preparedRenderSubmissions,
	std::vector<std::uint8_t>& visibleAnimatedRenderableFlags, std::uint64_t protectedSceneGeneration)
{	{
		TERRAENGINE_PROFILE_SCOPE("RenderSystem: Publish Animated Visibility",
			TerraEngine::Profiling::ProfilerModuleId::CpuEngine);
		TerraEngine::Renderer::AnimatedObjectVisibilitySnapshot visibility;
		visibility.frameId = activeRenderFrameId;
		visibility.sceneGeneration = protectedSceneGeneration;
		visibility.hasActiveView = !preparedRenderSubmissions.empty();
		visibility.valid = true;
		// Camera commands marked the canonical mask while their current animation
		// bindings were attached. Scan only shadow lists here so shadow-only casters
		// cannot freeze while avoiding a second scan of every camera command.
		for(const PreparedRenderSubmission& prepared : preparedRenderSubmissions)
		{
			for(const ShadowDrawList& shadow : prepared.presentation.shadowDrawLists)
			{
				for(const std::uint32_t ordinal : shadow.stableOrdinals)
				{
					if(ordinal >= renderFrameSnapshot.renderables.size()
						|| renderFrameSnapshot.renderables[ordinal].animationBinding.status
						!= TerraEngine::Renderer::AnimationRenderBindingStatus::Ready)
					{
						continue;
					}
					if(ordinal < visibleAnimatedRenderableFlags.size())
					{
						visibleAnimatedRenderableFlags[ordinal] = 1u;
					}
				}
			}
		}
		visibility.visibleObjectIds.reserve(renderables.size());
		for(std::size_t index = 0u; index < renderables.size(); ++index)
		{
			if(visibleAnimatedRenderableFlags[index] != 0u)
			{
				visibility.visibleObjectIds.push_back(renderables[index].objectId);
			}
		}
		visibility.canonicalUnique = true;
		TerraEngine::Renderer::PublishAnimatedObjectVisibilitySnapshot(
			std::move(visibility));
	}
}

// Preserve original ordered view evidence and exact immutable publication identity.
RenderSystem::FrameViewObservations RenderSystem::ObserveFrameViewOutputs(
	const TerraEngine::Renderer::RenderFrameSnapshot& renderFrameSnapshot,
	const std::vector<PreparedRenderSubmission>& preparedRenderSubmissions, std::uint64_t snapshotRendererGeneration)
{
	FrameViewObservations result;
	auto& completedSceneVisibilityRecords = result.completedSceneVisibilityRecords;
	auto& completedGameVisibilityRecords = result.completedGameVisibilityRecords;
	auto& completedSceneCaptureVisibilityRecords = result.completedSceneCaptureVisibilityRecords;
	auto& completedGameCaptureVisibilityRecords = result.completedGameCaptureVisibilityRecords;
	auto& completedSceneCaptureIdentitySnapshot = result.completedSceneCaptureIdentitySnapshot;
	auto& completedGameCaptureIdentitySnapshot = result.completedGameCaptureIdentitySnapshot;
	auto& sceneCaptureProcessed = result.sceneCaptureProcessed;
	auto& gameCaptureProcessed = result.gameCaptureProcessed;
	for(const PreparedRenderSubmission& prepared : preparedRenderSubmissions)
	{
		if(prepared.output.kind == RenderOutputKind::SceneView)
		{
			completedSceneVisibilityRecords.assign(
				prepared.presentation.VirtualGeometryPackets().begin(),
				prepared.presentation.VirtualGeometryPackets().end());
		}
		else if(prepared.output.kind == RenderOutputKind::GameView
			|| prepared.output.kind == RenderOutputKind::MainRuntimeView)
		{
			completedGameVisibilityRecords.assign(
				prepared.presentation.VirtualGeometryPackets().begin(),
				prepared.presentation.VirtualGeometryPackets().end());
		}
		else if(prepared.output.kind == RenderOutputKind::OffscreenTexture)
		{
			if(prepared.output.diagnosticsView == RenderViewType::Scene) {
				completedSceneCaptureVisibilityRecords.assign(
					prepared.presentation.VirtualGeometryPackets().begin(),
					prepared.presentation.VirtualGeometryPackets().end());
				completedSceneCaptureIdentitySnapshot.frameId =
					prepared.selection.generation;
				completedSceneCaptureIdentitySnapshot.rendererGeneration = snapshotRendererGeneration;
				completedSceneCaptureIdentitySnapshot.outputId = prepared.output.outputId;
				completedSceneCaptureIdentitySnapshot.originGeneration =
					prepared.presentation.referenceFrame.originGeneration;
				completedSceneCaptureIdentitySnapshot.spatialGeneration =
					prepared.presentation.referenceFrame.spatialGeneration;
				completedSceneCaptureIdentitySnapshot.residencyGeneration =
					prepared.presentation.referenceFrame.residencyGeneration;
				completedSceneCaptureIdentitySnapshot.table =
					renderFrameSnapshot.conventionalVisibilityIdentityTable;
				completedSceneCaptureIdentitySnapshot.waterTable = renderFrameSnapshot.waterVisibilityIdentityTable;
				sceneCaptureProcessed = true;
			}
			else
			{
				completedGameCaptureVisibilityRecords.assign(
					prepared.presentation.VirtualGeometryPackets().begin(),
					prepared.presentation.VirtualGeometryPackets().end());
				completedGameCaptureIdentitySnapshot.frameId =
					prepared.selection.generation;
				completedGameCaptureIdentitySnapshot.rendererGeneration = snapshotRendererGeneration;
				completedGameCaptureIdentitySnapshot.outputId = prepared.output.outputId;
				completedGameCaptureIdentitySnapshot.originGeneration =
					prepared.presentation.referenceFrame.originGeneration;
				completedGameCaptureIdentitySnapshot.spatialGeneration =
					prepared.presentation.referenceFrame.spatialGeneration;
				completedGameCaptureIdentitySnapshot.residencyGeneration =
					prepared.presentation.referenceFrame.residencyGeneration;
				completedGameCaptureIdentitySnapshot.table =
					renderFrameSnapshot.conventionalVisibilityIdentityTable;
				completedGameCaptureIdentitySnapshot.waterTable = renderFrameSnapshot.waterVisibilityIdentityTable;
				gameCaptureProcessed = true;
			}
		}
	}

	return result;
}

// Seal the all-view backend envelope only after every per-view coverage authority exists.
void RenderSystem::PrepareFrameVirtualGeometryEnvelope(
	const TerraEngine::Renderer::RenderFrameSnapshot& renderFrameSnapshot,
	const std::vector<PreparedRenderSubmission>& preparedRenderSubmissions,
	const TerraEngine::Renderer::BackendCapabilityProfile& backendCapabilities,
	std::uint64_t snapshotRendererGeneration,
	const std::vector<TerraEngine::Renderer::VirtualGeometryAuthoritativeCounterReadback>& completedVirtualGeometryCounters,
	TerraEngine::Renderer::RenderDiagnosticsSummary& renderGraphDiagnostics)
{	// Seal one immutable virtual-geometry envelope only after every view has
	// produced its own visibility packet list. The oracle normalizes this union
	// into bounded IDs; it does not replace the per-view CPU cut that remains the
	// coverage authority until Vulkan reports completed device-stage evidence.
	const TerraEngine::Renderer::VirtualGeometryBackendSelection backendSelection =
		TerraEngine::Renderer::SelectVirtualGeometryBackend(backendCapabilities);
	const bool hasVirtualGeometryRoute = std::any_of(
		renderFrameSnapshot.renderables.begin(),
		renderFrameSnapshot.renderables.end(),
		[](const TerraEngine::Renderer::RenderFrameRenderableRecord& renderable) {
			return renderable.geometryRouteDecision.selected
					== TerraEngine::Renderer::GeometryRoute::VirtualGeometryHardware
				|| renderable.geometryRouteDecision.selected
					== TerraEngine::Renderer::GeometryRoute::VirtualGeometryCompute;
		});
	if(backendSelection.deviceAuthoredWorkAvailable && hasVirtualGeometryRoute)
	{
		std::vector<TerraEngine::Renderer::VirtualGeometryOracleNode> oracleNodes;
		for(const PreparedRenderSubmission &prepared : preparedRenderSubmissions)
		{
			for(const GpuVirtualGeometryPacketRecord& packet
				: prepared.presentation.VirtualGeometryPackets())
			{
				TerraEngine::Renderer::VirtualGeometryOracleNode node{};
				// Packet identity is local to a view, so the sealed all-view envelope
				// uses an ordinal value. Its deterministic order follows the immutable
				// prepared-submission sequence, while packet metadata remains view-owned.
				node.id = static_cast<std::uint64_t>(oracleNodes.size()) + 1u;
				node.resident = packet.meshletCount != 0u
					&& (packet.flags & kVirtualGeometryFlagFailOpen) == 0u;
				node.error = 1.0f;
				oracleNodes.push_back(node);
			}
		}
		if(!oracleNodes.empty())
		{
			const std::uint32_t boundedCapacity = std::min<std::uint32_t>(
				backendSelection.commandCapacity,
				static_cast<std::uint32_t>(std::min<std::size_t>(
					oracleNodes.size(), std::numeric_limits<std::uint32_t>::max())));
			const TerraEngine::Renderer::VirtualGeometrySelectionResult oracleSelection =
				TerraEngine::Renderer::SelectVirtualGeometryOracle(
					oracleNodes, 0.0f, boundedCapacity);
			TerraEngine::Renderer::VirtualGeometryGpuPlanOptions planOptions{};
			planOptions.packetCapacity = boundedCapacity;
			planOptions.frameId = activeRenderFrameId;
			planOptions.generation = snapshotRendererGeneration;
			planOptions.generatedWorkKind = backendSelection.generatedWorkKind;
			planOptions.usesIndirectCount =
				backendCapabilities.virtualGeometryGeneratedWork.supportsIndirectCount;
			auto immutableVirtualGeometryPlan = std::make_shared<const TerraEngine::Renderer::VirtualGeometryGpuPlan>(
				TerraEngine::Renderer::BuildVirtualGeometryGpuPlan(
					oracleSelection, planOptions));
			if(immutableVirtualGeometryPlan->IsComplete())
			{
				// Existing Vulkan implementations may return no counter rows. In that
				// case the replay remains pending rather than inventing an authoritative
				// value from prepared CPU packet counts.
				latestVirtualGeometryReplayArtifacts =
					virtualGeometryReplayReadbacks.PublishAuthoritative(
						completedVirtualGeometryCounters);
				virtualGeometryReplayReadbacks.EnqueuePending(*immutableVirtualGeometryPlan);
			}
			else
			{
				renderGraphDiagnostics.backendFallbacks.push_back(
					"Virtual-geometry immutable device-work envelope was invalid; CPU oracle coverage remains authoritative.");
			}
		}
	}
	else if(!hasVirtualGeometryRoute)
	{
		// A direct-only frame intentionally has no VG backend envelope. Normal
		// resource uploads and conventional mesh-task draws continue separately.
		renderGraphDiagnostics.degradedWork.push_back(
			"Virtual-geometry feedback, decode, residency, compaction, and executor stages were suppressed for direct meshlet routes.");
	}
	else if(!backendSelection.fallbackReason.empty())
	{
		if(TerraEngine::Renderer::RenderDiagnosticsRequested())
		{
			renderGraphDiagnostics.backendFallbacks.push_back(backendSelection.fallbackReason);
		}
	}
}
