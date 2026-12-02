// Copied selected-adapter identity for explicit diagnostics. These values own
// no Vulkan handles and do not establish render-format or feature capability.
#pragma once
#include <array>
#include <cstdint>
#include <string>

namespace TerraEngine::Renderer::Vulkan
{
	struct PhysicalDeviceFacts
	{
		std::string name;
		std::uint32_t vendorId = 0;
		std::uint32_t deviceId = 0;
		std::uint32_t deviceType = 0;
		// Driver encoding is vendor-defined: retain its raw uint32 value instead
		// of interpreting it as a Vulkan semantic version. API uses Vulkan encoding.
		std::uint32_t driverVersion = 0;
		std::uint32_t apiVersion = 0;
		std::array<std::uint8_t, 16> deviceUuid{};
		std::array<std::uint8_t, 16> driverUuid{};
		std::uint64_t renderSessionGeneration = 0;
		std::uint64_t backendResourceGeneration = 0;
	};
}
