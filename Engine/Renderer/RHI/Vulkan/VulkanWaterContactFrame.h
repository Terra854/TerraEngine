// Private contact shader/packet qualification. No device or live ECS access.
#pragma once
#include "WaterContactRenderPreparation.h"
namespace TerraEngine::Renderer::Vulkan
{
	[[nodiscard]] bool QualifiesWaterContactEffectShaders(std::span<const std::uint32_t> mesh,
		std::span<const std::uint32_t> fragment,std::string& reason) noexcept;
	[[nodiscard]] bool ValidateWaterContactEffectUpload(const WaterContactEffectUpload&,std::string& reason) noexcept;
}
