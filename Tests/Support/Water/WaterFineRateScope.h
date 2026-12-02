// Read one exact fixture checkpoint before observing a normal Water frame.
#pragma once
#include "WaterFineRateProbeHooks.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsTypes.h"
#include <optional>
#include <string>
#include <vector>

namespace TerraEngine::TestSupport::WaterFineRate
{
	struct OwnedScope
	{
		UUID waterObjectId{};
		std::vector<UUID> opaqueObjects;
		std::string fixtureId, runNonce, bootId, hostType, caseId, manifestSha256;
		// Preserve the historical scope-pin field above. These name the distinct
		// immutable table/host artifacts and the exact admitted native tuple.
		std::string caseTableSha256, actualHostManifestSha256;
		std::uint64_t managedRequestId = 0, appliedFrameId = 0;
		std::uint32_t aaMode = 0, upscalingMode = 0, sampleCount = 1;
		std::uint32_t internalWidth = 0, internalHeight = 0, outputWidth = 0, outputHeight = 0;
		float internalScale = 1.0f, sharpness = 0.0f;
		bool vrsEnabled = false;

		Scope View() const noexcept
		{
			return {waterObjectId, opaqueObjects, fixtureId, runNonce, bootId, hostType, caseId, manifestSha256};
		}
	};

	// This reads the actual command owner carried by the selected camera settings.
	std::uint64_t ReadManagedGraphicsRequest(const Renderer::GraphicsSettings::GraphicsSettingsSnapshot&) noexcept;
	std::optional<OwnedScope> ReadCombinedScope(std::uint64_t frame,
		const Renderer::GraphicsSettings::GraphicsSettingsSnapshot&) noexcept;
}
