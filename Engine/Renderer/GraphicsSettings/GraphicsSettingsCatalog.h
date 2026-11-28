// GraphicsSettingsCatalog.h - Pure discovery and native/profile value mapping.
#pragma once
#include "Core/Export.h"
#include "GraphicsSettingsTypes.h"
#include <string_view>
struct RenderSettings;

namespace TerraEngine::Renderer::GraphicsSettings
{
	// These exported profile fields currently have no renderer consumer. Keeping
	// them separate prevents authoring metadata from masquerading as live scale.
	struct GraphicsProfileMetadata
	{
		std::uint32_t textureBudgetMegabytes = 512;
		float resolutionScale = 1.0f;
	};
	// The protected caller copies these existing scene/component values. This
	// catalog never resolves or changes live authored scene storage itself.
	struct GraphicsSceneSkyValues
	{
		float sceneIndirectStrength = 1.0f;
		float sceneAmbientOcclusionStrength = 1.0f;
		std::uint32_t sceneAmbientOcclusionQuality = 2;
		float skyExposure = 0.7f;
	};
	// Copied capabilities belong to one logical-device generation. A shading
	// rate code occupies the corresponding bit in each exact sample-count mask.
	struct GraphicsCameraRasterCapabilities
	{
		std::uint64_t backendResourceGeneration = 0;
		bool coverage4Qualified = false;
		bool sampleZeroMotion4Qualified = false;
		bool vrsAttachmentQualified = false;
		std::uint32_t rateCodeMask1 = 0;
		std::uint32_t rateCodeMask4 = 0;
		std::uint32_t tileWidth = 0;
		std::uint32_t tileHeight = 0;
		std::uint32_t maxRateImageWidth = 0;
		std::uint32_t maxRateImageHeight = 0;
	};
	enum class GraphicsRasterQualification
	{
		Qualified, StaleDevice, InvalidExtent, Coverage4Unavailable, Motion4Unavailable,
		VrsAttachmentUnavailable, VrsRatePairUnavailable, VrsExtentUnavailable
	};
	struct GraphicsCatalogCapabilities
	{
		bool vrsSupported = false;
		bool validationSupported = false;
		bool developmentDiagnostics = false;
		bool postProcessColorSupported = false;
		std::uint32_t maxShadowResolution = 16384;
		std::uint32_t maxAnisotropy = 16;
		std::uint32_t maxUploadedLights = 1024;
		std::uint32_t maxShadowFilteringSize = 31;
		// Actual native qualification supplies independent mode bits. Off needs
		// no effect resources; absent implementations remain unavailable.
		std::uint32_t spatialAAModeMask = 1u;
		// These flags are independent native implementation qualifications, not
		// physical-device feature guesses. Unimplemented variants stay unavailable.
		bool msaa4Supported = false;
		bool taaSupported = false;
		bool temporalUpscalingSupported = false;
		bool temporalSharpeningSupported = false;
		// Each bit requires its own actually installed native pass and inputs.
		std::uint32_t postProcessEffectMask = 0u;
		GraphicsCameraRasterCapabilities cameraRaster;
	};
	// Defaults must be the resolved authored baseline, not a transient override;
	// reset then inherits the correct project/profile values.
	std::vector<GraphicsSettingDescriptor> BuildGraphicsSettingsCatalog(
		const RenderSettings& authoredDefaults, bool authoredTaskCulling,
		const GraphicsProfileMetadata& authoredProfile, const GraphicsSceneSkyValues& authoredSceneSky,
		const GraphicsCatalogCapabilities& capabilities);
	// These pure validators consume copied metadata only. A known wire mode that
	// is absent from the captured options is unsupported, rather than malformed.
	GraphicsRequestReason ValidateSpatialAAValue(const GraphicsSettingDescriptor&, const GraphicsValue&) noexcept;
	bool IsGraphicsAASetting(GraphicsSettingId) noexcept;
	inline constexpr bool IsCameraPostProcessSetting(GraphicsSettingId id) noexcept
	{
		return id == GraphicsSettingId::VariableRateShading || id >= GraphicsSettingId::AntiAliasingMode;
	}
	GraphicsRequestReason ValidateGraphicsAASettingValue(const GraphicsSettingDescriptor&, const GraphicsValue&) noexcept;
	struct GraphicsAAConfiguration
	{
		GraphicsAntiAliasingMode antiAliasing = GraphicsAntiAliasingMode::Off;
		GraphicsUpscalingMode upscaling = GraphicsUpscalingMode::Off;
		float internalScale = 1.0f;
		float sharpening = 0.0f;
		std::uint32_t sampleCount = 1u;
		bool variableRateShading = false;

		// A tuple can request one history and a separate spatial pass. Deriving
		// these aspects does not certify that a native camera can execute them.
		[[nodiscard]] bool UsesTemporalResolve() const noexcept
		{
			return upscaling == GraphicsUpscalingMode::Temporal || antiAliasing == GraphicsAntiAliasingMode::TAA;
		}
		[[nodiscard]] GraphicsAntiAliasingMode SpatialFilter() const noexcept
		{
			switch (antiAliasing)
			{
			case GraphicsAntiAliasingMode::FXAA:
			case GraphicsAntiAliasingMode::SMAA:
			case GraphicsAntiAliasingMode::CMAA2: return antiAliasing;
			default: return GraphicsAntiAliasingMode::Off;
			}
		}
	};
	// Decode the copied settings and derive extent/sample requirements. The
	// output stays unchanged on failure. Physical eligibility is checked later.
	GraphicsRequestReason DeriveGraphicsAAConfiguration(std::span<const GraphicsSettingValue>, GraphicsAAConfiguration&) noexcept;
	// Exact resource factories still verify their selected framebuffer formats and
	// usages before activation, after this copy-only device/extent policy check.
	TERRAENGINE_API GraphicsRasterQualification QualifyGameViewRasterConfiguration(const GraphicsAAConfiguration&,
		const GraphicsCameraRasterCapabilities&, std::uint64_t expectedBackendGeneration,
		std::uint32_t rasterWidth, std::uint32_t rasterHeight) noexcept;
	const char* GraphicsRasterQualificationDetail(GraphicsRasterQualification) noexcept;
	// Resolve the logical configuration. Only an exact native view may certify
	// support for the resulting samples, reconstruction and rate attachment.
	GraphicsRequestReason ResolveGraphicsAAConfiguration(std::span<const GraphicsSettingValue>, GraphicsAAConfiguration&) noexcept;
	// Zero remains a not-yet-bound native extent. Half scale rounds down and
	// clamps nonzero surfaces to one pixel; the backend uses this same rule.
	std::uint32_t ResolveGraphicsAAInternalDimension(std::uint32_t outputDimension, const GraphicsAAConfiguration&) noexcept;
	// Validate the whole resolved candidate so a mixed batch cannot bypass the
	// native-size, single-sample realization contract through a second field.
	GraphicsRequestReason ValidateSpatialAAConfiguration(std::span<const GraphicsSettingValue>, std::uint32_t sampleCount) noexcept;
	const GraphicsSettingDescriptor* FindGraphicsSetting(std::span<const GraphicsSettingDescriptor>, GraphicsSettingId) noexcept;
	const GraphicsSettingDescriptor* FindGraphicsSetting(std::span<const GraphicsSettingDescriptor>, std::string_view) noexcept;
	std::vector<GraphicsSettingValue> CaptureNativeGraphicsSettings(const RenderSettings&, bool taskCulling,
		const GraphicsProfileMetadata&, const GraphicsSceneSkyValues&);
	// This pure adapter validates/mutates copied native/profile state atomically.
	// It does not authorize an activation: the controller separately rejects
	// unavailable/profile/startup writes in an ordinary live request.
	bool ApplyNativeGraphicsSettings(std::span<const GraphicsSettingValue>,
		std::span<const GraphicsSettingDescriptor>, RenderSettings& inOutSettings,
		bool& inOutTaskCulling, GraphicsProfileMetadata& inOutProfile, std::string& reason);
	// Preserve v1: named tiers touch exactly thirteen native fields; Custom is
	// a successful no-op. Runtime definitions retain VRS in that same footprint.
	bool ApplyLegacyQualityPreset(RenderSettings&, QualityPreset) noexcept;
	std::vector<GraphicsPresetDefinition> BuildGraphicsPresetDefinitions();
}
