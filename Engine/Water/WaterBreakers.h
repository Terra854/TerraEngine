// Exact component-phase observations over retained wave/body owners.
#pragma once
#include "Water/WaterOutdoorPreparation.h"
namespace TerraEngine::Water
{
	enum class WaterCrestReason : std::uint8_t {None,InvalidInput,Stale,OutsideProfile,Dry,SampleFailure};
	struct WaterCrestPhaseKey
	{
		WaveBand band=WaveBand::Swell;
		std::uint32_t componentIndex=0;
		std::int64_t ordinal=0; // The same integer phase label follows one crest.
		double alongshoreMetres=0; // Relative to the actual prepared field anchor.
	};
	struct WaterCrestObservation
	{
		std::shared_ptr<const WaterSurfaceState> publication;
		std::shared_ptr<const WaterPreparedBody> body;
		std::shared_ptr<const WaterPreparedWaveField> field;
		WaterCrestPhaseKey key;
		Scene::WorldPosition phasePosition;
		WaterStillSample surface; // Actual combined field, not a component substitute.
		glm::dvec2 phaseGradient{0};
		double wavelengthMetres=0,normalPhaseSpeedMetresPerSecond=0;
		double componentAmplitudeMetres=0,componentSteepness=0; // Prepared component, before shared local attenuation.
		double angleToCrossShoreNormalRadians=0,phaseResidualRadians=0;
	};
	struct WaterCrestResult
	{
		WaterCrestReason reason=WaterCrestReason::InvalidInput;
		std::optional<WaterCrestObservation> observation;
	};
	// Solve the real prepared integral phase, not an image peak or camera-local
	// label. Outside a measured profile is explicit; no endpoint phase is guessed.
	// This records CPU phase geometry only. Native visibility and actual spilling
	// require separate original-frame evidence and must never be inferred here.
	[[nodiscard]] TERRAENGINE_API WaterCrestResult ObserveWaterCrestPhase(
		std::shared_ptr<const WaterSurfaceState>,std::shared_ptr<const WaterPreparedBody>,
		const WaterTime& expected,const WaterCrestPhaseKey&);
}
