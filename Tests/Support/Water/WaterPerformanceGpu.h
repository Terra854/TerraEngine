// Testing-only opt-in: ordinary/dry fallback performs no additional queries.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include <cstdlib>
#include <cstdint>
#include <string_view>
namespace TerraEngine::TestSupport::WaterPerformanceGpu
{
	inline constexpr std::uint32_t kSurfaceChainStage = 23;
	inline bool ReferenceUncappedRequested() noexcept
	{
		static const bool requested = [] {
			const auto* acceptance = std::getenv("TERRAENGINE_WATER_NATIVE_ACCEPTANCE");
			const auto* uncapped = std::getenv("TERRAENGINE_WATER_REFERENCE_UNCAPPED");
			return acceptance && std::string_view(acceptance) == "1" && uncapped && std::string_view(uncapped) == "1";
		}();
		return requested;
	}

	inline bool Enabled() noexcept
	{
		// Freeze once at startup. This flag alone does not prove a measured result.
		static const bool enabled=[] { const auto* value=std::getenv("TERRAENGINE_WATER_PERFORMANCE_GPU_TIMING");
			return value && std::string_view(value)=="1"; }();
		return enabled;
	}
	// Diagnostic dry control only: separate HDR route cost from Water work.
	// No renderer behavior changes unless all explicit native timing gates hold.
	inline bool ForceHdrRequested() noexcept
	{
		static const bool requested=[] { const auto* value=std::getenv("TERRAENGINE_WATER_PERFORMANCE_FORCE_HDR");
			return value && std::string_view(value)=="1"; }();
		return requested && ReferenceUncappedRequested() && Enabled();
	}
}
#endif
