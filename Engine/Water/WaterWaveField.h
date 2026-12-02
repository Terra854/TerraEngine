// Canonical, immutable outdoor wave sources shared by queries and mesh upload.
#pragma once

#include "Water/WaterWaveKernels.h"
#include "Water/WaterTypes.h"

namespace TerraEngine::Water
{
	struct WaterShoreDepth;
	struct WaterPreparedWaveField
	{
		WaterBodyIdentity identity;
		std::uint64_t componentGeneration = 0;
		std::uint64_t transformRevision = 0;
		Scene::WorldPosition anchor;
		std::vector<PreparedWave> swell, wind;
		double maximumDisplacementMetres = 0.0;
		// Cross-shore wave number interpolates linearly between prepared rows.
		// The endpoint maximum bounds every sample for tessellation decisions.
		double maximumSpatialWaveNumber = 0.0;
		bool meanCurrentEnabled = true;
		// Copied immutable physical attenuation; empty channels remain unity.
		std::shared_ptr<const WaterShoreDepth> waveAttenuation;
		// A C1 mask has no finite spectral cutoff. This separate conservative
		// spatial-feature bound never rewrites the authored wave number/phase.
		double maximumAttenuationEdgeMetres = 0.0;


		[[nodiscard]] bool HasDisplacement() const noexcept
		{
			return maximumDisplacementMetres > 0.0;
		}
	};

	struct WaterWaveFieldInput
	{
		std::span<const WaveSource> swell, wind;
		std::span<const WaveDepthRow> crossShoreDepth;
		double referenceDepthMetres = 1.0;
		double uniformDepthMetres = 1.0;
		WaveLimits limits;
		bool still = true;
		bool meanCurrentEnabled = true;
		std::shared_ptr<const WaterShoreDepth> waveAttenuation;

	};

	// Phase-independent carrier curvature for a linear-triangle error bound.
	// Authored attenuation keeps its separate feature-refinement region.
	[[nodiscard]] TERRAENGINE_API double BoundWaterWaveHeightCurvature(const WaterPreparedWaveField&) noexcept;

	// Prepare once with the exact authored body and sampled physical depth data.
	[[nodiscard]] TERRAENGINE_API WaveResult<std::shared_ptr<const WaterPreparedWaveField>>
	PrepareWaterWaveField(const WaterPreparedBody&, const Scene::WorldPosition& anchor, const WaterWaveFieldInput&);

	// Wet coverage belongs to the caller. This evaluates the same height, slope
	// and time derivative at the canonical position for rendering and gameplay.
	[[nodiscard]] TERRAENGINE_API WaveResult<WaveSample> SampleWaterWaveField(
		const WaterPreparedWaveField&, const Scene::WorldPosition&, const WaterTime&,
		double depthMetres, const glm::dvec2& depthGradient = {});

	// Geometry-owned separation of the same analytic field into time-invariant
	// vertex terms and two trigonometric factors per authored wave per frame.
	// The cache follows immutable canonical topology and is bounded in bytes.
	struct WaterWaveSpatialBasis
	{
		struct Coefficient { glm::dvec4 cosine, sine; };
		std::vector<double> frequencies;
		std::vector<Coefficient> points;
	};
	using WaterWaveTimeFactors = std::array<glm::dvec2, kMaximumAmbientWaveComponents>;
	[[nodiscard]] TERRAENGINE_API std::shared_ptr<const WaterWaveSpatialBasis> PrepareWaterWaveSpatialBasis(
		const WaterPreparedWaveField&, std::span<const Scene::WorldPosition>, const WaterShoreDepth*, double fallbackDepth);
	[[nodiscard]] TERRAENGINE_API std::optional<WaterWaveTimeFactors> PrepareWaterWaveTimeFactors(
		const WaterWaveSpatialBasis&, const WaterTime&) noexcept;
	[[nodiscard]] TERRAENGINE_API WaveSample ReadWaterWaveSpatialBasis(
		const WaterWaveSpatialBasis&, const WaterWaveTimeFactors&, std::size_t point) noexcept;
}
