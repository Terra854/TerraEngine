#include "GameViewTemporalReplayCoordinator.h"
#include "Components/CameraComponent.h"
#include "Core/Logger/Logger.h"
#include "Core/Object/ObjectManager.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include "Renderer/RenderSystem.h"
#include "Window/GLFW/GlfwWindowBackend.h"
#include "Window/WindowSystem.h"
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>

namespace TerraEngine::TestSupport
{
	namespace
	{
		using namespace Renderer::GraphicsSettings;
		using Clock = std::chrono::steady_clock;
		struct ReplayCoordinator
		{
			std::mutex mutex;
			std::unique_ptr<GameViewTemporalReplayProtocol> protocol;
			std::optional<GameViewTemporalReplayProtocolStep> step;
			std::optional<GameViewTemporalReplayPoseReceipt> receipt;
			std::shared_ptr<const GraphicsSettingsSnapshot> canonicalSettings;
			std::shared_ptr<const GraphicsSettingsSnapshot> currentCanonicalSettings;
			bool requalifying = false;
			std::shared_ptr<const GameViewTemporalReplayFrame> frame;
			std::uint64_t completed = 0;
			// Resize can retire the registered view before the next Game raster.
			// Retain only its genuinely completed camera owner, never its view proof.
			std::optional<GraphicsCameraTarget> lastCompletedCamera;
			GraphicsLifecycleStamp lastCompletedLifecycle;
			Scene::WorldPosition lastCompletedEye;
			glm::uvec2 lastCompletedExtent{};
			std::string lastCompletedSequence;
			std::uint32_t lastCompletedSample=0;
			Clock::time_point nextPoll{};
			std::string lastFailure;
			void Report(const std::string& reason)
			{
				if(reason.empty() || reason == lastFailure) return;
				lastFailure = reason;
				TERRAENGINE_LOG(LogLevel::Debug, "Game View replay: " << reason);
			}
		};
		ReplayCoordinator& Owner()
		{
			static ReplayCoordinator owner;
			return owner;
		}
		std::optional<GraphicsCameraTarget> ResolveCamera(bool editor, RenderSystem& renderer,const ReplayCoordinator& replay)
		{
			if(editor)
			{
				const auto preview = renderer.ReadGameViewGraphicsSettings();
				if(preview && preview->target && preview->target->camera) return preview->target->camera;
			}
			// The ordinary exported replay fixture has exactly one live registered
			// camera. An ambiguous camera list cannot authorize its output.
			std::optional<GraphicsCameraTarget> camera;
			for(const auto object : ObjectManager::instance().getObjectsWithComponents<CameraComponent>())
			{
			const auto target = renderer.ResolveGraphicsSettingsCameraTarget(object.entityValue);
				if(!target || !target->camera) continue;
				if(camera) return {};
				camera = target->camera;
			}
			if(camera) return camera;
			if(!replay.lastCompletedCamera) return {};
			const auto lifecycle=renderer.GetGraphicsSettingsLifecycleSnapshot();
			if(lifecycle.projectGeneration!=replay.lastCompletedLifecycle.projectGeneration
				|| lifecycle.playSessionGeneration!=replay.lastCompletedLifecycle.playSessionGeneration
				|| lifecycle.rendererSessionGeneration!=replay.lastCompletedLifecycle.rendererSessionGeneration) return {};
			auto& objects=ObjectManager::instance();const auto& retained=*replay.lastCompletedCamera;
			const auto object=objects.getObject(retained.cameraId);
			if(!object || objects.GetSceneGeneration()!=retained.sceneGeneration
				|| objects.getObjectLifetimeGeneration(*object)!=retained.objectLifetimeGeneration
				|| objects.getObjectComponentGeneration(*object)!=retained.componentGeneration
				|| objects.getObjectBindingGeneration(*object)!=retained.bindingGeneration
				|| !objects.isObjectActiveInHierarchy(*object)) return {};
			const auto* component=objects.GetComponent<CameraComponent>(*object);
			if(!component || !component->active) return {};
			std::size_t active=0;
			for(const auto candidate:objects.getObjectsWithComponents<CameraComponent>()) {
				const auto* c=objects.GetComponent<CameraComponent>(candidate);
				if(c && c->active && objects.isObjectActiveInHierarchy(candidate)) ++active;
			}
			// A camera switch/ambiguous scene cannot borrow an old owner's authority.
			// Backend-resource changes are permitted: no old resources are reused.
			return active==1u ? std::optional<GraphicsCameraTarget>{retained} : std::nullopt;
		}
		bool PrepareRuntimeWindow(glm::uvec2 extent,std::string& reason)
		{
			// Use the existing WSI resize callback on the owned test window.
			// A new permit waits until that window reports the requested pixels.
			auto& windowSystem = WindowSystem::Instance();
			if(!windowSystem.GetBackend() || windowSystem.GetBackend()->BackendName() != "GLFW") {reason="Replay requires the actual GLFW runtime framebuffer resize path.";return false;}
			auto* window = static_cast<GLFWwindow*>(windowSystem.GetNativeHandle());
			if(!window) {reason="Waiting for the owned native runtime window.";return false;}
			int pixelsX = 0, pixelsY = 0;
			glfwGetFramebufferSize(window,&pixelsX,&pixelsY);
			if(pixelsX <= 0 || pixelsY <= 0) {reason="Waiting for a non-minimized native runtime framebuffer.";return false;}
			if(glm::uvec2(pixelsX,pixelsY) == extent) {reason.clear();return true;}
			int clientX = 0, clientY = 0;
			glfwGetWindowSize(window,&clientX,&clientY);
			const auto width = static_cast<int>(std::lround(double(extent.x) * clientX / pixelsX));
			const auto height = static_cast<int>(std::lround(double(extent.y) * clientY / pixelsY));
			if(width > 0 && height > 0 && (width!=clientX || height!=clientY)) glfwSetWindowSize(window,width,height);
			reason="Waiting for real runtime framebuffer "+std::to_string(extent.x)+"x"+std::to_string(extent.y)
				+"; observed "+std::to_string(pixelsX)+"x"+std::to_string(pixelsY)+" pixels.";
			return false;
		}
		bool MatchesObservedResizeSettings(const GraphicsSettingsSnapshot& current,
			const GraphicsSettingsSnapshot& observed, glm::uvec2 outputExtent)
		{
			// Publishing the first resized image can replace the canonical root
			// with a copy carrying its measured extent. Its revision and native
			// qualification must still be the ones independently observed.
			GraphicsAAConfiguration aa;
			return current.revision == observed.revision && current.lifecycle == observed.lifecycle
				&& current.publishedFrameId == observed.publishedFrameId && current.target == observed.target
				&& current.values == observed.values && current.preset == observed.preset
				&& current.sampleCount == observed.sampleCount && current.acceptedIntent == observed.acceptedIntent
				&& current.postProcessResourceGeneration == observed.postProcessResourceGeneration
				&& current.customPostProcessStages == observed.customPostProcessStages
				&& current.outputWidth == outputExtent.x && current.outputHeight == outputExtent.y
				&& ResolveGraphicsAAConfiguration(current.values, aa) == GraphicsRequestReason::None
				&& current.internalWidth == ResolveGraphicsAAInternalDimension(outputExtent.x, aa)
				&& current.internalHeight == ResolveGraphicsAAInternalDimension(outputExtent.y, aa);
		}
	}

	void PrepareGameViewTemporalReplayAtBoundary(bool editor) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled()) return;
		try
		{
			auto& owner = Owner();
			std::lock_guard lock(owner.mutex);
			if(owner.receipt || Clock::now() < owner.nextPoll) return;
			owner.nextPoll = Clock::now() + std::chrono::milliseconds(20);
			std::string reason;
			if(!owner.protocol) owner.protocol = GameViewTemporalReplayProtocol::OpenFromEnvironment(reason);
			if(!owner.protocol) { owner.Report(reason); return; }
			GameViewTemporalReplayProtocolStep step;
			if(!owner.protocol->ReadPermit(step,reason)) { owner.Report(reason); return; }
			auto& permit = step.request.permit;
			if(permit.permitId <= owner.completed) return;
			if(!editor && !PrepareRuntimeWindow(permit.outputExtent,reason)) {owner.Report(reason);return;}
			auto& renderer = RenderSystem::Instance();
			const auto camera = ResolveCamera(editor,renderer,owner);
			if(!camera) { owner.Report("Waiting for the registered normal Game camera."); return; }
			permit.camera = *camera;
			permit.lifecycle = renderer.GetGraphicsSettingsLifecycleSnapshot();
			// Desired geometry/extent may prepare targets while the normal raster
			// gate is closed. Only the paired Render command may change live pose.
			if(!PrepareGameViewGraphicsReplayPermit(permit)) { owner.Report("The native replay admission could not prepare the requested camera and extent."); return; }
			// Editor Game views own an explicit offscreen extent. Runtime views use
			// the ordinary zero-size sentinel, which follows the actual swapchain.
			// PrepareRuntimeWindow already checked the requested physical pixels;
			// native completion must still prove that exact nonzero output extent.
			// An explicit runtime override would prevent the existing registered
			// camera from binding during the first frame of a real WSI resize.
			renderer.SetGameViewTargetSize(editor ? permit.outputExtent : glm::uvec2{});
			if(step.phase != "Render") return;
			const auto settings = renderer.GetGraphicsSettingsSnapshot();
			const auto receipt = renderer.GetGraphicsSettingsReceipt(step.graphicsRequestId);
			const bool originalCurrent=settings && settings->revision==step.effectiveRevision && settings->lifecycle==permit.lifecycle
				&& settings->acceptedIntent && settings->acceptedIntent->requestId==step.graphicsRequestId;
			// Later frozen samples retain the exact verified native refresh, rather
			// than pretending its revision was the original managed publication.
			const bool verifiedRefresh=settings && owner.currentCanonicalSettings && owner.canonicalSettings
				&& (settings==owner.currentCanonicalSettings
					|| MatchesObservedResizeSettings(*settings, *owner.currentCanonicalSettings, permit.outputExtent))
				&& settings->lifecycle==permit.lifecycle && owner.canonicalSettings->revision==step.effectiveRevision
				&& owner.canonicalSettings->acceptedIntent && owner.canonicalSettings->acceptedIntent->requestId==step.graphicsRequestId;
			if((!originalCurrent && !verifiedRefresh)
				|| !receipt || receipt->state != GraphicsRequestState::Applied || receipt->effectiveRevision != step.effectiveRevision)
			{ owner.Report("Waiting for the exact accepted managed graphics request."); return; }
			if(step.resetKind!=GameViewTemporalReplayResetKind::None) {
				// These are preconditions for the frozen transition, not a reset
				// instruction. The production history path alone decides the reset.
				if(!owner.lastCompletedCamera || *owner.lastCompletedCamera!=*camera
					|| owner.lastCompletedSequence!="continuous" || owner.lastCompletedSample!=63u) {
					owner.Report("Frozen reset requires its actual completed continuous warmup predecessor.");return;
				}
				if(step.resetKind==GameViewTemporalReplayResetKind::CameraCut) {
					const auto object=ObjectManager::instance().getObject(camera->cameraId);
					const auto current=object?ObjectManager::instance().GetCanonicalWorldPose(*object):std::nullopt;
					if(!current || current->position!=owner.lastCompletedEye) {
						owner.Report("Camera changed after the completed warmup and before the frozen cut.");return;
					}
					// Frozen cut moves X7.875 to X61. The native continuity test's
					// 25-metre bound will therefore see a real canonical teleport.
					const auto delta=Scene::LocalizeWorldPosition(permit.cameraPose.position,current->position,25.0);
					if(delta.Succeeded() && glm::length(delta.offsetMetres)<=25.0) {
						owner.Report("Frozen camera-cut input does not cross the production continuity bound.");return;
					}
				} else if(owner.lastCompletedExtent==permit.outputExtent) {
					owner.Report("Frozen resize did not request a different extent from its completed predecessor.");return;
				}
			}
			GameViewTemporalReplayPoseReceipt pose;
			if(!BeginGameViewTemporalReplayPose(step.request,pose,reason)) { owner.Report(reason); return; }
			owner.step = std::move(step);
			owner.receipt = std::move(pose);
			if(originalCurrent) {owner.canonicalSettings=settings;owner.currentCanonicalSettings.reset();}
			else owner.currentCanonicalSettings=settings;
		}
		catch(...) {}
	}

	void ObserveGameViewTemporalReplayAtBoundary() noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled()) return;
		try
		{
			auto& owner = Owner();
			std::lock_guard lock(owner.mutex);
			if(!owner.step || !owner.receipt) return;
			std::string reason;
			auto& renderer=RenderSystem::Instance();
			const auto lifecycle=renderer.GetGraphicsSettingsLifecycleSnapshot();
			const auto& previous=owner.step->request.permit;
			if(owner.frame) {
				if(lifecycle==previous.lifecycle) return;
				// A real WSI rebuild can finish after this pose was armed. Close the
				// exact unreserved sample before waiting; never rewrite submitted work.
				if(lifecycle.projectGeneration!=previous.lifecycle.projectGeneration
					|| lifecycle.playSessionGeneration!=previous.lifecycle.playSessionGeneration
					|| lifecycle.rendererSessionGeneration!=previous.lifecycle.rendererSessionGeneration
					|| lifecycle.backendResourceGeneration<=previous.lifecycle.backendResourceGeneration
					|| !SuspendGameViewGraphicsReplayPermit(previous)) {
					owner.Report("Cannot requalify a retired, reserved or submitted replay permit.");return;
				}
				owner.frame.reset();owner.requalifying=true;
				owner.Report("Replay permit held for actual backend-only resize requalification.");
			}
			if(owner.requalifying) {
				const bool editor=std::string_view(std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE"))=="EditorGameView";
				if(!editor && !PrepareRuntimeWindow(previous.outputExtent,reason)) {owner.Report(reason);return;}
				const auto camera=ResolveCamera(editor,renderer,owner);
				const auto current=renderer.GetGraphicsSettingsSnapshot();
				const auto receipt=renderer.GetGraphicsSettingsReceipt(owner.step->graphicsRequestId);
				const auto& original=owner.canonicalSettings;
				const auto& prior=owner.currentCanonicalSettings ? owner.currentCanonicalSettings : original;
				if(!camera || *camera!=previous.camera || !original || !prior || !current
					|| lifecycle.projectGeneration!=previous.lifecycle.projectGeneration
					|| lifecycle.playSessionGeneration!=previous.lifecycle.playSessionGeneration
					|| lifecycle.rendererSessionGeneration!=previous.lifecycle.rendererSessionGeneration
					|| lifecycle.backendResourceGeneration<=previous.lifecycle.backendResourceGeneration
					|| current->lifecycle!=lifecycle || current->revision!=prior->revision+1u
					|| !current->publishedFrameId || current->values!=original->values || current->target!=original->target
					|| current->preset!=original->preset || current->sampleCount!=original->sampleCount
					|| current->customPostProcessStages!=original->customPostProcessStages
					|| (current->acceptedIntent && current->acceptedIntent!=original->acceptedIntent)
					|| !original->acceptedIntent || original->acceptedIntent->requestId!=owner.step->graphicsRequestId
					|| original->revision!=owner.step->effectiveRevision || !receipt || receipt->state!=GraphicsRequestState::Applied
					|| receipt->effectiveRevision!=owner.step->effectiveRevision || !receipt->appliedFrameId) {
					owner.Report("Waiting for an identical genuine native settings refresh and original managed receipt.");return;
				}
				// Reobserve the same committed transaction and Animation receipts. No
				// new pose mutation, managed settings request or history reset occurs.
				auto step=*owner.step;step.request.permit.lifecycle=lifecycle;
				GameViewTemporalReplayPoseObservation observation;
				if(!ObserveGameViewTemporalReplayPose(step.request,*owner.receipt,observation,reason) || !observation.ready) {
					owner.Report(reason.empty() ? "Waiting for the unchanged committed replay pose after resize." : reason);return;
				}
				auto frame=std::make_shared<const GameViewTemporalReplayFrame>(GameViewTemporalReplayFrame{
					step,*owner.receipt,std::move(observation),original,current});
				if(!PrepareGameViewGraphicsReplayPermit(step.request.permit) || !ArmGameViewGraphicsReplayPermit(step.request.permit)) {
					owner.Report("Current backend proof is ready but replay rearm is still reserved or unavailable.");return;
				}
				owner.step=std::move(step);owner.currentCanonicalSettings=current;owner.frame=std::move(frame);owner.requalifying=false;
				owner.Report("Unsubmitted replay permit rearmed from identical actual native settings after resize.");return;
			}
			GameViewTemporalReplayPoseObservation observation;
			if(!ObserveGameViewTemporalReplayPose(owner.step->request,*owner.receipt,observation,reason))
			{ owner.Report(reason); return; }
			if(!observation.ready) { owner.Report("Waiting for the committed Animation pose and command receipts."); return; }
			auto frame = std::make_shared<const GameViewTemporalReplayFrame>(GameViewTemporalReplayFrame{
				*owner.step,*owner.receipt,std::move(observation),owner.canonicalSettings,owner.currentCanonicalSettings});
			if(ArmGameViewGraphicsReplayPermit(frame->step.request.permit))
			{
				owner.frame = std::move(frame);
				owner.Report("Frozen pose confirmed and one native Game frame armed.");
			}
			else owner.Report("Frozen pose confirmed but the native Game admission did not arm.");
		}
		catch(...) {}
	}

	std::shared_ptr<const GameViewTemporalReplayFrame> ReadGameViewTemporalReplayFrame(
		std::uint64_t frameId,std::uint32_t publicationIndex) noexcept
	{
		const auto permit = ReadReservedGameViewGraphicsReplayPermit(frameId,publicationIndex);
		if(!permit) return {};
		auto& owner = Owner();
		std::lock_guard lock(owner.mutex);
		return owner.frame && owner.frame->step.request.permit.permitId == permit->permitId ? owner.frame : nullptr;
	}

	bool PublishGameViewTemporalReplayFrame(const GameViewTemporalReplayFrame& frame,
		GameViewTemporalReplayCompleted& completed,std::string& reason) noexcept
	{
		try
		{
			auto& owner = Owner();
			std::lock_guard lock(owner.mutex);
			if(owner.frame.get() != &frame || !owner.protocol) return false;
			completed.poseReceipt = frame.receipt;
			completed.poseObservation = frame.observation;
			completed.canonicalSettings = frame.canonicalSettings;
			completed.currentCanonicalSettings = frame.currentCanonicalSettings;
			if(!owner.protocol->PublishCompleted(frame.step,completed,reason)) return false;
			// Retain owner authority only after all normal completion checks passed.
			// No preplanned view or requested camera becomes accepted evidence here.
			const auto index=completed.recorded.publicationIndex;
			if(completed.publication && index<completed.publication->presentationInputs.size()) {
				const auto& view=completed.publication->presentationInputs[index];
				if(view.graphicsCamera && view.graphicsSettings) {
					owner.lastCompletedCamera=view.graphicsCamera;
					owner.lastCompletedLifecycle=view.graphicsSettings->lifecycle;
					const auto eye=Scene::ApplyWorldDelta(view.referenceFrame.canonicalOrigin,{{},glm::dvec3(view.cameraLocalPosition)});
					if(eye.Succeeded()) owner.lastCompletedEye=eye.position;
					owner.lastCompletedExtent={completed.recorded.width,completed.recorded.height};
					owner.lastCompletedSequence=frame.step.sequence;
					owner.lastCompletedSample=frame.step.sampleIndex;
				}
			}
			owner.completed = frame.step.request.permit.permitId;
			owner.frame.reset();
			owner.receipt.reset();
			// Retain the original request and its exact native-refresh bridge for
			// following samples of this same immutable managed graphics request.
			owner.requalifying=false;
			owner.step.reset();
			return true;
		}
		catch(...) { return false; }
	}
}
