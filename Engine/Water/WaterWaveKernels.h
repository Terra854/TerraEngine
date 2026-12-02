// Detached finite-depth wave primitives. No scene, camera, jobs or GPU access.
#pragma once
#include "Core/Export.h"
#include <glm/vec2.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace TerraEngine::Water
{
	inline constexpr std::size_t kMaximumWaveProfileRows = 4096u;
	inline constexpr std::size_t kMaximumAmbientWaveComponents = 64u;
	enum class WaveReason : std::uint8_t { None, InvalidInput, DispersionFailure, TurningRay, InputLimit, OutsideProfile };
	enum class WaveBand : std::uint8_t { Swell, Wind };
	template<class T> struct WaveResult
	{
		WaveReason reason = WaveReason::None;
		std::optional<T> value;
		[[nodiscard]] bool Succeeded() const noexcept { return reason == WaveReason::None && value.has_value(); }
	};
	struct WaveSource
	{
		WaveBand band = WaveBand::Swell;
		double angularFrequency = 1.0; // Radians/second; conserved across depth.
		double amplitudeMetres = 0.1;
		glm::dvec2 direction{1.0,0.0}; // +X is cross-shore; +Y is alongshore.
		double phaseRadians = 0.0;
	};
	struct WaveLimits
	{
		double maximumSteepness = 0.35; // ka, not height/wavelength.
		double maximumHeightDepthRatio = 0.78; // H/h; amplitude = H/2.
		double maximumShoalingGain = 4.0;
	};
	struct WaveDispersion { double waveNumber=0.0, phaseSpeed=0.0, groupSpeed=0.0; };
	struct WaveDepthRow { double distanceMetres=0.0, depthMetres=1.0; };
	struct PreparedWaveRow
	{
		double distanceMetres=0.0, depthMetres=0.0;
		double crossWaveNumber=0.0, spatialPhase=0.0;
		double amplitudeMetres=0.0, amplitudeSlope=0.0;
	};
	struct PreparedWave
	{
		WaveBand band = WaveBand::Swell;
		double angularFrequency=0.0, alongWaveNumber=0.0, phaseRadians=0.0;
		std::vector<PreparedWaveRow> rows;
	};
	struct WaveSample
	{
		double heightMetres=0.0;
		glm::dvec2 heightGradient{0.0};
		double verticalVelocityMetresPerSecond=0.0; // d(height)/dt; not mean flow.
		glm::dvec2 phaseGradient{0.0};
	};
	// Static terms of an individual prepared wave at a given position. The
	// temporal phase can then be applied independently of these metric terms.
	struct PreparedWaveSpatialSample
	{
		double amplitude = 0.0, amplitudeDerivative = 0.0, phase = 0.0;
		glm::dvec2 phaseGradient{0.0};
	};
	[[nodiscard]] TERRAENGINE_API WaveResult<WaveDispersion> SolveWaveDispersion(double omega,double depth,double gravity=9.80665) noexcept;
	// Single row gives an unbounded uniform-depth plane. Profiles have >=2 rows
	// with strictly increasing distances, fixed parallel depth contours and +X
	// propagation. Cross-shore phase is an integral, never k(x)*x.
	[[nodiscard]] TERRAENGINE_API WaveResult<PreparedWave> PrepareUniformWave(const WaveSource&,double referenceDepth,double localDepth,const WaveLimits& = {});
	[[nodiscard]] TERRAENGINE_API WaveResult<PreparedWave> PrepareWaveDepthProfile(const WaveSource&,std::span<const WaveDepthRow>,const WaveLimits& = {});
	[[nodiscard]] WaveResult<PreparedWaveSpatialSample> SamplePreparedWaveSpatial(
		const PreparedWave&, glm::dvec2 bodyLocalPosition) noexcept;
	[[nodiscard]] TERRAENGINE_API WaveResult<WaveSample> SamplePreparedWave(const PreparedWave&,glm::dvec2 bodyLocalPosition,double seconds) noexcept;
	// Prepared swell/wind arrays stay independent. Still ignores ambient waves;
	// local disturbance and mean-current composition are a different owner seam.
	[[nodiscard]] TERRAENGINE_API WaveResult<WaveSample> SampleAmbientWaves(std::span<const PreparedWave> swell,
		std::span<const PreparedWave> wind,glm::dvec2 bodyLocalPosition,double seconds,bool still) noexcept;
}
