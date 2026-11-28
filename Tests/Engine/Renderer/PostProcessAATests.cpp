// PostProcessAATests.cpp - spatial AA publication contracts, without a GPU.
// These cases exercise real controller admission and protected publication using
// copied capabilities. They do not certify shader images, timing, or a device.
#include "TestHarness.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsController.h"
#include "Renderer/RHI/Vulkan/VulkanCameraRasterConfiguration.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessCustom.h"
#include "Renderer/RenderTypes.h"
#include "Tests/Support/PostProcessing/GameViewRateWitnessProtocol.h"

#include <algorithm>
#include <array>
#include <optional>
#include <limits>
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Renderer::GraphicsSettings;

		// Stable wire values deliberately precede the production enum promotion.
		// Keeping their UInt32 representation explicit also checks variant typing.
		constexpr std::uint32_t Off = 0u, FXAA = 1u, SMAA = 2u, CMAA2 = 3u;

		struct AAFixture
		{
			std::array<GraphicsSettingDescriptor, 3> descriptors;
			std::array<GraphicsTarget, 2> targets{};
			GraphicsPreparationContext preparation;
			GraphicsSettingsController controller;

			AAFixture()
			{
				auto& aa = descriptors[0];
				aa.id = GraphicsSettingId::AntiAliasingMode;
				aa.valueKind = GraphicsValueKind::Unsigned32;
				aa.defaultValue = Off;
				aa.options = {Off, FXAA, SMAA, CMAA2};
				aa.activation = GraphicsActivation::Rebuild;
				aa.cameraScope = true;
				auto& scale = descriptors[1];
				scale.id = GraphicsSettingId::InternalResolutionScale;
				scale.valueKind = GraphicsValueKind::Scalar;
				scale.defaultValue = 1.0f;
				scale.minimum = 0.5f;
				scale.maximum = 2.0f;
				scale.activation = GraphicsActivation::Rebuild;
				scale.cameraScope = true;
				auto& filter = descriptors[2];
				filter.id = GraphicsSettingId::ShadowFilteringSize;
				filter.valueKind = GraphicsValueKind::Unsigned32;
				filter.defaultValue = std::uint32_t{3};
				filter.minimum = std::uint32_t{1};
				filter.maximum = std::uint32_t{16};
				for(auto& descriptor : descriptors)
				{
					descriptor.gameScope = true;
					descriptor.available = true;
				}
				GraphicsCameraTarget camera;
				camera.cameraId[0] = 31u;
				camera.sceneGeneration = 32u;
				camera.objectLifetimeGeneration = 33u;
				camera.componentGeneration = 34u;
				camera.bindingGeneration = 35u;
				targets[1].scope = GraphicsScope::Camera;
				targets[1].camera = camera;
				targets[1].view = GraphicsViewIdentity{RenderViewType::Game, 2u, 36u, RenderOutputKind::GameView};
				preparation.lifecycle = {11u, 12u, 13u, 14u};
				preparation.descriptors = descriptors;
				preparation.validTargets = targets;
				preparation.frameId = 51u;
				controller.Invalidate(preparation);
			}

			GraphicsSettingsRequest Request(GraphicsValue mode, GraphicsTarget target = {}) const
			{
				GraphicsSettingsRequest request;
				request.target = target;
				request.lifecycle = preparation.lifecycle;
				const auto current = controller.Snapshot(target);
				request.baseRevision = current ? current->revision : 0u;
				request.patches = {{GraphicsSettingId::AntiAliasingMode, std::move(mode)}};
				return request;
			}
		};

		std::optional<std::uint32_t> Mode(const GraphicsSettingsSnapshot& snapshot)
		{
			const auto found = std::find_if(snapshot.values.begin(), snapshot.values.end(), [](const auto& field) {
				return field.id == GraphicsSettingId::AntiAliasingMode;
			});
			if(found == snapshot.values.end()) return std::nullopt;
			if(const auto value = std::get_if<std::uint32_t>(&found->value)) return *value;
			return std::nullopt;
		}

		GraphicsRequestReceipt Commit(TestContext& test, AAFixture& fixture, GraphicsSettingsRequest request)
		{
			fixture.controller.Enqueue(std::move(request));
			auto candidate = fixture.controller.Prepare(fixture.preparation);
			test.Expect(candidate.has_value(), "An available typed AA request must prepare.");
			return fixture.controller.Publish(std::move(*candidate), fixture.preparation, true,
				fixture.preparation.lifecycle.backendResourceGeneration);
		}

		void ExpectRejected(TestContext& test, AAFixture& fixture, GraphicsSettingsRequest request,
			GraphicsRequestReason reason)
		{
			const auto before = fixture.controller.Snapshot();
			const auto receipt = fixture.controller.Enqueue(std::move(request));
			test.Expect(!fixture.controller.Prepare(fixture.preparation), "Invalid AA batches must not become backend candidates.");
			const auto terminal = fixture.controller.GetReceipt(receipt.requestId);
			test.Expect(terminal && terminal->state == GraphicsRequestState::Rejected && terminal->reason == reason,
				"The retained terminal receipt must distinguish invalid, unavailable, and stale inputs.");
			test.Expect(fixture.controller.Snapshot() == before, "Rejected batches must preserve the complete immutable root.");
		}
	}

	void RegisterPostProcessAATests(TestRegistry& registry)
	{
		registry.Add("Renderer.PostProcess.AA.Contract.RateAttachmentKeepsSensitiveDrawsFine", [](TestContext& test) {
			using TerraEngine::Renderer::Vulkan::CameraRasterShadingPolicy;
			using TerraEngine::Renderer::Vulkan::SelectCameraRasterShadingPolicy;
			// A shared rate attachment does not authorize cutout, custom, or
			// terrain blend fragment shaders to shade several pixels once.
			test.Expect(SelectCameraRasterShadingPolicy(true, true, true, false) == CameraRasterShadingPolicy::QualifiedOpaqueAttachment,
				"Opaque stock shading on a qualified camera pass may use its attachment rate.");
			for (const auto& input : {std::array{false, true, true, false}, std::array{true, false, true, false},
				std::array{true, true, false, false}, std::array{true, true, true, true}})
				test.Expect(SelectCameraRasterShadingPolicy(input[0], input[1], input[2], input[3]) == CameraRasterShadingPolicy::Fine,
					"Missing attachment or a sensitive surface must keep per-pixel shading.");
		});

		registry.Add("Renderer.PostProcess.AA.Contract.RateWitnessExcludesBoundaryAndHoleFootprints", [](TestContext& test) {
			using namespace TestSupport::GameViewRateWitness;
			// The 9x9 mask has exactly nine possible centers for the largest
			// coarse fragment. A central hole touches every possible footprint.
			std::array<std::uint32_t, 3> source{UINT32_MAX, UINT32_MAX, (1u << 17u) - 1u};
			const auto inset = EligibleFragmentCenters(source, 9u, 9u);
			test.Expect(inset == std::vector<std::uint32_t>{0xc0000000u, 0x00070381u, 0u},
				"An edge center must not report a fragment that extends beyond the pinned region.");
			source[1] &= ~(1u << 8u);
			test.Expect(EligibleFragmentCenters(source, 9u, 9u) == std::vector<std::uint32_t>(3u),
				"A mask hole inside a coarse footprint must disqualify its center.");
		});
		registry.Add("Renderer.PostProcess.AA.Contract.SameSessionOrderedModeTransitions", [](TestContext& test) {
			AAFixture fixture;
			GraphicsRequestId previousId = 0;
			std::uint64_t previousSequence = 0;
			for(const auto mode : {Off, CMAA2, Off, FXAA, SMAA})
			{
				const auto before = fixture.controller.Snapshot();
				const auto admission = fixture.controller.Enqueue(fixture.Request(mode));
				test.Expect(admission.requestId > previousId && admission.sequence > previousSequence,
					"Every same-session switch must retain a distinct ordered receipt.");
				auto candidate = fixture.controller.Prepare(fixture.preparation);
				test.Expect(candidate && candidate->activation == GraphicsActivation::Rebuild,
					"Every AA switch, including Off, uses the resource rebuild boundary.");
				test.Expect(fixture.controller.Snapshot() == before, "Preparation cannot expose a requested AA mode.");
				const auto pending = fixture.controller.GetReceipt(admission.requestId);
				test.Expect(pending && pending->state == GraphicsRequestState::PendingRebuild, "AA stays pending until native preparation.");
				const auto applied = fixture.controller.Publish(std::move(*candidate), fixture.preparation, true,
					fixture.preparation.lifecycle.backendResourceGeneration);
				const auto snapshot = fixture.controller.Snapshot();
				test.Expect(applied.state == GraphicsRequestState::Applied && Mode(*snapshot) == mode
					&& snapshot->revision > before->revision && snapshot->sampleCount == 1u,
					"The protected commit publishes exactly the requested mode without MSAA.");
				test.Expect(snapshot->lifecycle == fixture.preparation.lifecycle
					&& snapshot->postProcessResourceGeneration == fixture.preparation.lifecycle.backendResourceGeneration,
					"Same-session AA must carry the actual native preparation generation.");
				previousId = admission.requestId;
				previousSequence = admission.sequence;
				++fixture.preparation.frameId;
			}
		});

		registry.Add("Renderer.PostProcess.AA.Contract.GameAndCameraRemainIndependent", [](TestContext& test) {
			AAFixture fixture;
			test.Expect(Commit(test, fixture, fixture.Request(FXAA)).state == GraphicsRequestState::Applied, "Game AA must apply.");
			test.Expect(Commit(test, fixture, fixture.Request(CMAA2, fixture.targets[1])).state == GraphicsRequestState::Applied,
				"A real camera scope may override Game AA.");
			const auto pinned = fixture.controller.Snapshot(fixture.targets[1]);
			test.Expect(pinned && Mode(*pinned) == CMAA2 && Mode(*fixture.controller.Snapshot()) == FXAA,
				"Camera publication cannot replace the Game owner.");
			Commit(test, fixture, fixture.Request(SMAA));
			test.Expect(Mode(*fixture.controller.Snapshot(fixture.targets[1])) == CMAA2 && Mode(*pinned) == CMAA2,
				"Later Game changes must preserve authored camera AA and old immutable snapshots.");
		});

		registry.Add("Renderer.PostProcess.AA.Contract.KnownUnavailableIsUnsupported", [](TestContext& test) {
			AAFixture fixture;
			fixture.descriptors[0].options = {Off, FXAA};
			ExpectRejected(test, fixture, fixture.Request(CMAA2), GraphicsRequestReason::Unsupported);
		});

		registry.Add("Renderer.PostProcess.AA.Contract.UnknownAndWrongTypedModesAreInvalid", [](TestContext& test) {
			for(const GraphicsValue mode : {GraphicsValue{std::uint32_t{99}}, GraphicsValue{true}, GraphicsValue{1.0f}})
			{
				AAFixture fixture;
				ExpectRejected(test, fixture, fixture.Request(mode), GraphicsRequestReason::InvalidValue);
			}
		});

		registry.Add("Renderer.PostProcess.AA.Contract.MixedInvalidBatchRollsBack", [](TestContext& test) {
			AAFixture fixture;
			auto request = fixture.Request(CMAA2);
			request.patches.push_back({GraphicsSettingId::ShadowFilteringSize, std::uint32_t{99}});
			ExpectRejected(test, fixture, std::move(request), GraphicsRequestReason::InvalidValue);
		});

		registry.Add("Renderer.PostProcess.AA.Contract.NonNativeScaleBatchIsUnsupported", [](TestContext& test) {
			AAFixture fixture;
			auto request = fixture.Request(SMAA);
			request.patches.push_back({GraphicsSettingId::InternalResolutionScale, 0.75f});
			ExpectRejected(test, fixture, std::move(request), GraphicsRequestReason::Unsupported);
		});

		registry.Add("Renderer.PostProcess.AA.Contract.StaleLifetimeAndInvalidScopeReject", [](TestContext& test) {
			AAFixture fixture;
			auto stale = fixture.Request(FXAA);
			++stale.lifecycle.rendererSessionGeneration;
			ExpectRejected(test, fixture, std::move(stale), GraphicsRequestReason::StaleLifetime);
			auto invalid = fixture.Request(SMAA);
			invalid.target.view = fixture.targets[1].view;
			ExpectRejected(test, fixture, std::move(invalid), GraphicsRequestReason::InvalidScope);
		});

		registry.Add("Renderer.PostProcess.AA.Contract.UntrustedCandidateCannotCertifyResources", [](TestContext& test) {
			AAFixture fixture;
			const auto before = fixture.controller.Snapshot();
			fixture.controller.Enqueue(fixture.Request(CMAA2));
			auto candidate = fixture.controller.Prepare(fixture.preparation);
			test.Expect(candidate.has_value(), "Available CMAA2 must prepare before proof validation.");
			candidate->snapshot.postProcessResourceGeneration = fixture.preparation.lifecycle.backendResourceGeneration;
			const auto receipt = fixture.controller.Publish(std::move(*candidate), fixture.preparation);
			test.Expect(receipt.state == GraphicsRequestState::Rejected && receipt.reason == GraphicsRequestReason::PreparationFailed
				&& fixture.controller.Snapshot() == before, "Caller-editable metadata must not substitute for actual native AA preparation.");
		});

		registry.Add("Renderer.PostProcess.AA.Contract.RetiredCameraViewCannotPublish", [](TestContext& test) {
			AAFixture fixture;
			const auto game = fixture.controller.Snapshot();
			fixture.controller.Enqueue(fixture.Request(CMAA2, fixture.targets[1]));
			auto candidate = fixture.controller.Prepare(fixture.preparation);
			test.Expect(candidate.has_value(), "The original exact camera view must prepare.");
			// A new view can reuse a physical output, but not the old view lifetime.
			++fixture.targets[1].view->lifetimeGeneration;
			const auto receipt = fixture.controller.Publish(std::move(*candidate), fixture.preparation, true,
				fixture.preparation.lifecycle.backendResourceGeneration);
			test.Expect(receipt.state == GraphicsRequestState::Rejected && !fixture.controller.Snapshot(fixture.targets[1])
				&& fixture.controller.Snapshot() == game, "Retired-view work cannot materialize a new camera or alter Game settings.");
		});

		registry.Add("Renderer.PostProcess.AA.Contract.FailedNativePreparationKeepsWorkingMode", [](TestContext& test) {
			AAFixture fixture;
			Commit(test, fixture, fixture.Request(FXAA));
			const auto before = fixture.controller.Snapshot();
			fixture.controller.Enqueue(fixture.Request(CMAA2));
			auto candidate = fixture.controller.Prepare(fixture.preparation);
			test.Expect(candidate.has_value(), "Backend preparation starts only after typed validation.");
			const auto receipt = fixture.controller.Publish(std::move(*candidate), fixture.preparation, false);
			test.Expect(receipt.state == GraphicsRequestState::Rejected && receipt.reason == GraphicsRequestReason::PreparationFailed
				&& fixture.controller.Snapshot() == before && Mode(*before) == FXAA,
				"Native allocation or pipeline failure must retain the previous working AA publication.");
		});

		registry.Add("Renderer.PostProcess.AA.Contract.StaleResourceTokenPreservesPriorMode", [](TestContext& test) {
			AAFixture fixture;
			Commit(test, fixture, fixture.Request(FXAA));
			const auto before = fixture.controller.Snapshot();
			fixture.controller.Enqueue(fixture.Request(SMAA));
			auto candidate = fixture.controller.Prepare(fixture.preparation);
			test.Expect(candidate.has_value(), "The replacement must prepare against current immutable settings.");
			const auto rejected = fixture.controller.Publish(std::move(*candidate), fixture.preparation, true,
				fixture.preparation.lifecycle.backendResourceGeneration + 1u);
			test.Expect(rejected.state == GraphicsRequestState::Rejected && rejected.reason == GraphicsRequestReason::StaleLifetime
				&& fixture.controller.Snapshot() == before && Mode(*before) == FXAA,
				"A foreign native resource token cannot replace the last working AA mode.");
		});
		registry.Add("Renderer.PostProcess.AA.Contract.StableModeAndSettingIds", [](TestContext& test) {
			// Managed packets and saved assets retain these numeric identities even
			// when the native renderer separates coverage from output filtering.
			test.Expect(static_cast<std::uint32_t>(GraphicsSettingId::VariableRateShading) == 13u
				&& static_cast<std::uint32_t>(GraphicsSettingId::AntiAliasingMode) == 64u
				&& static_cast<std::uint32_t>(GraphicsSettingId::InternalResolutionScale) == 66u
				&& static_cast<std::uint32_t>(GraphicsSettingId::UpscalingMode) == 89u
				&& static_cast<std::uint32_t>(GraphicsSettingId::UpscalingSharpness) == 90u,
				"Derived configuration must not renumber existing settings.");
			const std::array modes{GraphicsAntiAliasingMode::Off, GraphicsAntiAliasingMode::FXAA,
				GraphicsAntiAliasingMode::SMAA, GraphicsAntiAliasingMode::CMAA2, GraphicsAntiAliasingMode::MSAA, GraphicsAntiAliasingMode::TAA};
			for(std::uint32_t i = 0; i < modes.size(); ++i)
				test.Expect(static_cast<std::uint32_t>(modes[i]) == i, "Existing AA wire modes must retain values zero through five.");
			test.Expect(static_cast<std::uint32_t>(GraphicsUpscalingMode::Off) == 0u
				&& static_cast<std::uint32_t>(GraphicsUpscalingMode::Temporal) == 1u, "Upscaling wire values remain independent and stable.");
			GraphicsAAConfiguration configuration;
			test.Expect(DeriveGraphicsAAConfiguration({}, configuration) == GraphicsRequestReason::None
				&& configuration.antiAliasing == GraphicsAntiAliasingMode::Off && configuration.upscaling == GraphicsUpscalingMode::Off
				&& configuration.internalScale == 1.0f && configuration.sharpening == 0.0f && configuration.sampleCount == 1u
				&& !configuration.variableRateShading && !configuration.UsesTemporalResolve()
				&& configuration.SpatialFilter() == GraphicsAntiAliasingMode::Off, "Unspecified fields must preserve the native inactive defaults.");
		});

		registry.Add("Renderer.PostProcess.AA.Contract.DerivedChannelsRemainIndependent", [](TestContext& test) {
			// Logical derivation covers all 24 combinations without pretending
			// that copied settings qualify a physical attachment/rate tuple.
			for(std::uint32_t aa = 0; aa <= 5u; ++aa)
			for(std::uint32_t upscale = 0; upscale <= 1u; ++upscale)
			for(const bool vrs : {false, true}) {
				const std::vector<GraphicsSettingValue> values{{GraphicsSettingId::AntiAliasingMode, aa},
					{GraphicsSettingId::UpscalingMode, upscale}, {GraphicsSettingId::InternalResolutionScale, upscale ? 0.5f : 1.0f},
					{GraphicsSettingId::UpscalingSharpness, upscale ? 0.25f : 0.0f}, {GraphicsSettingId::VariableRateShading, vrs}};
				const auto before = values; GraphicsAAConfiguration configuration;
				test.Expect(DeriveGraphicsAAConfiguration(values, configuration) == GraphicsRequestReason::None,
					"Every well-formed logical coverage/reconstruction/filter/rate combination must derive.");
				test.Expect(static_cast<std::uint32_t>(configuration.antiAliasing) == aa
					&& static_cast<std::uint32_t>(configuration.upscaling) == upscale && configuration.variableRateShading == vrs
					&& configuration.sampleCount == (aa == 4u ? 4u : 1u), "Coverage samples derive only from MSAA; other requested channels remain unchanged.");
				test.Expect(configuration.UsesTemporalResolve() == (aa == 5u || upscale == 1u)
					&& configuration.SpatialFilter() == (aa >= 1u && aa <= 3u ? static_cast<GraphicsAntiAliasingMode>(aa) : GraphicsAntiAliasingMode::Off),
					"TAA and temporal upscaling share one temporal requirement, while only spatial modes select a separate output filter.");
				test.Expect(configuration.internalScale == (upscale ? 0.5f : 1.0f)
					&& configuration.sharpening == (upscale ? 0.25f : 0.0f) && values == before,
					"Derivation must retain scale/sharpening and leave copied input settings unchanged.");
			}
		});

		registry.Add("Renderer.PostProcess.AA.Contract.DerivationDoesNotCertifyNativeSupport", [](TestContext& test) {
			for(const auto tuple : {std::array<std::uint32_t, 3>{4u, 1u, 0u}, {4u, 0u, 1u}, {5u, 0u, 1u}, {0u, 1u, 1u}}) {
				const std::vector<GraphicsSettingValue> fields{{GraphicsSettingId::AntiAliasingMode, tuple[0]},
					{GraphicsSettingId::UpscalingMode, tuple[1]}, {GraphicsSettingId::InternalResolutionScale, tuple[1] ? 0.5f : 1.0f},
					{GraphicsSettingId::VariableRateShading, tuple[2] != 0u}};
				GraphicsAAConfiguration logical;
				test.Expect(DeriveGraphicsAAConfiguration(fields, logical) == GraphicsRequestReason::None, "Logical composition must remain separate from actual native support.");
				GraphicsCameraRasterCapabilities missing; missing.backendResourceGeneration = 4u;
				const auto qualification = QualifyGameViewRasterConfiguration(logical, missing, 4u, 320u, 180u);
				test.Expect(qualification == (logical.sampleCount == 4u ? GraphicsRasterQualification::Coverage4Unavailable : GraphicsRasterQualification::VrsAttachmentUnavailable),
					"An unqualified copied physical tuple must not become supported merely because requested modes derive.");
			}
		});

		registry.Add("Renderer.PostProcess.AA.Contract.FailedDerivationPreservesPreviousConfiguration", [](TestContext& test) {
			const std::vector<GraphicsSettingValue> baseline{{GraphicsSettingId::AntiAliasingMode, std::uint32_t{4}},
				{GraphicsSettingId::UpscalingMode, std::uint32_t{1}}, {GraphicsSettingId::InternalResolutionScale, 0.5f},
				{GraphicsSettingId::UpscalingSharpness, 0.25f}, {GraphicsSettingId::VariableRateShading, true}};
			const std::array malformed{GraphicsSettingValue{GraphicsSettingId::AntiAliasingMode, std::uint32_t{6}},
				GraphicsSettingValue{GraphicsSettingId::AntiAliasingMode, true}, GraphicsSettingValue{GraphicsSettingId::UpscalingMode, std::uint32_t{2}},
				GraphicsSettingValue{GraphicsSettingId::VariableRateShading, std::uint32_t{1}},
				GraphicsSettingValue{GraphicsSettingId::InternalResolutionScale, std::numeric_limits<float>::infinity()},
				GraphicsSettingValue{GraphicsSettingId::InternalResolutionScale, 0.0f},
				GraphicsSettingValue{GraphicsSettingId::UpscalingSharpness, std::numeric_limits<float>::quiet_NaN()},
				GraphicsSettingValue{GraphicsSettingId::UpscalingSharpness, 1.01f}};
			for(const auto& bad : malformed) {
				GraphicsAAConfiguration configuration; test.Expect(DeriveGraphicsAAConfiguration(baseline, configuration) == GraphicsRequestReason::None, "Sentinel tuple must derive.");
				test.Expect(DeriveGraphicsAAConfiguration(std::span<const GraphicsSettingValue>(&bad, 1u), configuration) == GraphicsRequestReason::InvalidValue,
					"Wrong types, unknown values and nonfinite/out-of-range scalars must be invalid.");
				test.Expect(configuration.antiAliasing == GraphicsAntiAliasingMode::MSAA && configuration.upscaling == GraphicsUpscalingMode::Temporal
					&& configuration.internalScale == 0.5f && configuration.sharpening == 0.25f && configuration.sampleCount == 4u && configuration.variableRateShading,
					"Failed derivation must preserve every field of the previous configuration.");
			}
			for(const auto scale : {0.25f, 0.75f, 2.0f}) {
				auto fields = baseline; fields[2].value = scale; GraphicsAAConfiguration configuration;
				test.Expect(DeriveGraphicsAAConfiguration(baseline, configuration) == GraphicsRequestReason::None, "Sentinel tuple must derive.");
				test.Expect(DeriveGraphicsAAConfiguration(fields, configuration) == GraphicsRequestReason::Unsupported
					&& configuration.antiAliasing == GraphicsAntiAliasingMode::MSAA && configuration.upscaling == GraphicsUpscalingMode::Temporal
					&& configuration.internalScale == 0.5f && configuration.sharpening == 0.25f && configuration.sampleCount == 4u && configuration.variableRateShading,
					"Unsupported scale realization must retain the existing half-scale floor and prior configuration.");
			}
		});

		registry.Add("Renderer.PostProcessAA.CustomFullscreenRequiresResourceFreeMeshEntry", [](TestContext& test) {
			using Renderer::Vulkan::ValidateCustomFullscreenMeshModule;
			// These small instruction packets exercise admission only, not shader
			// validity or GPU execution. A separate bundled-DXC module probe checks
			// the real compiler output against this same production helper.
			const std::vector<std::uint32_t> mesh{
				0x07230203u, 0x00010500u, 0u, 4u, 0u,
				(5u << 16u) | 15u, 5365u, 1u, 0x6e69616du, 0u
			};
			test.Expect(ValidateCustomFullscreenMeshModule(mesh), "Actual MeshEXT main ABI must be admitted.");
			for(const auto model : {0u, 4u, 5268u}) {
				auto wrong = mesh; wrong[6] = model;
				test.Expect(!ValidateCustomFullscreenMeshModule(wrong), "Vertex, fragment and MeshNV execution models cannot replace MeshEXT.");
			}
			for(const auto decoration : {33u, 34u}) {
				auto descriptor = mesh; descriptor.insert(descriptor.end(), {(4u << 16u) | 71u, 2u, decoration, 0u});
				test.Expect(!ValidateCustomFullscreenMeshModule(descriptor), "Fullscreen descriptor binding/set obligations must remain forbidden.");
			}
			auto push = mesh; push.insert(push.end(), {(4u << 16u) | 59u, 3u, 2u, 9u});
			test.Expect(!ValidateCustomFullscreenMeshModule(push), "Fullscreen push constants require an ABI that this pass does not provide.");
			auto duplicate = mesh; duplicate.insert(duplicate.end(), mesh.begin() + 5, mesh.end());
			test.Expect(!ValidateCustomFullscreenMeshModule(duplicate), "Duplicate fullscreen entries must not be ambiguous.");
			auto malformed = mesh; malformed[5] = (10u << 16u) | 15u;
			test.Expect(!ValidateCustomFullscreenMeshModule(malformed), "Truncated instruction payload must reject safely.");
			auto unterminated = mesh; unterminated[9] = 0xffffffffu;
			test.Expect(!ValidateCustomFullscreenMeshModule(unterminated), "Unterminated entry names cannot cross instruction bounds.");
			test.Expect(!ValidateCustomFullscreenMeshModule(std::span<const std::uint32_t>{}), "Missing compiler output must reject.");
		});
	}
}
