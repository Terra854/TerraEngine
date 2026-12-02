// Checked, retained shoreline depth. Missing coverage is explicit uniform
// fallback; malformed authored depth never masquerades as missing content.
#pragma once
#include "Water/WaterTypes.h"
namespace TerraEngine::Water
{
	inline constexpr std::uint32_t kMaximumWaterDepthAxisSamples=512;
	struct WaterShoreDepthInput
	{
		WaterResourceIdentity identity{};
		Scene::WorldPosition origin{};
		glm::dvec2 sampleSpacingMetres{1.0};
		std::uint32_t width=0,height=0;
		std::vector<double> depthMetres;
		std::vector<std::uint8_t> valid; // Empty means every authored sample is present.
		std::vector<double> foamAttenuation; // Optional [0,1] optical samples; empty unity.
		std::vector<double> waveAttenuation; // Optional [0,1] physical samples with a unity outer ring.
	};
	struct WaterShoreDepth
	{
		WaterResourceIdentity identity{};
		Scene::WorldPosition origin{},maximumPosition{};
		double maximumCoveredDepthMetres = 0.0; // Prepared once; bilinear samples cannot exceed this.
		glm::dvec2 sampleSpacingMetres{1.0};
		std::uint32_t width=0,height=0;
		std::vector<double> depthMetres;
		std::vector<std::uint8_t> valid;
		std::vector<double> foamAttenuation; // Same registered grid and valid stencil.
		std::vector<double> waveAttenuation;
	};
	enum class WaterDepthReason : std::uint8_t { None,InvalidIdentity,InvalidValue,InputLimit,WorldCoordinateFailure,InvalidPreparedState,NonFiniteResult };
	enum class WaterDepthSource : std::uint8_t { Authored,UniformFallback };
	enum class WaterDepthDiagnostic : std::uint8_t { None,MissingInput,OutsideCoverage,MissingSamples };
	struct WaterShoreDepthPreparationResult
	{
		WaterDepthReason reason=WaterDepthReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const WaterShoreDepth> field;
		[[nodiscard]] bool Succeeded() const noexcept { return reason==WaterDepthReason::None&&bool(field); }
	};
	struct WaterShoreDepthSample
	{
		WaterDepthReason reason=WaterDepthReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		WaterDepthSource source=WaterDepthSource::UniformFallback;
		WaterDepthDiagnostic diagnostic=WaterDepthDiagnostic::None;
		WaterResourceIdentity resource{};
		double depthMetres=0.0;
		double foamAttenuation=1.0; // Omitted/missing coverage stays legacy unity.
		glm::dvec2 gradient{0.0}; // dDepth/dWorldX and dDepth/dWorldZ, metres/metre.
		double waveAttenuation = 1.0;
		glm::dvec2 waveAttenuationGradient{0.0}; // Physical attenuation derivative per metre.
	};
	[[nodiscard]] TERRAENGINE_API WaterShoreDepthPreparationResult PrepareWaterShoreDepth(const WaterShoreDepthInput& input);
	[[nodiscard]] TERRAENGINE_API WaterShoreDepthSample SampleWaterShoreDepth(const WaterShoreDepth* field,
		const Scene::WorldPosition& position,double uniformFallbackDepthMetres) noexcept;
}
