#pragma once

#include "GameViewTemporalReplayProtocol.h"

namespace TerraEngine::TestSupport
{
	// A single pending replay step owns its actual protected scene and animation
	// receipts. Vulkan retains this exact immutable record with the native copy.
	struct GameViewTemporalReplayFrame
	{
		GameViewTemporalReplayProtocolStep step;
		GameViewTemporalReplayPoseReceipt receipt;
		GameViewTemporalReplayPoseObservation observation;
		std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> canonicalSettings;
		// Optional genuine native refresh after a backend-only resize. The original
		// canonical owner above remains the immutable managed request authority.
		std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> currentCanonicalSettings;
	};
	void PrepareGameViewTemporalReplayAtBoundary(bool editor) noexcept;
	void ObserveGameViewTemporalReplayAtBoundary() noexcept;
	std::shared_ptr<const GameViewTemporalReplayFrame> ReadGameViewTemporalReplayFrame(
		std::uint64_t frameId,std::uint32_t publicationIndex) noexcept;
	bool PublishGameViewTemporalReplayFrame(const GameViewTemporalReplayFrame&,
		GameViewTemporalReplayCompleted&,std::string& reason) noexcept;
}
