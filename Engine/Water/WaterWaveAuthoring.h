// Durable ambient-wave data. Prepared phase rows, time and mean-flow samples
// belong to the retained native owner, never to an authored component.
#pragma once
#include "Water/WaterWaveKernels.h"
#include <nlohmann/json_fwd.hpp>
#include <string_view>
namespace TerraEngine::Water
{
	enum class WaterPreset : std::uint8_t;
	inline constexpr double kMinimumAuthoredWaveFrequency=0.01,kMaximumAuthoredWaveFrequency=100;
	inline constexpr double kMaximumAuthoredWaveAmplitude=100,kMaximumAuthoredWavePhase=1'000'000;
	struct WaterAuthoredWaveSettings
	{
		bool still=true,swellEnabled=false,windEnabled=false,meanCurrentEnabled=true;
		double referenceDepthMetres=20;
		WaveLimits limits;
		// Dormant rows retain their authored values and obey the same caps. The
		// collection determines its band; the redundant native tag must match.
		std::vector<WaveSource> swell,wind;
	};
	enum class WaterWaveAuthoringReason : std::uint8_t {None,SourceLimit,ReferenceDepth,Limits,WrongBand,SourceValue,AmplitudeBudget};
	struct WaterWaveAuthoringValidation
	{
		WaterWaveAuthoringReason reason=WaterWaveAuthoringReason::None;
		WaveBand band=WaveBand::Swell;std::size_t row=0;
		bool Succeeded() const noexcept {return reason==WaterWaveAuthoringReason::None;}
	};
	[[nodiscard]] TERRAENGINE_API WaterWaveAuthoringValidation ValidateWaterAuthoredWaves(const WaterAuthoredWaveSettings&) noexcept;
	[[nodiscard]] TERRAENGINE_API std::string_view ToString(WaterWaveAuthoringReason) noexcept;
	[[nodiscard]] TERRAENGINE_API WaterAuthoredWaveSettings MakeDefaultWaterAuthoredWaves(WaterPreset);
	[[nodiscard]] TERRAENGINE_API bool SameWaterAuthoredWaves(const WaterAuthoredWaveSettings&,const WaterAuthoredWaveSettings&) noexcept;
	// Strict versioned JSON is only asset/compatibility ingress. Failure retains
	// the destination; runtime transaction patches carry the typed value above.
	[[nodiscard]] TERRAENGINE_API bool ReadWaterAuthoredWaves(WaterAuthoredWaveSettings& destination,const nlohmann::json& source);
	[[nodiscard]] TERRAENGINE_API nlohmann::json WriteWaterAuthoredWaves(const WaterAuthoredWaveSettings&);
}
