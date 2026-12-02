// Renderer-owned transient history contract. These are coverage facts, not
// selectable identities, motion vectors or proof of accepted GPU execution.
#pragma once
#include <cstdint>
namespace TerraEngine::Renderer::Vulkan
{
	enum class WaterTransientClass : std::uint32_t
	{
		Surface = 1u << 8,
		Foam = 1u << 9,
		Wake = 1u << 10,
		Splash = 1u << 11,
		Pour = 1u << 12
	};
	enum class WaterHistoryReactiveReason : std::uint32_t
	{
		Refraction = 1u << 16,
		Displacement = 1u << 17,
		Material = 1u << 18,
		OwnerDiscontinuity = 1u << 19,
		WaterEpoch = 1u << 20,
		OpticalInput = 1u << 21
	};
	inline constexpr std::uint32_t kWaterCoverageClasses = 0x00001f00u;
	inline constexpr std::uint32_t kWaterCoverageReasons = 0x003f0000u;
	inline constexpr std::uint32_t kWaterCoverageInvalid = 1u << 27;
	inline constexpr std::uint32_t kWaterCoverageNew = 1u << 28;
	inline constexpr std::uint32_t kWaterCoverageMixed = 1u << 29;
	inline constexpr std::uint32_t kWaterCoverageVacated = 1u << 30;
	inline constexpr std::uint32_t kWaterCoverageBlockHistory = 1u << 31;
	struct WaterHistoryCoverageDecision
	{
		std::uint32_t bits = 0;
		bool valid = false, blockHistory = false, persistInvalidDepth = false;
	};
	// Exact CPU counterpart of WaterHistory.comp.hlsl. Raw current sample bits
	// are0..3 and accepted-prior visible bits4..7. Every MSAA lane participates;
	// ordinary depth/motion still belong to physical sample zero.
	constexpr WaterHistoryCoverageDecision ResolveWaterHistoryCoverage(std::uint32_t raw,
																	   std::uint32_t samples) noexcept
	{
		const auto current = raw & 15u, previous = (raw >> 4) & 15u;
		const bool countValid = samples == 1 || samples == 4;
		const auto all = countValid ? ((1u << samples) - 1u) : 0u;
		const bool hasCoverage = (current | previous) != 0;
		const bool valid = countValid && ((current | previous) & ~all) == 0 &&
						   (raw & ~(255u | kWaterCoverageClasses | kWaterCoverageReasons)) == 0 &&
						   (!hasCoverage || (raw & kWaterCoverageClasses) != 0) && (hasCoverage || raw == 0);
		const bool vacated = (previous & ~current) != 0, added = (current & ~previous) != 0;
		const bool mixed = samples == 4 && ((current != 0 && current != all) || (previous != 0 && previous != all) ||
											current != previous);
		const bool reactive = (raw & kWaterCoverageReasons) != 0 ||
							  (raw & (kWaterCoverageClasses & ~std::uint32_t(WaterTransientClass::Surface))) != 0;
		const bool block = !valid || vacated || added || mixed || reactive;
		auto bits = raw;
		if (!valid)
			bits |= kWaterCoverageInvalid;
		if (added)
			bits |= kWaterCoverageNew;
		if (mixed)
			bits |= kWaterCoverageMixed;
		if (vacated)
			bits |= kWaterCoverageVacated;
		if (block)
			bits |= kWaterCoverageBlockHistory;
		return {bits, valid, block, block};
	}
} // namespace TerraEngine::Renderer::Vulkan
