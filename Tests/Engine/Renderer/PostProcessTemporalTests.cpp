// Coverage/temporal settings contracts. These headless tests use the real typed
// catalog/controller; installed native fixtures separately prove raster draws,
// actual samples/extents, motion, history and image quality on the device.
#include "TestHarness.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsController.h"
#include "Renderer/RenderTypes.h"
#include "Renderer/Graph/RenderGraph.h"
#include "Renderer/Graph/RenderFrameSnapshot.h"

#include <algorithm>
#include <array>
#include <limits>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Renderer::GraphicsSettings;
		GraphicsCatalogCapabilities QualifiedCapabilities()
		{
			GraphicsCatalogCapabilities capabilities;
			capabilities.spatialAAModeMask = 15u;
			capabilities.msaa4Supported = capabilities.taaSupported = true;
			capabilities.temporalUpscalingSupported = capabilities.temporalSharpeningSupported = true;
			return capabilities;
		}

		GraphicsCameraRasterCapabilities QualifiedRaster()
		{
			GraphicsCameraRasterCapabilities c; c.backendResourceGeneration = 4u;
			c.coverage4Qualified = c.sampleZeroMotion4Qualified = c.vrsAttachmentQualified = true;
			c.rateCodeMask1 = c.rateCodeMask4 = 1u | (1u << 5u);
			c.tileWidth = c.tileHeight = 16u; c.maxRateImageWidth = c.maxRateImageHeight = 64u;
			return c;
		}

		std::vector<GraphicsSettingValue> Tuple(std::uint32_t aa, std::uint32_t upscale, float scale)
		{
			return {{GraphicsSettingId::AntiAliasingMode, aa}, {GraphicsSettingId::UpscalingMode, upscale},
				{GraphicsSettingId::InternalResolutionScale, scale}};
		}

		bool Option(std::span<const GraphicsSettingDescriptor> catalog, GraphicsSettingId id, GraphicsValue value)
		{
			const auto* descriptor = FindGraphicsSetting(catalog, id);
			return descriptor && ValidateGraphicsAASettingValue(*descriptor, value) == GraphicsRequestReason::None;
		}

		struct TemporalFixture
		{
			std::vector<GraphicsSettingDescriptor> catalog;
			std::array<GraphicsTarget, 2> targets{};
			GraphicsPreparationContext context;
			GraphicsSettingsController controller;

			explicit TemporalFixture(GraphicsCatalogCapabilities capabilities = QualifiedCapabilities())
			{
				RenderSettings defaults{};
				defaults.variableRateShading = 0u;
				catalog = BuildGraphicsSettingsCatalog(defaults, true, {}, {}, capabilities);
				GraphicsCameraTarget camera;
				camera.cameraId[0] = 21u; camera.sceneGeneration = 22u;
				camera.objectLifetimeGeneration = 23u; camera.componentGeneration = 24u; camera.bindingGeneration = 25u;
				targets[1].scope = GraphicsScope::Camera; targets[1].camera = camera;
				targets[1].view = GraphicsViewIdentity{RenderViewType::Game, 2u, 26u, RenderOutputKind::GameView};
				context = {{1u, 2u, 3u, 4u}, catalog, targets, 10u};
				controller.Invalidate(context);
				controller.UpdateViewExtent({}, 640u, 360u);
				controller.UpdateViewExtent(targets[1], 640u, 360u);
			}

			GraphicsSettingsRequest Request(std::vector<GraphicsSettingValue> fields, GraphicsTarget target = {}) const
			{
				GraphicsSettingsRequest request;
				request.lifecycle = context.lifecycle; request.target = target; request.patches = std::move(fields);
				const auto current = controller.Snapshot(target);
				request.baseRevision = current ? current->revision : 0u;
				return request;
			}

			GraphicsRequestReceipt Commit(TestContext& test, std::vector<GraphicsSettingValue> fields, GraphicsTarget target = {})
			{
				controller.Enqueue(Request(std::move(fields), target));
				auto candidate = controller.Prepare(context);
				test.Expect(candidate.has_value(), "A qualified typed tuple must prepare.");
				const auto receipt = controller.Publish(std::move(*candidate), context, true, context.lifecycle.backendResourceGeneration);
				test.Expect(receipt.state == GraphicsRequestState::Applied, "A qualified native completion must publish atomically.");
				++context.frameId;
				return receipt;
			}
		};
	}

	void RegisterPostProcessTemporalTests(TestRegistry& registry)
	{
		registry.Add("Renderer.PostProcess.Temporal.Contract.DefaultCapabilitiesDoNotAdvertiseImplementations", [](TestContext& test) {
			TemporalFixture fixture(GraphicsCatalogCapabilities{});
			test.Expect(Option(fixture.catalog, GraphicsSettingId::AntiAliasingMode, std::uint32_t{0})
				&& Option(fixture.catalog, GraphicsSettingId::UpscalingMode, std::uint32_t{0})
				&& Option(fixture.catalog, GraphicsSettingId::InternalResolutionScale, 1.0f), "Legacy inactive defaults must remain usable.");
			test.Expect(!Option(fixture.catalog, GraphicsSettingId::AntiAliasingMode, std::uint32_t{4})
				&& !Option(fixture.catalog, GraphicsSettingId::AntiAliasingMode, std::uint32_t{5})
				&& !Option(fixture.catalog, GraphicsSettingId::UpscalingMode, std::uint32_t{1})
				&& !Option(fixture.catalog, GraphicsSettingId::InternalResolutionScale, 0.5f)
				&& !FindGraphicsSetting(fixture.catalog, GraphicsSettingId::UpscalingSharpness)->available,
				"Device-independent defaults cannot advertise unimplemented coverage or temporal modes.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.TaaAvailabilityIsIndependent", [](TestContext& test) {
			auto capabilities = QualifiedCapabilities();
			TemporalFixture mesh(capabilities);
			test.Expect(Option(mesh.catalog, GraphicsSettingId::AntiAliasingMode, std::uint32_t{4})
				&& Option(mesh.catalog, GraphicsSettingId::AntiAliasingMode, std::uint32_t{5})
				&& Option(mesh.catalog, GraphicsSettingId::UpscalingMode, std::uint32_t{1}), "Native AA and upscaling must remain available on the mesh path.");
			capabilities.taaSupported = false;
			TemporalFixture supported(capabilities);
			test.Expect(Option(supported.catalog, GraphicsSettingId::AntiAliasingMode, std::uint32_t{4})
				&& !Option(supported.catalog, GraphicsSettingId::AntiAliasingMode, std::uint32_t{5})
				&& Option(supported.catalog, GraphicsSettingId::UpscalingMode, std::uint32_t{1}), "Coverage and upscaling must not depend on an unrelated TAA flag.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.RequiredTuplesAndSpatialDefaultsResolve", [](TestContext& test) {
			// Resolve the logical tuple independently from the copied physical
			// qualifier. These settings alone do not prove native GPU execution.
			for(std::uint32_t aa = 0; aa <= 5u; ++aa)
			for(std::uint32_t upscale = 0; upscale <= 1u; ++upscale)
			for(const bool vrs : {false, true}) {
				auto fields = Tuple(aa, upscale, upscale ? 0.5f : 1.0f); fields.push_back({GraphicsSettingId::VariableRateShading, vrs});
				GraphicsAAConfiguration configuration;
				test.Expect(ResolveGraphicsAAConfiguration(fields, configuration) == GraphicsRequestReason::None, "All 24 well-formed logical combinations must resolve without silently replacing a mode.");
				test.Expect(configuration.sampleCount == (aa == 4u ? 4u : 1u)
					&& configuration.UsesTemporalResolve() == (aa == 5u || upscale == 1u)
					&& configuration.SpatialFilter() == (aa >= 1u && aa <= 3u ? static_cast<GraphicsAntiAliasingMode>(aa) : GraphicsAntiAliasingMode::Off), "Coverage, one temporal requirement and spatial filtering must stay independent.");
				test.Expect(QualifyGameViewRasterConfiguration(configuration, QualifiedRaster(), 4u, upscale ? 320u : 640u, upscale ? 180u : 360u) == GraphicsRasterQualification::Qualified,
					"A fully qualified copied raster/rate/motion tuple must not be rejected by an obsolete indexed/mesh mode restriction.");
			}
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.UnrealizableScaleCombinationsAreUnsupported", [](TestContext& test) {
			// These are actual extent/sharpening contract violations, independent
			// of the now-composable coverage, reconstruction and shading choices.
			for(const auto& fields : {Tuple(0u, 0u, 0.5f), Tuple(0u, 1u, 1.0f), Tuple(4u, 1u, 0.75f)}) {
				GraphicsAAConfiguration configuration; configuration.antiAliasing = GraphicsAntiAliasingMode::FXAA;
				test.Expect(ResolveGraphicsAAConfiguration(fields, configuration) == GraphicsRequestReason::Unsupported
					&& configuration.antiAliasing == GraphicsAntiAliasingMode::FXAA, "Unrealizable scale tuples must reject without replacing prior resolved state.");
			}
			auto fields = Tuple(5u, 0u, 1.0f); fields.push_back({GraphicsSettingId::UpscalingSharpness, 0.25f});
			GraphicsAAConfiguration configuration;
			test.Expect(ResolveGraphicsAAConfiguration(fields, configuration) == GraphicsRequestReason::Unsupported, "Upscaler sharpening must not become a native TAA or arbitrary-scale control.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.UnknownAndNonfiniteValuesAreInvalid", [](TestContext& test) {
			TemporalFixture fixture;
			for(const auto field : {GraphicsSettingValue{GraphicsSettingId::AntiAliasingMode, std::uint32_t{6}},
				GraphicsSettingValue{GraphicsSettingId::UpscalingMode, std::uint32_t{2}},
				GraphicsSettingValue{GraphicsSettingId::UpscalingSharpness, std::numeric_limits<float>::quiet_NaN()}})
			{
				const auto* descriptor = FindGraphicsSetting(fixture.catalog, field.id);
				test.Expect(ValidateGraphicsAASettingValue(*descriptor, field.value) == GraphicsRequestReason::InvalidValue, "Unknown enum, wrong variant or nonfinite scalar must be malformed.");
			}
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.ControllerPublishesRequiredSamplesAndExtents", [](TestContext& test) {
			TemporalFixture fixture;
			for(const auto& fields : {Tuple(4u, 0u, 1.0f), Tuple(5u, 0u, 1.0f), Tuple(0u, 1u, 0.5f)})
			{
				fixture.Commit(test, fields);
				const auto snapshot = fixture.controller.Snapshot();
				GraphicsAAConfiguration configuration;
				test.Expect(ResolveGraphicsAAConfiguration(snapshot->values, configuration) == GraphicsRequestReason::None
					&& snapshot->sampleCount == configuration.sampleCount && snapshot->internalWidth == ResolveGraphicsAAInternalDimension(640u, configuration)
					&& snapshot->internalHeight == ResolveGraphicsAAInternalDimension(360u, configuration)
					&& snapshot->outputWidth == 640u && snapshot->outputHeight == 360u,
					"Protected publication must carry canonical derived samples and real output/internal dimensions.");
			}
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.MixedRejectedBatchRetainsOriginalSnapshot", [](TestContext& test) {
			TemporalFixture fixture; fixture.Commit(test, Tuple(0u, 1u, 0.5f)); const auto before = fixture.controller.Snapshot();
			auto fields = Tuple(4u, 1u, 0.75f); fields.push_back({GraphicsSettingId::ShadowFilteringSize, std::uint32_t{7}});
			const auto request = fixture.controller.Enqueue(fixture.Request(std::move(fields)));
			test.Expect(!fixture.controller.Prepare(fixture.context), "An unrealizable three-quarter temporal scale must not produce a native candidate.");
			const auto rejected = fixture.controller.GetReceipt(request.requestId);
			test.Expect(rejected && rejected->reason == GraphicsRequestReason::Unsupported && fixture.controller.Snapshot() == before,
				"A genuine late tuple rejection must roll back earlier valid shadow and coverage fields atomically.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.NativeStartupSeedDerivesCanonicalMetadata", [](TestContext& test) {
			TemporalFixture fixture;
			fixture.controller.RefreshNativeValues(fixture.context, Tuple(4u, 0u, 1.0f), QualityPreset::Custom, 4u);
			test.Expect(fixture.controller.Snapshot()->sampleCount == 4u && fixture.controller.Snapshot()->internalWidth == 640u,
				"A verified startup seed must publish actual coverage samples.");
			fixture.controller.RefreshNativeValues(fixture.context, Tuple(0u, 1u, 0.5f), QualityPreset::Custom, 4u);
			test.Expect(fixture.controller.Snapshot()->sampleCount == 1u && fixture.controller.Snapshot()->internalWidth == 320u
				&& fixture.controller.Snapshot()->internalHeight == 180u, "A verified upscaling seed must publish distinct native internal extents.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.RetiredRasterSettingIsRejected", [](TestContext& test) {
			TemporalFixture fixture;
			const auto retired = static_cast<GraphicsSettingId>(91u);
			const auto before = fixture.controller.Snapshot();
			test.Expect(!FindGraphicsSetting(fixture.catalog, retired), "The removed raster selector must be absent from discovery.");
			const auto queued = fixture.controller.Enqueue(fixture.Request({{retired, std::uint32_t{1}}}));
			test.Expect(!fixture.controller.Prepare(fixture.context), "The retired selector cannot prepare a graphics change.");
			const auto rejected = fixture.controller.GetReceipt(queued.requestId);
			test.Expect(rejected && rejected->reason == GraphicsRequestReason::InvalidSetting && fixture.controller.Snapshot() == before,
				"Writing the retired ID must fail without publishing a new snapshot.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.CameraOwnsIndependentSampleCount", [](TestContext& test) {
			TemporalFixture fixture;
			fixture.Commit(test, Tuple(0u, 0u, 1.0f));
			fixture.Commit(test, {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}}, fixture.targets[1]);
			fixture.controller.Enqueue(fixture.Request(Tuple(4u, 0u, 1.0f)));
			auto candidate = fixture.controller.Prepare(fixture.context); test.Expect(candidate.has_value(), "Game MSAA prepares independently.");
			const auto projected = fixture.controller.ProjectCandidateForView(*candidate, fixture.targets[1]);
			test.Expect(projected.sampleCount == 1u, "Camera FXAA preflight cannot borrow Game MSAA sample metadata.");
			const auto receipt = fixture.controller.Publish(std::move(*candidate), fixture.context, true, 4u);
			test.Expect(receipt.state == GraphicsRequestState::Applied && fixture.controller.Snapshot()->sampleCount == 4u
				&& fixture.controller.Snapshot(fixture.targets[1])->sampleCount == 1u, "Camera and Game sample counts must remain isolated after publication.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.CameraSpatialFilterComposesWithInheritedUpscaling", [](TestContext& test) {
			TemporalFixture fixture; fixture.Commit(test, Tuple(0u, 0u, 1.0f));
			fixture.Commit(test, {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}}, fixture.targets[1]);
			fixture.controller.UpdateViewExtent(fixture.targets[1], 640u, 360u);
			const auto oldCamera = fixture.controller.Snapshot(fixture.targets[1]);
			fixture.controller.Enqueue(fixture.Request(Tuple(0u, 1u, 0.5f)));
			auto candidate = fixture.controller.Prepare(fixture.context); test.Expect(candidate.has_value(), "Inherited upscaling must prepare for a camera with a compatible spatial filter.");
			const auto projected = fixture.controller.ProjectCandidateForView(*candidate, fixture.targets[1]); GraphicsAAConfiguration camera;
			test.Expect(ResolveGraphicsAAConfiguration(projected.values, camera) == GraphicsRequestReason::None && camera.SpatialFilter() == GraphicsAntiAliasingMode::FXAA
				&& camera.UsesTemporalResolve() && camera.sampleCount == 1u, "Camera FXAA follows one inherited temporal reconstruction rather than conflicting with it.");
			const auto receipt = fixture.controller.Publish(std::move(*candidate), fixture.context, true, 4u);
			const auto current = fixture.controller.Snapshot(fixture.targets[1]);
			test.Expect(receipt.state == GraphicsRequestState::Applied && current != oldCamera && current->sampleCount == 1u
				&& current->internalWidth == 320u && current->outputWidth == 640u && oldCamera->internalWidth == 640u,
				"Protected publication must update the complete camera projection while retained native snapshots remain immutable.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.RuntimeResizeAdoptsOnlyExactNativeHistory", [](TestContext& test) {
			TemporalFixture fixture;
			auto& target = fixture.targets[1];
			target.view->outputKind = RenderOutputKind::MainRuntimeView;
			fixture.controller.Invalidate(fixture.context);
			fixture.Commit(test, Tuple(0u, 1u, 0.5f));
			const auto prior = fixture.controller.Snapshot(target);
			// A replacement backend retains the selected tuple. Its first real
			// temporal frame must qualify the current resources for this view.
			++fixture.context.lifecycle.backendResourceGeneration;
			fixture.controller.Invalidate(fixture.context);
			fixture.controller.RefreshNativeValues(fixture.context, {},
				fixture.controller.Snapshot()->preset.value_or(QualityPreset::Custom));
			const auto canonical = fixture.controller.Snapshot();
			const auto stale = fixture.controller.Snapshot(target);
			test.Expect(stale->postProcessResourceGeneration == prior->postProcessResourceGeneration
				&& stale->postProcessResourceGeneration != stale->lifecycle.backendResourceGeneration,
				"The new view must initially retain the retired resource certificate.");
			const Renderer::GraphicsCameraCandidateIdentity accepted{target, fixture.context.lifecycle,
				stale->revision, 320u, 180u, 641u, 361u, 7u, 8u};
			auto fallback = accepted;
			fallback.historyCompatibilityGeneration = 0u;
			fixture.controller.UpdateViewExtent(target, 641u, 361u, &fallback);
			const auto unqualified = fixture.controller.Snapshot(target);
			auto retired = accepted;
			--retired.lifecycle.backendResourceGeneration;
			fixture.controller.UpdateViewExtent(target, 641u, 361u, &retired);
			auto mismatched = accepted;
			++mismatched.internalWidth;
			fixture.controller.UpdateViewExtent(target, 641u, 361u, &mismatched);
			test.Expect(unqualified->postProcessResourceGeneration == stale->postProcessResourceGeneration
				&& fixture.controller.Snapshot(target) == unqualified,
				"Fallback, retired, and wrong-extent captures must leave temporal resources unqualified.");
			fixture.controller.UpdateViewExtent(target, 641u, 361u, &accepted);
			const auto adopted = fixture.controller.Snapshot(target);
			fixture.controller.Invalidate(fixture.context);
			test.Expect(adopted != unqualified && adopted->revision == stale->revision
				&& adopted->postProcessResourceGeneration == fixture.context.lifecycle.backendResourceGeneration
				&& fixture.controller.Snapshot(target) == adopted && fixture.controller.Snapshot() == canonical,
				"An exact native history receipt must persist for this camera view without publishing a new Game settings revision.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.NativeAndHalfExtentBoundaryRules", [](TestContext& test) {
			// The backend and copied configuration must share exact integer floor
			// rules, including an unbound zero size and very large odd dimensions.
			GraphicsAAConfiguration native, half;
			test.Expect(DeriveGraphicsAAConfiguration(Tuple(0u, 0u, 1.0f), native) == GraphicsRequestReason::None
				&& DeriveGraphicsAAConfiguration(Tuple(0u, 1u, 0.5f), half) == GraphicsRequestReason::None, "Both supported extent configurations must derive.");
			const std::array<std::array<std::uint32_t, 2>, 8> dimensions{{{0u, 0u}, {1u, 1u}, {2u, 1u}, {3u, 1u},
				{640u, 320u}, {641u, 320u}, {361u, 180u}, {std::numeric_limits<std::uint32_t>::max(), 2147483647u}}};
			for(const auto& row : dimensions) {
				test.Expect(ResolveGraphicsAAInternalDimension(row[0], native) == row[0], "Native scale must preserve the complete output dimension.");
				test.Expect(ResolveGraphicsAAInternalDimension(row[0], half) == row[1], "Half scale must floor odd dimensions, preserve zero and clamp nonzero sizes to one.");
			}
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.PublishedMetadataMatchesDerivedConfiguration", [](TestContext& test) {
			// This tests existing accepted native tuples only. It must not certify
			// combinations whose renderer realization is deferred to later phases.
			for(const auto size : {std::array<std::uint32_t, 2>{640u, 360u}, {641u, 361u}})
			for(std::uint32_t aa = 0u; aa <= 6u; ++aa) {
				TemporalFixture fixture; fixture.controller.UpdateViewExtent({}, size[0], size[1]);
				const auto fields = aa == 6u ? Tuple(0u, 1u, 0.5f) : Tuple(aa, 0u, 1.0f);
				const auto receipt = fixture.Commit(test, fields); const auto snapshot = fixture.controller.Snapshot();
				GraphicsAAConfiguration derived;
				test.Expect(DeriveGraphicsAAConfiguration(snapshot->values, derived) == GraphicsRequestReason::None
					&& receipt.state == GraphicsRequestState::Applied && snapshot->sampleCount == derived.sampleCount
					&& snapshot->outputWidth == size[0] && snapshot->outputHeight == size[1]
					&& snapshot->internalWidth == ResolveGraphicsAAInternalDimension(size[0], derived)
					&& snapshot->internalHeight == ResolveGraphicsAAInternalDimension(size[1], derived),
					"Protected metadata must match the actual output extent and the shared logical sample/scale derivation.");
			}
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.ExactRasterCapabilityQualification", [](TestContext& test) {
			GraphicsAAConfiguration temporal4, rate1, rate4;
			auto four = Tuple(4u, 1u, 0.5f); test.Expect(DeriveGraphicsAAConfiguration(four, temporal4) == GraphicsRequestReason::None, "Four-sample temporal input is a logical configuration.");
			auto values = Tuple(0u, 0u, 1.0f); values.push_back({GraphicsSettingId::VariableRateShading, true});
			test.Expect(DeriveGraphicsAAConfiguration(values, rate1) == GraphicsRequestReason::None, "Single-sample VRS must derive.");
			values = four; values.push_back({GraphicsSettingId::VariableRateShading, true});
			test.Expect(DeriveGraphicsAAConfiguration(values, rate4) == GraphicsRequestReason::None, "Four-sample VRS/temporal must derive.");
			const auto qualify = [&](const auto& plan, const auto& caps, std::uint64_t generation = 4u, std::uint32_t width = 320u, std::uint32_t height = 180u) {
				return QualifyGameViewRasterConfiguration(plan, caps, generation, width, height);
			};
			auto caps = QualifiedRaster();
			test.Expect(qualify(temporal4, caps) == GraphicsRasterQualification::Qualified, "Actual copied four-sample motion support qualifies the combined configuration.");
			test.Expect(qualify(temporal4, caps, 5u) == GraphicsRasterQualification::StaleDevice, "Old-device support cannot qualify a replacement backend.");
			test.Expect(qualify(rate1, caps, 4u, 0u) == GraphicsRasterQualification::InvalidExtent, "An absent raster extent cannot qualify resources.");
			caps.coverage4Qualified = false; test.Expect(qualify(temporal4, caps) == GraphicsRasterQualification::Coverage4Unavailable, "Independent TAA/upscaler flags cannot certify missing four-sample attachments.");
			caps = QualifiedRaster(); caps.sampleZeroMotion4Qualified = false;
			test.Expect(qualify(temporal4, caps) == GraphicsRasterQualification::Motion4Unavailable, "Temporal four-sample coverage requires sample-aligned motion and depth.");
			GraphicsAAConfiguration native4; test.Expect(DeriveGraphicsAAConfiguration(Tuple(4u, 0u, 1.0f), native4) == GraphicsRequestReason::None
				&& qualify(native4, caps) == GraphicsRasterQualification::Qualified, "Standalone coverage does not require a temporal motion variant.");
			caps = QualifiedRaster(); caps.vrsAttachmentQualified = false;
			test.Expect(qualify(rate1, caps) == GraphicsRasterQualification::VrsAttachmentUnavailable, "VRS needs its actual attachment/compute qualification.");
			caps = QualifiedRaster(); caps.rateCodeMask4 = 1u;
			test.Expect(qualify(rate1, caps) == GraphicsRasterQualification::Qualified && qualify(rate4, caps) == GraphicsRasterQualification::VrsRatePairUnavailable, "A coarse one-sample rate cannot be borrowed for four-sample coverage.");
			caps.rateCodeMask4 = (1u << 5u); test.Expect(qualify(rate4, caps) == GraphicsRasterQualification::VrsRatePairUnavailable, "Coarse support without a fine initial seed is not sufficient.");
			caps.rateCodeMask4 = 1u | (1u << 31u); test.Expect(qualify(rate4, caps) == GraphicsRasterQualification::VrsRatePairUnavailable, "Reserved rate codes do not count as queried legal coarse rates.");
			caps = QualifiedRaster(); caps.maxRateImageWidth = 40u;
			test.Expect(qualify(rate1, caps, 4u, 640u, 360u) == GraphicsRasterQualification::Qualified
				&& qualify(rate1, caps, 4u, 641u, 360u) == GraphicsRasterQualification::VrsExtentUnavailable, "Odd raster sizes must ceil-divide into actual device rate tiles.");
			caps.tileWidth = 0u; test.Expect(qualify(rate1, caps) == GraphicsRasterQualification::VrsAttachmentUnavailable, "A missing device tile shape cannot enable VRS.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.PhysicalPreparationFailureRetainsEveryAffectedView", [](TestContext& test) {
			TemporalFixture fixture; fixture.Commit(test, Tuple(0u, 0u, 1.0f));
			fixture.Commit(test, {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}}, fixture.targets[1]);
			const auto gameBefore = fixture.controller.Snapshot(), cameraBefore = fixture.controller.Snapshot(fixture.targets[1]);
			auto fields = Tuple(4u, 1u, 0.5f); fields.push_back({GraphicsSettingId::ShadowFilteringSize, std::uint32_t{7}});
			const auto submitted = fixture.controller.Enqueue(fixture.Request(fields)); auto candidate = fixture.controller.Prepare(fixture.context);
			test.Expect(candidate.has_value(), "A logically valid combined request must reach exact backend qualification.");
			GraphicsAAConfiguration derived; test.Expect(DeriveGraphicsAAConfiguration(candidate->snapshot.values, derived) == GraphicsRequestReason::None, "The backend receives the same complete derived request.");
			auto unavailable = QualifiedRaster(); unavailable.sampleZeroMotion4Qualified = false;
			test.Expect(QualifyGameViewRasterConfiguration(derived, unavailable, 4u, 320u, 180u) == GraphicsRasterQualification::Motion4Unavailable,
				"The rejection must come from a genuine exact physical capability failure.");
			test.Expect(fixture.controller.Snapshot() == gameBefore && fixture.controller.Snapshot(fixture.targets[1]) == cameraBefore, "Preparation must not expose any affected field or camera projection.");
			const auto rejected = fixture.controller.Publish(std::move(*candidate), fixture.context, false, 0u, GraphicsRequestReason::Unsupported);
			test.Expect(rejected.requestId == submitted.requestId && rejected.state == GraphicsRequestState::Rejected && rejected.reason == GraphicsRequestReason::Unsupported
				&& fixture.controller.Snapshot() == gameBefore && fixture.controller.Snapshot(fixture.targets[1]) == cameraBefore, "A real rejected candidate must preserve every immutable owner and earlier valid shadow field.");
		});

		registry.Add("Renderer.PostProcess.Temporal.Contract.SingleTemporalResolvePrecedesOutputFilter", [](TestContext& test) {
			for(std::uint32_t aa = 0u; aa <= 5u; ++aa) {
				GraphicsSettingsSnapshot settings; settings.lifecycle = {1u, 2u, 3u, 4u}; settings.postProcessResourceGeneration = 4u;
				settings.values = Tuple(aa, 1u, 0.5f); settings.sampleCount = aa == 4u ? 4u : 1u;
				settings.internalWidth = 320u; settings.internalHeight = 180u; settings.outputWidth = 640u; settings.outputHeight = 360u;
				const auto plan = Renderer::BuildPostProcessGraphSettings(settings);
				test.Expect(plan.executionAvailable && plan.temporalResolve && plan.spatialAA == (aa >= 1u && aa <= 3u)
					&& plan.internalSize == glm::uvec2(320u, 180u) && plan.outputSize == glm::uvec2(640u, 360u), "The graph must derive the same combined processing plan from the accepted typed snapshot.");
				Renderer::RenderFrameSnapshot frame; frame.viewRequests.push_back({RenderOutputKind::GameView, RenderViewType::Game, {640u, 360u}, 2u});
				auto passes = Renderer::BuildDefaultRenderPasses(frame, {}); Renderer::AppendPostProcessRenderPasses(passes, frame.viewRequests.front(), plan);
				const auto temporal = std::find_if(passes.begin(), passes.end(), [](const auto& p) { return p.postProcessKind == Renderer::PostProcessPassKind::TemporalResolve; });
				test.Expect(std::count_if(passes.begin(), passes.end(), [](const auto& p) { return p.postProcessKind == Renderer::PostProcessPassKind::TemporalResolve; }) == 1,
					"TAA plus temporal upscaling must not record two temporal accumulation stages.");
				const auto filters = std::count_if(passes.begin(), passes.end(), [](const auto& p) { return p.postProcessKind == Renderer::PostProcessPassKind::SpatialAA; });
				test.Expect(filters == (aa >= 1u && aa <= 3u ? 1 : 0), "Only the selected output spatial filter may follow reconstruction.");
				if(filters) {
					const auto spatial = std::find_if(passes.begin(), passes.end(), [](const auto& p) { return p.postProcessKind == Renderer::PostProcessPassKind::SpatialAA; });
					test.Expect(temporal < spatial && std::find(spatial->dependencies.begin(), spatial->dependencies.end(), temporal->passId) != spatial->dependencies.end(),
						"The output filter must explicitly consume the single temporal resolve before presentation.");
				}
			}
		});

	}
}
