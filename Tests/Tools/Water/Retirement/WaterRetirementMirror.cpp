#include "WaterRetirementMirror.h"
#include "Core/ViewportTextureRegistry.h"
#include "Window/WindowSystem.h"
#include <iostream>
#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <thread>

namespace TerraEngine::TestSupport::WaterRetirement
{
	namespace
	{
		using Registry = Editor::ViewportTextureRegistry;
		using Kind = Editor::ViewportTextureKind;
		void Need(bool condition, const char* message)
		{
			if (!condition) throw std::runtime_error(message);
		}
		void Render(VulkanContext& context,
			const std::shared_ptr<const Renderer::RenderFramePublication>& publication, std::uint32_t index)
		{
			context.BeginFrame();
			Need(context.ConsumeRenderFramePublication(publication), "Actual sealed Water publication was rejected.");
			context.RenderFrame(publication, index);
			context.EndFrame();
		}
		bool Refresh(VulkanContext& context, Registry& registry, const VulkanContext::EditorHandles& handles)
		{
			const auto progress = context.GetEditorSubmissionProgress();
			return registry.Refresh(Kind::Scene, handles.sceneImageView, handles.sceneSampler,
				handles.sceneImageGeneration, progress.lastSubmittedSerial, [&](void* view, void*) -> void*
				{
					void* result = nullptr;
					context.RunWithQueueAccess([&]
					{
						result = reinterpret_cast<void*>(ImGui_ImplVulkan_AddTexture(
							reinterpret_cast<VkImageView>(view), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
					});
					return result;
				});
		}
		std::uint64_t Present(VulkanContext& context, Registry& registry, void* descriptor)
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			for (;;)
			{
				bool sampled = false, prepared = false, recorded = false;
				glfwPollEvents();
				auto* window = static_cast<GLFWwindow*>(WindowSystem::Instance().GetNativeHandle());
				int width = 0, height = 0;
				Need(window != nullptr, "Native editor window is missing.");
				glfwGetFramebufferSize(window, &width, &height);
				Need(width > 0 && height > 0 && !glfwWindowShouldClose(window), "Native editor framebuffer is not drawable.");
				const auto before = context.GetEditorSubmissionProgress();
				const auto result = context.PresentEditor([&]
				{
					prepared = true;
					ImGui_ImplVulkan_NewFrame();
					ImGui_ImplGlfw_NewFrame();
					ImGui::NewFrame();
					if (descriptor)
					{
						ImGui::SetNextWindowPos({8, 8}, ImGuiCond_Always);
						ImGui::SetNextWindowSize({200, 140}, ImGuiCond_Always);
						ImGui::Begin("Water source lease", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration);
						ImGui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(descriptor)), {160, 100});
						ImGui::End();
					}
					ImGui::Render();
					registry.BeginDrawDataUsage();
					if (const auto* data = ImGui::GetDrawData())
						for (int list = 0; list < data->CmdLists.Size; ++list)
							for (const auto& command : data->CmdLists[list]->CmdBuffer)
							{
								void* texture = reinterpret_cast<void*>(command.GetTexID());
								registry.MarkDrawDataUse(texture);
								sampled |= texture == descriptor && command.ElemCount
									&& command.ClipRect.z > command.ClipRect.x && command.ClipRect.w > command.ClipRect.y;
							}
				}, [&](void* command)
				{
					recorded = true;
					ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), reinterpret_cast<VkCommandBuffer>(command));
				});
				const auto after = context.GetEditorSubmissionProgress();
				const std::string facts = "outcome=" + std::to_string(static_cast<unsigned>(result.outcome))
					+ " stage=" + std::to_string(static_cast<unsigned>(result.stage))
					+ " native=" + std::to_string(result.nativeResult) + " serial=" + std::to_string(result.submissionSerial)
					+ " wsiEnqueued=" + std::to_string(result.wsiEnqueued) + " prepared=" + std::to_string(prepared)
					+ " recorded=" + std::to_string(recorded) + " sampled=" + std::to_string(sampled)
					+ " framebuffer=" + std::to_string(width) + "x" + std::to_string(height)
					+ " visible=" + std::to_string(glfwGetWindowAttrib(window, GLFW_VISIBLE))
					+ " focused=" + std::to_string(glfwGetWindowAttrib(window, GLFW_FOCUSED));
				std::cerr << "WATER_RETIREMENT_UI " << facts << '\n';
				// The production one-millisecond acquire timeout intentionally admits no
				// UI work. Continue only that exact no-submit case, without re-recording
				// the Water view or donating draw proof from the failed attempt.
				const bool acquireSkip = result.outcome == Renderer::Vulkan::EditorPresentOutcome::Skipped
					&& result.stage == Renderer::Vulkan::EditorUiFrameStage::AcquireImage
					&& (result.nativeResult == VK_TIMEOUT || result.nativeResult == VK_NOT_READY)
					&& !result.submissionSerial && !result.acquiredImage && !result.wsiEnqueued && !prepared && !recorded
					&& after.lastSubmittedSerial == before.lastSubmittedSerial && !after.deviceLost
					&& before.presentationGeneration == after.presentationGeneration;
				if (acquireSkip && std::chrono::steady_clock::now() < deadline)
				{
					registry.AbandonDrawDataUsage();
					glfwWaitEventsTimeout(1.0 / 60.0);
					continue;
				}
				// Recreation after an actual successful present retains its exact serial.
				const bool submittedOutcome = result.outcome == Renderer::Vulkan::EditorPresentOutcome::Submitted
					|| result.outcome == Renderer::Vulkan::EditorPresentOutcome::RecreationRequested;
				if (!submittedOutcome || !result.submissionSerial || !result.wsiEnqueued || !prepared || !recorded
					|| result.submissionSerial <= before.lastSubmittedSerial || after.lastSubmittedSerial != result.submissionSerial || after.deviceLost)
				{
					registry.AbandonDrawDataUsage();
					throw std::runtime_error("Real editor descriptor draw was not submitted/presented: " + facts);
				}
				registry.CommitDrawDataUsage(result.submissionSerial);
				Need(!descriptor || sampled, "The real ImGui draw list did not sample the Water-produced source descriptor.");
				return result.submissionSerial;
			}
		}
		void CompleteUi(VulkanContext& context, Registry& registry, std::uint64_t serial)
		{
			// No old-image draw is repeated here: its last use remains a fixed serial.
			for (unsigned attempt = 0; attempt < 8; ++attempt)
			{
				if (context.GetEditorSubmissionProgress().completedSerial >= serial) return;
				// PresentEditor waits its slot but only BeginFrame publishes that
				// exact fence's editor completion serial. Use the normal boundary
				// without a view draw; it never polls the separate readback lifecycle.
				context.BeginFrame();
				context.EndFrame();
				const auto progress = context.GetEditorSubmissionProgress();
				std::cerr << "WATER_RETIREMENT_UI_COMPLETION required=" << serial
					<< " completed=" << progress.completedSerial
					<< " lastSubmitted=" << progress.lastSubmittedSerial << '\n';
				if (progress.completedSerial >= serial) return;
				Present(context, registry, nullptr);
			}
			throw std::runtime_error("Actual editor fence progress did not complete the descriptor use.");
		}
		OffscreenRow Old(const Snapshot& snapshot, VkImage image, std::uint64_t generation)
		{
			const auto found = std::find_if(snapshot.offscreen.begin(), snapshot.offscreen.end(), [&](const auto& row)
			{
				return row.image == image && row.generation == generation;
			});
			Need(found != snapshot.offscreen.end(), "Exact retired Water-produced offscreen generation disappeared while held.");
			return *found;
		}
	}
	MirrorReport Run(VulkanContext& context,
		std::shared_ptr<const Renderer::RenderFramePublication> source, std::uint32_t sourceIndex,
		std::shared_ptr<const Renderer::RenderFramePublication> replacement, std::uint32_t replacementIndex,
		std::string operationId, ReleaseOrder order)
	{
		Need(ImGui::GetCurrentContext() && ImGui::GetIO().BackendRendererUserData && ImGui::GetIO().BackendPlatformUserData,
			"Host must initialize the actual bundled ImGui GLFW/Vulkan backends.");
		Need(source && replacement && sourceIndex < source->presentationInputs.size()
			&& replacementIndex < replacement->presentationInputs.size(), "Missing actual sealed native Water views.");
		const auto& a = source->presentationInputs[sourceIndex];
		const auto& b = replacement->presentationInputs[replacementIndex];
		Need(a.output.kind == RenderOutputKind::SceneView && b.output.kind == a.output.kind
			&& a.output.outputId == b.output.outputId && !a.waterPatches.empty() && !b.waterPatches.empty()
			&& a.output.targetSize != b.output.targetSize && source->waterPublication.current
			&& replacement->waterPublication.current == source->waterPublication.current,
			"Fixture requires actual same-owner Water Scene A/B with different physical extents.");
		Registry registry;
		MirrorReport report;
		Render(context, source, sourceIndex);
		VulkanContext::EditorHandles original;
		context.GetEditorHandles(original);
		Need(Refresh(context, registry, original), "Actual editor texture descriptor allocation failed.");
		void* originalDescriptor = registry.ActiveDescriptor(Kind::Scene);
		const auto sampled = Present(context, registry, originalDescriptor);
		CompleteUi(context, registry, sampled);
		const auto stamp = context.GetSceneViewContentStamp(original.sceneImageView, original.sceneImageGeneration);
		Need(stamp && stamp->frameId == source->frameId && a.graphicsView
			&& stamp->viewLifetimeGeneration == a.graphicsView->lifetimeGeneration
			&& stamp->outputKind == static_cast<std::uint32_t>(a.output.kind)
			&& stamp->viewType == static_cast<std::uint32_t>(a.output.diagnosticsView)
			&& stamp->outputId == a.output.outputId && stamp->targetGeneration == original.sceneImageGeneration
			&& stamp->rendererSessionGeneration == source->rendererSessionGeneration
			&& stamp->backendResourceGeneration == source->backendResourceGeneration
			&& stamp->outputWidth == a.output.targetSize.x && stamp->outputHeight == a.output.targetSize.y,
			"Editor descriptor does not contain the exact accepted Water frame/view/target.");
		report.initial = Read(context);
		report.oldSourceGeneration = original.sceneImageGeneration;
		report.sampledEditorSerial = sampled;
		const auto water = std::find_if(report.initial.waterTargets.begin(), report.initial.waterTargets.end(), [&](const auto& row)
		{
			return row.borrowedOffscreenImage == report.initial.sceneImage && row.acceptedFrameId == source->frameId
				&& row.acceptedSourceGeneration == original.sceneImageGeneration;
		});
		Need(water != report.initial.waterTargets.end(), "No real accepted native Water upload owns the sampled source generation.");
		report.actualWaterSource = *water;
		Need(context.ArmReadbackLifetimeGate(operationId), "Actual Testing timeline readback gate is unavailable.");
		struct GateOwner
		{
			VulkanContext& context;
			~GateOwner() { context.ReleaseReadbackLifetimeGate(); }
		} gate{context};
		Renderer::RenderCaptureRequest request;
		request.requestId = operationId;
		request.sourceKind = Renderer::RenderCaptureSourceKind::GameView;
		request.viewType = RenderViewType::Scene;
		request.imageStage = Renderer::RenderCaptureImageStage::Composited;
		request.targetSize = a.output.targetSize;
		request.submittedFrameId = source->frameId;
		request.timeoutMs = 20;
		request.allowBackendFallback = false;
		const auto admitted = context.ReadbackCapture(request);
		Need(admitted.ok && admitted.pendingAsync && admitted.backendReadback, "Actual Water source readback was not accepted.");
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while (std::chrono::steady_clock::now() < deadline)
		{
			context.PollCaptureReadbacks();
			report.blockedReadback = context.GetReadbackLifetimeValidationSnapshot();
			if (report.blockedReadback.clientState == Renderer::Vulkan::ReadbackClientState::TerminalPublished) break;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		Need(report.blockedReadback.submitAccepted && report.blockedReadback.sourceImageBlocked
			&& !report.blockedReadback.hostReleased && report.blockedReadback.lastFenceResult == VK_NOT_READY
			&& report.blockedReadback.clientState == Renderer::Vulkan::ReadbackClientState::TerminalPublished
			&& report.blockedReadback.terminalDeliveries == 1
			&& report.blockedReadback.nativeState == Renderer::Vulkan::ReadbackNativeState::Submitted,
			"Real unsignaled GPU readback hold was not observed.");
		// Release BEFORE resize: allocating replacement images submits immediate
		// transitions and waits their fence on this same graphics queue. Keeping
		// the earlier transfer gated would deadlock. Do not poll readbacks here.
		Need(context.ReleaseReadbackLifetimeGate(), "Actual timeline semaphore host signal failed.");
		Render(context, replacement, replacementIndex);
		const auto finalOldUse = Present(context, registry, registry.ActiveDescriptor(Kind::Scene));
		report.finalOldImageUseSerial = finalOldUse;
		CompleteUi(context, registry, finalOldUse);
		// Execute the ordinary completion/drain boundary without another view
		// draw or readback poll. This releases completed private Water targets so
		// they cannot mask the two independent borrowed-offscreen holders.
		context.BeginFrame();
		context.EndFrame();
		Present(context, registry, nullptr);
		report.bothHeld = Read(context);
		const auto both = Old(report.bothHeld, report.initial.sceneImage, report.oldSourceGeneration);
		Need(both.editorHeld && both.colorReadbackHeld && !both.identityReadbackHeld && !both.serialHeld && !both.postProcessOwnersPresent,
			"Exact old source did not independently retain both editor and native readback ownership.");
		const auto outstanding = std::find_if(report.bothHeld.readbacks.begin(), report.bothHeld.readbacks.end(), [&](const auto& row)
		{
			return row.operationId == operationId && row.sourceImage == report.initial.sceneImage;
		});
		Need(outstanding != report.bothHeld.readbacks.end() && outstanding->observedFenceResult == VK_SUCCESS
			&& outstanding->sourceHeld && outstanding->nativeState == Renderer::Vulkan::ReadbackNativeState::Submitted,
			"Expected actual signaled-but-unpolled native readback lifecycle hold.");
		VulkanContext::EditorHandles next;
		context.GetEditorHandles(next);
		report.replacementSourceGeneration = next.sceneImageGeneration;
		Need(next.sceneImageGeneration == both.replacementGeneration && next.sceneImageGeneration != original.sceneImageGeneration,
			"Replacement generation was guessed or aliased to the retired source.");
		const auto releaseEditor = [&]
		{
			Need(Refresh(context, registry, next), "Actual replacement editor texture registration failed.");
			const auto retiredDescriptor = registry.FindDescriptor(originalDescriptor);
			Need(retiredDescriptor.has_value(), "Actual retired descriptor lease is missing.");
			report.descriptorRetireAfterSerial = retiredDescriptor->retireAfterSerial;
			CompleteUi(context, registry, retiredDescriptor->retireAfterSerial);
			context.AcknowledgeViewportTextureGeneration(VulkanContext::ViewType::Scene, next.sceneImageGeneration, retiredDescriptor->retireAfterSerial);
			const auto released = registry.ReleaseCompleted(context.GetEditorSubmissionProgress().completedSerial,
				[&](void* descriptor) { return context.FreeEditorDescriptorSet(descriptor); });
			Need(released == 1, "Exact completed old editor descriptor was not genuinely freed.");
		};
		if (order == ReleaseOrder::EditorFirst) releaseEditor();
		else context.PollCaptureReadbacks();
		report.independentHeld = Read(context);
		const auto independent = Old(report.independentHeld, report.initial.sceneImage, report.oldSourceGeneration);
		Need(!independent.serialHeld && !independent.postProcessOwnersPresent && !independent.identityReadbackHeld
			&& (order == ReleaseOrder::EditorFirst
				? (!independent.editorHeld && independent.colorReadbackHeld)
				: (independent.editorHeld && !independent.colorReadbackHeld)),
			"The selected independent real owner did not prevent early source retirement.");
		if (order == ReleaseOrder::EditorFirst) context.PollCaptureReadbacks();
		else releaseEditor();
		context.AcknowledgeViewportTextureGeneration(VulkanContext::ViewType::Scene, next.sceneImageGeneration, finalOldUse);
		report.retired = Read(context);
		Need(std::none_of(report.retired.offscreen.begin(), report.retired.offscreen.end(), [&](const auto& row)
		{
			return row.image == report.initial.sceneImage && row.generation == report.oldSourceGeneration;
		}), "Old source survived after all actual holders retired.");
		report.retiredReadback = context.GetReadbackLifetimeValidationSnapshot();
		Need(report.retiredReadback.nativeState == Renderer::Vulkan::ReadbackNativeState::Retired
			&& report.retiredReadback.sourceImageDestroyObserved && !report.retiredReadback.sourceImageDestroyedBeforeRetirement
			&& report.retiredReadback.terminalDeliveries == 1
			&& report.retiredReadback.validationErrorsBefore == 0 && report.retiredReadback.validationErrorsAfter == 0,
			"Source destruction/readback retirement ordering or exactly-once delivery was not proven.");
		std::uint64_t nativeRetiredSequence = 0, sourceDestroyedSequence = 0;
		Need(!report.retiredReadback.eventLogOverflow
			&& report.retiredReadback.eventCount <= report.retiredReadback.events.size(),
			"Native readback event evidence overflowed its bounded owner.");
		for (std::uint32_t index = 0; index < report.retiredReadback.eventCount; ++index)
		{
			const auto& event = report.retiredReadback.events[index];
			if (event.kind == Renderer::Vulkan::ReadbackValidationEventKind::NativeRetired)
				nativeRetiredSequence = event.sequence;
			if (event.kind == Renderer::Vulkan::ReadbackValidationEventKind::SourceImageDestroyed)
				sourceDestroyedSequence = event.sequence;
		}
		Need(nativeRetiredSequence && sourceDestroyedSequence > nativeRetiredSequence
			&& !report.retiredReadback.eventLogOverflow,
			"Actual native event order does not place source destruction after readback retirement.");
		registry.Shutdown(false, [&](void* descriptor) { return context.FreeEditorDescriptorSet(descriptor); });
		return report;
	}
}
