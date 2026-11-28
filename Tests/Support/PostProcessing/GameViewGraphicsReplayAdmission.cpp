#include "GameViewGraphicsReplayAdmission.h"
#include "Core/Logger/Logger.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <string_view>
#include <glm/gtc/matrix_transform.hpp>

namespace TerraEngine::TestSupport
{
	namespace
	{
		using namespace Renderer::GraphicsSettings;
		struct ReplayState
		{
			std::mutex mutex;
			std::shared_ptr<const GameViewGraphicsReplayPermit> desired, armed;
			struct Reservation { std::uint64_t permitId,frameId; std::uint32_t index; };
			std::optional<Reservation> reservation;
			std::uint64_t acceptedPermit=0;
			std::uint64_t reportedPermit=0;
			bool measurementStarted=false;
			bool presentationHeld=false;
			std::string_view lastAdmissionIssue;
		};
		ReplayState& State(){static ReplayState value;return value;}
		bool Valid(const GameViewGraphicsReplayPermit& p)
		{
			if(!p.permitId||!p.lifecycle.projectGeneration||!p.lifecycle.rendererSessionGeneration||!p.lifecycle.backendResourceGeneration
				||p.camera.cameraId==EMPTY_UUID||!p.camera.sceneGeneration||!p.camera.objectLifetimeGeneration||!p.camera.componentGeneration||!p.camera.bindingGeneration
				||!p.outputExtent.x||!p.outputExtent.y)return false;
			for(int c=0;c<4;++c)for(int r=0;r<4;++r)if(!std::isfinite(p.projection[c][r]))return false;
			for(int i=0;i<3;++i)if(!std::isfinite(p.cameraPose.position.offsetMetres[i])||!std::isfinite(p.cameraPose.scale[i]))return false;
			for(int i=0;i<4;++i)if(!std::isfinite(p.cameraPose.rotation[i]))return false;
			return glm::dot(p.cameraPose.rotation,p.cameraPose.rotation)>0.0001f;
		}
		bool Same(const GameViewGraphicsReplayPermit& a,const GameViewGraphicsReplayPermit& b)
		{
			return a.permitId==b.permitId&&a.lifecycle==b.lifecycle&&a.camera==b.camera&&a.cameraPose.position==b.cameraPose.position
				&&a.cameraPose.rotation==b.cameraPose.rotation&&a.cameraPose.scale==b.cameraPose.scale&&a.projection==b.projection&&a.outputExtent==b.outputExtent;
		}
		bool Normal(const Renderer::RenderViewPresentationInput& view)
		{return view.output.diagnosticsView==RenderViewType::Game&&(view.output.kind==RenderOutputKind::GameView||view.output.kind==RenderOutputKind::MainRuntimeView);}
	}
	bool IsGameViewGraphicsReplayEnabled() noexcept
	{
		const auto* root=std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_ROOT");
		const auto* nonce=std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_RUN_NONCE");
		const auto* host=std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE");
		return root&&*root&&nonce&&*nonce&&host&&(std::string_view(host)=="EditorGameView"||std::string_view(host)=="ExportedRuntime");
	}
	bool PrepareGameViewGraphicsReplayPermit(const GameViewGraphicsReplayPermit& permit) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled()||!Valid(permit))return false;
		try{
			auto copy=std::make_shared<const GameViewGraphicsReplayPermit>(permit);auto& state=State();std::lock_guard lock(state.mutex);
			if(permit.permitId<=state.acceptedPermit||(state.desired&&permit.permitId<state.desired->permitId))return false;
			if(state.desired&&Same(*state.desired,permit))return true;
			// Replacement revokes stale in-memory qualification, never a submitted history frame.
			if(state.reservation)return false;
			state.desired=std::move(copy);state.armed.reset();return true;
		}catch(...){return false;}
	}
	bool ShouldHoldGameViewGraphicsReplayPresentation(std::uint64_t backendGeneration) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled()) return false;
		const std::string_view host=std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE");
		if(host!="ExportedRuntime") return false;
		auto& state=State();std::lock_guard lock(state.mutex);
		// An unarmed or retired permit owns no new image. A real resize can
		// replace Vulkan resources before protected capture rearms the sample.
		// Before the first Arm, ordinary Off frames may establish camera/view
		// authority and qualify the actual graphics request as before.
		const bool hold=state.measurementStarted
			&& (!state.armed || state.armed->lifecycle.backendResourceGeneration!=backendGeneration);
		if(hold!=state.presentationHeld) {
			state.presentationHeld=hold;
			try { TERRAENGINE_LOG(LogLevel::Debug,"Game View replay presentation "
				<< (hold ? "held before swapchain acquisition" : "released for armed permit")
				<< "; last accepted permit=" << state.acceptedPermit
				<< ", armed permit=" << (state.armed ? state.armed->permitId : 0u)
				<< ", backend=" << backendGeneration); }
			catch(...) {} // Evidence must not affect whether acquisition is allowed.
		}
		return hold;
	}
	bool ArmGameViewGraphicsReplayPermit(const GameViewGraphicsReplayPermit& permit) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled()||!Valid(permit))return false;
		auto& state=State();std::lock_guard lock(state.mutex);
		if(!state.desired||!Same(*state.desired,permit)||permit.permitId<=state.acceptedPermit||state.reservation)return false;
		state.armed=state.desired;state.measurementStarted=true;return true;
	}
	std::shared_ptr<const GameViewGraphicsReplayPermit> ReadGameViewGraphicsReplayPermit() noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled())return {};
		auto& state=State();std::lock_guard lock(state.mutex);return state.desired;
	}
	bool SuspendGameViewGraphicsReplayPermit(const GameViewGraphicsReplayPermit& permit) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled() || !Valid(permit)) return false;
		auto& state=State();std::lock_guard lock(state.mutex);
		if(permit.permitId<=state.acceptedPermit || state.reservation || !state.desired
			|| !Same(*state.desired,permit) || (state.armed && !Same(*state.armed,permit))) return false;
		// Leave the desired immutable pose intact. Only a later exact Prepare/Arm
		// with independently observed current backend facts can reopen rendering.
		state.armed.reset();return true;
	}
	std::shared_ptr<const GameViewGraphicsReplayPermit> ReadReservedGameViewGraphicsReplayPermit(std::uint64_t frameId,std::uint32_t index) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled())return {};
		auto& state=State();std::lock_guard lock(state.mutex);
		if(!state.reservation||!state.armed||state.reservation->frameId!=frameId||state.reservation->index!=index||state.reservation->permitId!=state.armed->permitId)return {};
		return state.armed;
	}
	bool AdmitGameViewGraphicsReplayFrame(const Renderer::RenderViewPresentationInput& view,std::uint64_t frameId,std::uint32_t index) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled()||!Normal(view))return true;
		const std::string_view host=std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE");
		if(view.output.kind!=(host=="EditorGameView"?RenderOutputKind::GameView:RenderOutputKind::MainRuntimeView))return false;
		auto& state=State();std::lock_guard lock(state.mutex);
		if(!state.armed){
			// Bootstrap native Off can establish view authority and prepare settings.
			// No temporal raster is allowed to consume a first sample before Arm.
			GraphicsAAConfiguration aa;
			return !state.measurementStarted&&(!view.graphicsSettings||(DeriveGraphicsAAConfiguration(view.graphicsSettings->values,aa)==GraphicsRequestReason::None&&!aa.UsesTemporalResolve()));
		}
		const auto& p=*state.armed;
		// A blocked fixture needs to identify the stale producer without flooding
		// the log while ordinary editor frames continue to present.
		const auto blocked=[&](std::string_view reason) {
			if(state.lastAdmissionIssue!=reason)
			{
				state.lastAdmissionIssue=reason;
				try { TERRAENGINE_LOG(LogLevel::Debug,"Game View replay admission: " << reason); }
				catch(...) {} // A diagnostic allocation cannot change admission.
			}
			return false;
		};
		// Keep every admission condition strict, but name the rejected producer
		// field so a resize cannot hide a missing view behind a lifecycle message.
		if(!frameId) return blocked("The armed view has no native frame identity.");
		if(!view.graphicsSettings) return blocked("The armed view has no captured graphics settings.");
		if(view.graphicsSettings->lifecycle!=p.lifecycle) return blocked("The captured graphics lifecycle does not match its armed permit.");
		if(view.graphicsCamera!=p.camera) return blocked("The captured camera owner does not match its armed permit.");
		if(!view.graphicsView) return blocked("The armed camera has no registered view for this output extent.");
		if(!view.graphicsView->lifetimeGeneration) return blocked("The armed view has no registered lifetime.");
		if(view.graphicsView->viewType!=RenderViewType::Game) return blocked("The armed view is not a Game view.");
		if(view.graphicsView->outputKind!=view.output.kind) return blocked("The registered view output kind does not match its routed output.");
		if(view.graphicsView->outputId!=view.output.outputId) return blocked("The registered view output ID does not match its routed output.");
		if((view.output.targetSize!=glm::uvec2{}&&view.output.targetSize!=p.outputExtent)||view.projectionMatrix!=p.projection)
			return blocked("The routed extent or projection is not the armed camera state.");
		// Ordinary views use the true canonical camera as their reference origin.
		// A UUID alone must not admit the preceding UI frame's camera transform.
		if(view.referenceFrame.canonicalOrigin!=p.cameraPose.position||view.cameraLocalPosition!=glm::vec3(0.0f))
			return blocked("The reference origin does not match the armed camera position.");
		const auto rotation=glm::normalize(p.cameraPose.rotation);
		const auto expectedView=glm::lookAt(glm::vec3(0.0f),rotation*glm::vec3(0.0f,0.0f,-1.0f),rotation*glm::vec3(0.0f,1.0f,0.0f));
		if(view.viewMatrix!=expectedView)return blocked("The view matrix does not match the armed camera rotation.");
		if(state.reservation)return false;
		state.lastAdmissionIssue={};
		if(state.reportedPermit!=p.permitId)
		{
			state.reportedPermit=p.permitId;
			try { TERRAENGINE_LOG(LogLevel::Debug,"Game View replay reserved permit " << p.permitId << " for frame " << frameId << ", view " << index); }
			catch(...) {}
		}
		state.reservation=ReplayState::Reservation{p.permitId,frameId,index};return true;
	}
	bool AcceptGameViewGraphicsReplayFrame(std::uint64_t frameId,std::uint32_t index) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled())return false;
		auto& state=State();std::lock_guard lock(state.mutex);
		if(!state.reservation||!state.armed||state.reservation->frameId!=frameId||state.reservation->index!=index||state.reservation->permitId!=state.armed->permitId)return false;
		state.acceptedPermit=state.armed->permitId;state.reservation.reset();state.armed.reset();return true;
	}
	void DiscardGameViewGraphicsReplayFrame(std::uint64_t frameId,std::uint32_t index) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled())return;
		auto& state=State();std::lock_guard lock(state.mutex);
		if(state.reservation&&state.reservation->frameId==frameId&&state.reservation->index==index)state.reservation.reset();
	}
	void CloseGameViewGraphicsReplayPermit(std::uint64_t permitId) noexcept
	{
		if(!IsGameViewGraphicsReplayEnabled())return;
		auto& state=State();std::lock_guard lock(state.mutex);
		if(!state.desired||state.desired->permitId!=permitId||state.reservation)return;
		state.armed.reset();
	}
}
