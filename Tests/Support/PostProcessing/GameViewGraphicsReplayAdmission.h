// Opt-in normal-host temporal replay controls; no production build references this owner.
#pragma once
#include "Core/Export.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include <memory>

namespace TerraEngine::TestSupport
{
	struct GameViewGraphicsReplayPermit
	{
		std::uint64_t permitId=0;
		Renderer::GraphicsSettings::GraphicsLifecycleStamp lifecycle;
		Renderer::GraphicsSettings::GraphicsCameraTarget camera;
		Scene::WorldPose cameraPose;
		glm::mat4 projection{1.0f};
		glm::uvec2 outputExtent{};
	};
	TERRAENGINE_API bool IsGameViewGraphicsReplayEnabled() noexcept;
	// Runtime may preserve its last presented image while waiting for a permit
	// owned by the actual current backend generation.
	// Initial bootstrap and every ordinary non-replay host remain unaffected.
	TERRAENGINE_API bool ShouldHoldGameViewGraphicsReplayPresentation(std::uint64_t backendGeneration) noexcept;
	// Prepare supplies desired camera/extent only. It never certifies pose or GPU work.
	TERRAENGINE_API bool PrepareGameViewGraphicsReplayPermit(const GameViewGraphicsReplayPermit&) noexcept;
	// The protected producer calls Arm only after real Scene/Animator receipts agree.
	TERRAENGINE_API bool ArmGameViewGraphicsReplayPermit(const GameViewGraphicsReplayPermit&) noexcept;
	// Requalification may close only this exact never-submitted permit. An
	// admitted/reserved or successfully submitted sample cannot be rewritten.
	TERRAENGINE_API bool SuspendGameViewGraphicsReplayPermit(const GameViewGraphicsReplayPermit&) noexcept;
	TERRAENGINE_API std::shared_ptr<const GameViewGraphicsReplayPermit> ReadGameViewGraphicsReplayPermit() noexcept;
	// Capture may retain only the permit bound to its exact admitted frame/view.
	TERRAENGINE_API std::shared_ptr<const GameViewGraphicsReplayPermit> ReadReservedGameViewGraphicsReplayPermit(std::uint64_t frameId,std::uint32_t publicationIndex) noexcept;
	// Admission reserves one exact immutable normal view; Scene/UI/capture paths pass through.
	TERRAENGINE_API bool AdmitGameViewGraphicsReplayFrame(const Renderer::RenderViewPresentationInput&,std::uint64_t frameId,std::uint32_t publicationIndex) noexcept;
	// Only the native successful queue submission may consume the reservation.
	TERRAENGINE_API bool AcceptGameViewGraphicsReplayFrame(std::uint64_t frameId,std::uint32_t publicationIndex) noexcept;
	TERRAENGINE_API void DiscardGameViewGraphicsReplayFrame(std::uint64_t frameId,std::uint32_t publicationIndex) noexcept;
	TERRAENGINE_API void CloseGameViewGraphicsReplayPermit(std::uint64_t permitId) noexcept;
}
