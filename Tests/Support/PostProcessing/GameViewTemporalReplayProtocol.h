// Test-only, pinned file protocol. Parsing never authorizes a live camera or
// manufactures a render/fence receipt; the protected caller fills those owners.
#pragma once
#include "GameViewTemporalReplayPose.h"
#include "FrameColorReadback.h"
#include "Renderer/RHI/Vulkan/VulkanContext.h"
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace TerraEngine::TestSupport
{
	// Expected event only; it never requests or fabricates native history reset.
	enum class GameViewTemporalReplayResetKind : std::uint8_t { None, CameraCut, Resize };
	struct GameViewTemporalReplayProtocolStep
	{
		std::string bootId,caseId,planSha256,phase,sequence,action;
		std::uint64_t graphicsRequestId=0,effectiveRevision=0;
		std::uint32_t sampleIndex=0;
		GameViewTemporalReplayResetKind resetKind=GameViewTemporalReplayResetKind::None;
		std::vector<std::string> captureStages;
		// camera and lifecycle remain empty until the protected native resolver
		// supplies the exact current owner. All other fields are copied inputs.
		GameViewTemporalReplayPoseRequest request;
	};
	struct GameViewTemporalReplayCompleted
	{
		std::shared_ptr<const Renderer::RenderFramePublication> publication;
		VulkanContext::RecordedGraphicsView recorded;
		GameViewTemporalReplayPoseReceipt poseReceipt;
		GameViewTemporalReplayPoseObservation poseObservation;
		std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> canonicalSettings;
		// Original managed authority above stays immutable. Only an actual native
		// backend refresh may supply this distinct, value-identical current root.
		std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> currentCanonicalSettings;
		// Actual same-image editor UI submit covered by the completed native fence.
		std::uint64_t editorUiSubmission=0;
		// Every entry must be actual ReadCompleted output from the same native
		// command/fence epoch. Warmup still supplies a normal composited capture
		// for ownership proof, even when the requested artifact list is empty.
		std::vector<const FrameColorPixels*> captures;
	};
	class GameViewTemporalReplayProtocol
	{
	public:
		~GameViewTemporalReplayProtocol();
		static std::unique_ptr<GameViewTemporalReplayProtocol> OpenFromEnvironment(std::string& reason) noexcept;
		// A false return is an explicit missing/malformed/stale input, never a
		// fabricated permit. Re-reading the current Prepare/Render is idempotent.
		bool ReadPermit(GameViewTemporalReplayProtocolStep& output,std::string& reason) noexcept;
		bool PublishCompleted(const GameViewTemporalReplayProtocolStep&,const GameViewTemporalReplayCompleted&,std::string& reason) noexcept;
	private:
		struct State;
		explicit GameViewTemporalReplayProtocol(std::unique_ptr<State>);
		std::unique_ptr<State> state;
	};
}
