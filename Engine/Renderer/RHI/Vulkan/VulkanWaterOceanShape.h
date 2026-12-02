// Pure native-admission draft. It allocates no Vulkan object and records no GPU
// success. The protected caller must join actual upload/pipeline owners later.
#pragma once
#include "Water/WaterOutdoorPreparation.h"
#include "Water/WaterWaveKernels.h"
#include "Water/WaterWaveField.h"
#include "Renderer/RHI/Vulkan/WaterShaderAbi.h"
#include <span>
namespace TerraEngine::Renderer::Vulkan
{
	enum class OceanShapeMode : std::uint32_t {LegacyFinite=0,Unbounded=1,RectangleUnion=2};
	enum class OceanShapeReason : std::uint8_t
	{
		None,StaleOwner,InvalidDepth,WorldCoordinateFailure,UnsafeLocalRange,
		UnsupportedSampledDepth,RequiresQualifiedFp64Coverage,ExclusionShapeUnsupported,
		ExclusionBudget,WaveProvenanceMissing,WaveProvenanceStale,MovingTopVolumeUnsupported
		,ApproximateShapeVolumeUnsupported
	};
	[[nodiscard]] inline const char* OceanShapeReasonText(OceanShapeReason reason) noexcept
	{
		switch(reason)
		{
		case OceanShapeReason::None:return "ready";
		case OceanShapeReason::StaleOwner:return "stale body or publication owner";
		case OceanShapeReason::InvalidDepth:return "invalid or unrepresentable positive depth";
		case OceanShapeReason::WorldCoordinateFailure:return "invalid canonical world position";
		case OceanShapeReason::UnsafeLocalRange:return "sea, bottom or exclusion exceeds native local range";
		case OceanShapeReason::UnsupportedSampledDepth:return "sampled Ocean depth needs a dedicated native family";
		case OceanShapeReason::RequiresQualifiedFp64Coverage:return "exclusion needs genuinely qualified FP64 coverage";
		case OceanShapeReason::ExclusionShapeUnsupported:return "this native family supports rectangular exclusions only";
		case OceanShapeReason::ExclusionBudget:return "native exclusion budget exceeded";
		case OceanShapeReason::WaveProvenanceMissing:return "sealed wave provenance is missing";
		case OceanShapeReason::WaveProvenanceStale:return "sealed wave owner or water time is stale";
		case OceanShapeReason::MovingTopVolumeUnsupported:return "moving Ocean top needs clipped wet-surface rays";
		case OceanShapeReason::ApproximateShapeVolumeUnsupported:return "surface optical approximations do not certify a water volume";
		default:return "unknown Ocean shape reason";
		}
	}
	struct OceanWaveProvenance
	{
		// Parent's sealed producer must bind these to its actual retained wave
		// owner. The native gate compares the exact body.waveField pointer.
		std::shared_ptr<const Water::WaterSurfaceState> state;
		std::shared_ptr<const Water::WaterPreparedBody> body;
		Water::WaterTime time{};
		std::shared_ptr<const Water::WaterPreparedWaveField> owner;
	};
	struct OceanNativeShape
	{
		std::shared_ptr<const Water::WaterSurfaceState> state;
		std::shared_ptr<const Water::WaterPreparedBody> body;
		Scene::WorldPosition reference{},seaPosition{},bottomPosition{};
		OceanShapeMode mode=OceanShapeMode::Unbounded;
		float seaLocalY=0,bottomLocalY=0;
		double seaLocalMetres=0,bottomLocalMetres=0; // Exact CPU range decisions.
		bool surfaceOnly=false;
		// Bit0 conservative rectangle expansion, bit1 sampled-depth maximum,
		// bit2 depth bounded beyond all optical segments, bit3 distant-region cull.
		std::uint32_t approximationFlags=0;
		double maximumLateralExpansionMetres=0,queryRadiusMetres=0,maximumSegmentMetres=0,maximumLocalCoordinateMetres=0;
		// minX,minZ,maxX,maxZ in exact qualified native frame space; never an outer.
		std::vector<WaterDraft::Float4> rectangles;
	};
	struct OceanNativeShapeResult
	{
		OceanShapeReason reason=OceanShapeReason::None;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		std::shared_ptr<const OceanNativeShape> shape;
		[[nodiscard]] bool Succeeded() const noexcept {return reason==OceanShapeReason::None&&bool(shape);}
	};
	[[nodiscard]] OceanNativeShapeResult PrepareOceanNativeShape(std::shared_ptr<const Water::WaterSurfaceState>,
		std::shared_ptr<const Water::WaterPreparedBody>,const Scene::WorldPosition& reference);
	// Loose optical rays only. Actual visible wet geometry remains independently
	// qualified; this never upgrades a surface approximation to strict volume.
	[[nodiscard]] OceanNativeShapeResult PrepareOceanSurfaceShape(std::shared_ptr<const Water::WaterSurfaceState>,
		std::shared_ptr<const Water::WaterPreparedBody>,const Scene::WorldPosition& reference,double maximumSegmentMetres,double maximumLocalCoordinateMetres=Scene::kTransformSpaceMaximumRelativeRadiusMetres);
	[[nodiscard]] OceanShapeReason QualifyStillOceanVolume(const OceanNativeShape&,const OceanWaveProvenance*);
	// Cold-path marker qualification against actual compiled SPIR-V. FP64 is
	// intentionally not admitted by this family; it needs its own real binding.
	[[nodiscard]] bool QualifiesOceanShapeShader(std::span<const std::uint32_t>,OceanShapeMode) noexcept;
	[[nodiscard]] bool OceanRectangleWet(const OceanNativeShape&,glm::dvec2 nativePoint) noexcept;
	// Analytic independent-medium helper used by focused CPU regression. The
	// equivalent bounded shader integrates the UNION, not summed polygon winding.
	[[nodiscard]] double OceanRectangleWetLength(const OceanNativeShape&,glm::dvec2 origin,glm::dvec2 direction,double begin,double end);
}
