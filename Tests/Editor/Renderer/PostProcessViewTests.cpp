#include "../TestHarness.h"
#include "Editor/TerraEngine-Editor/Windows/SceneViewPicking.h"
#include "Editor/TerraEngine-Editor/Windows/GameViewWindow.h"
#include "Editor/TerraEngine-Editor/Core/EditorSchedulerDeclaration.h"

#include <limits>
#include <algorithm>
#include <array>
#include "Engine/Renderer/GraphicsSettings/GameViewGraphicsSettings.h"
#include "Engine/Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include "Engine/Renderer/RenderTypes.h"

namespace TerraEngine::EditorTests
{
	namespace
	{
		using namespace TerraEngine::Renderer::GraphicsSettings;
		const GraphicsValue* PreviewField(const std::shared_ptr<const GraphicsSettingsSnapshot>& snapshot, GraphicsSettingId id)
		{
			if (!snapshot) return nullptr;
			const auto found = std::find_if(snapshot->values.begin(), snapshot->values.end(), [id](const auto& value) { return value.id == id; });
			return found == snapshot->values.end() ? nullptr : &found->value;
		}
		bool PreviewOverride(const GameViewGraphicsSettingsState& state, GraphicsSettingId id)
		{
			return std::any_of(state.overrides.begin(), state.overrides.end(), [id](const auto& value) { return value.id == id; });
		}
		std::uint32_t PreviewMode(const std::shared_ptr<const GraphicsSettingsSnapshot>& snapshot, GraphicsSettingId id = GraphicsSettingId::AntiAliasingMode)
		{
			const auto* field = PreviewField(snapshot, id); const auto* value = field ? std::get_if<std::uint32_t>(field) : nullptr;
			return value ? *value : UINT32_MAX;
		}
		struct PreviewFixture
		{
			TestContext& test;
			GameViewGraphicsSettingsOwner owner;
			GameViewGraphicsContext context;
			explicit PreviewFixture(TestContext& assertions, bool authoredTemporal = false) : test(assertions)
			{
				auto descriptors = std::make_shared<std::vector<GraphicsSettingDescriptor>>();
				auto enumeration = [&](GraphicsSettingId id, std::initializer_list<std::uint32_t> options) {
					GraphicsSettingDescriptor d; d.id = id; d.valueKind = GraphicsValueKind::Unsigned32; d.defaultValue = std::uint32_t{0};
					for (const auto option : options) d.options.push_back(option);
					d.available = d.gameScope = d.cameraScope = true; d.activation = GraphicsActivation::Rebuild; descriptors->push_back(d);
				};
				enumeration(GraphicsSettingId::AntiAliasingMode, {0u, 1u, 3u}); // SMAA is deliberately unavailable in this copied capability context.
				enumeration(GraphicsSettingId::UpscalingMode, {0u, 1u});
				for (const auto id : {GraphicsSettingId::InternalResolutionScale, GraphicsSettingId::UpscalingSharpness, GraphicsSettingId::FixedExposureCompensation}) {
					GraphicsSettingDescriptor d; d.id = id; d.valueKind = GraphicsValueKind::Scalar; d.defaultValue = id == GraphicsSettingId::InternalResolutionScale ? 1.0f : 0.0f;
					d.minimum = id == GraphicsSettingId::InternalResolutionScale ? 0.5f : id == GraphicsSettingId::FixedExposureCompensation ? -8.0f : 0.0f;
					d.maximum = id == GraphicsSettingId::FixedExposureCompensation ? 8.0f : 1.0f;
					d.available = d.gameScope = d.cameraScope = true; d.activation = GraphicsActivation::Rebuild; descriptors->push_back(d);
				}
				GraphicsSettingDescriptor vrs; vrs.id = GraphicsSettingId::VariableRateShading; vrs.valueKind = GraphicsValueKind::Boolean; vrs.defaultValue = false;
				vrs.available = vrs.gameScope = vrs.cameraScope = true; vrs.activation = GraphicsActivation::Rebuild; descriptors->push_back(vrs);
				context.projectGeneration = 1u; context.lifecycle = {1u, 2u, 3u, 4u}; context.outputWidth = 640u; context.outputHeight = 360u; context.frameId = 10u; context.descriptors = descriptors;
				GraphicsTarget target; target.scope = GraphicsScope::Camera;
				GraphicsCameraTarget camera; camera.cameraId[0] = 31u; camera.sceneGeneration = camera.objectLifetimeGeneration = camera.componentGeneration = camera.bindingGeneration = 1u;
				target.camera = camera; target.view = GraphicsViewIdentity{RenderViewType::Game, 2u, 1u, RenderOutputKind::GameView}; context.target = target;
				auto base = std::make_shared<GraphicsSettingsSnapshot>(); base->target = target; base->lifecycle = context.lifecycle; base->revision = 41u; base->publishedFrameId = context.frameId;
				base->values = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{0}}, {GraphicsSettingId::UpscalingMode, std::uint32_t{authoredTemporal ? 1u : 0u}},
					{GraphicsSettingId::InternalResolutionScale, authoredTemporal ? 0.5f : 1.0f}, {GraphicsSettingId::UpscalingSharpness, 0.0f},
					{GraphicsSettingId::VariableRateShading, false}, {GraphicsSettingId::FixedExposureCompensation, 0.0f}};
				base->outputWidth = context.outputWidth; base->outputHeight = context.outputHeight;
				base->internalWidth = authoredTemporal ? 320u : 640u; base->internalHeight = authoredTemporal ? 180u : 360u; base->sampleCount = 1u;
				context.base = base; owner.Capture(context); QualifyAutomatic();
			}
			GameViewGraphicsRequest Request() const
			{
				const auto state = owner.Read(); GameViewGraphicsRequest request;
				request.projectGeneration = context.projectGeneration; request.expectedRevision = state->revision;
				request.lifecycle = context.lifecycle; request.target = context.target; return request;
			}
			GameViewGraphicsCandidate Start(GameViewGraphicsRequest request)
			{
				const auto receipt = owner.Enqueue(std::move(request)); test.Expect(receipt.requestId != 0u, "A copied preview request needs an identifiable receipt.");
				owner.Capture(context); const auto candidate = owner.Prepare();
				test.Expect(candidate && candidate->requestId == receipt.requestId, "A valid preview request must prepare against the current exact context."); return *candidate;
			}
			void Succeed(const GameViewGraphicsCandidate& candidate)
			{
				// This copied decision is only a CPU test completion. No renderer,
				// driver, physical format support or measured image is fabricated.
				owner.Complete({candidate.candidateId, true, candidate.context.lifecycle.backendResourceGeneration, ++context.frameId, GraphicsRequestReason::None, {}});
				owner.Capture(context);
			}
			void QualifyAutomatic()
			{
				if (const auto candidate = owner.Prepare()) Succeed(*candidate);
				test.Expect(owner.Read()->effective != nullptr, "A bound view becomes effective only after its copied qualification completion.");
			const auto effective = owner.Read()->effective;
			test.Expect(effective->target == *context.target && effective->lifecycle == context.lifecycle
				&& effective->outputWidth == context.outputWidth && effective->outputHeight == context.outputHeight,
				"An accepted projection must retain its exact current camera/view, lifecycle and output dimensions.");
			}
			void Apply(std::initializer_list<GraphicsSettingValue> fields)
			{
				auto request = Request(); request.patches = fields; const auto candidate = Start(std::move(request)); Succeed(candidate);
				test.Expect(owner.ReadReceipt(candidate.requestId)->state == GraphicsRequestState::Applied, "Qualified preview work must receive an applied receipt.");
			}
			void RefreshBase()
			{
				auto base = std::make_shared<GraphicsSettingsSnapshot>(*context.base); base->target = *context.target; base->lifecycle = context.lifecycle;
				base->outputWidth = context.outputWidth; base->outputHeight = context.outputHeight; ++base->revision;
				GraphicsAAConfiguration configuration; test.Expect(DeriveGraphicsAAConfiguration(base->values, configuration) == GraphicsRequestReason::None, "The canonical copied base must remain valid.");
				base->internalWidth = ResolveGraphicsAAInternalDimension(context.outputWidth, configuration); base->internalHeight = ResolveGraphicsAAInternalDimension(context.outputHeight, configuration);
				context.base = std::move(base);
			}
		};
		const GameViewGraphicsFieldSource* PreviewSource(const GameViewGraphicsSettingsState& state, GraphicsSettingId id)
		{
			const auto found = std::find_if(state.sources.begin(), state.sources.end(), [id](const auto& field) { return field.id == id; });
			return found == state.sources.end() ? nullptr : &*found;
		}
		struct ManagedPreviewFixture : PreviewFixture
		{
			std::uint64_t nextIntent = 100u;
			explicit ManagedPreviewFixture(TestContext& assertions) : PreviewFixture(assertions) {}
			GameViewManagedReconciliationInput Managed(std::initializer_list<GraphicsSettingValue> fields, bool cameraScope = false)
			{
				// These are copied inputs at the canonical/preview boundary. The
				// controller suite proves intent production; no renderer is fabricated.
				GameViewManagedReconciliationInput input; input.context = owner.CurrentContext();
				auto intent = std::make_shared<GraphicsAcceptedIntent>(); intent->requestId = intent->sequence = nextIntent++;
				intent->lifecycle = input.context.lifecycle; intent->operation = GraphicsRequestOperation::Patch;
				intent->provenance.origin = GraphicsRequestOrigin::ManagedGameplay; intent->provenance.source = GraphicsRequestSource::TypedRequest;
				if (cameraScope) { intent->target = *input.context.target; intent->target.view.reset(); }
				auto base = std::make_shared<GraphicsSettingsSnapshot>(*input.context.base); ++base->revision;
				for (const auto& field : fields) {
					intent->affectedSettings.push_back(field.id); input.affectedInheritedSettings.push_back(field.id);
					const auto found = std::find_if(base->values.begin(), base->values.end(), [&](const auto& value) { return value.id == field.id; });
					if (found == base->values.end()) base->values.push_back(field); else *found = field;
				}
				base->acceptedIntent = intent; base->publishedFrameId = base->postProcessResourceGeneration = 0u;
				input.context.base = std::move(base); input.intent = std::move(intent); return input;
			}
			std::shared_ptr<const GameViewManagedReconciliation> Stage(const GameViewManagedReconciliationInput& input)
			{
				const auto result = owner.StageManaged(input);
				test.Expect(result.candidate && result.reason == GraphicsRequestReason::None, "A valid copied managed participant must stage a complete preview candidate.");
				return result.candidate;
			}
			void Commit(const std::shared_ptr<const GameViewManagedReconciliation>& candidate)
			{
				const auto result = owner.QualifyManaged(candidate, context.lifecycle.backendResourceGeneration, ++context.frameId);
				test.Expect(result.candidate && owner.CanCommitManaged(result.candidate), "Exact copied qualification must prepare a committable participant.");
				test.Expect(owner.CommitManaged(result.candidate), "The protected boundary must commit the qualified participant once.");
				test.Expect(!owner.CommitManaged(result.candidate), "An already consumed participant must not publish twice.");
				context = owner.CurrentContext();
			}
		};
	}

	void RegisterPostProcessViewTests(TestRegistry& registry)
	{
		registry.Add("PostProcess.View.PickingUsesPublishedIdentityExtent", [](TestContext& context) {
			using TerraEngine::Editor::SceneViewPickPixel;
			context.Expect(SceneViewPickPixel({20.0F, 30.0F}, {640.0F, 480.0F}, {640U, 480U})
				== glm::uvec2(20U, 30U), "Native picking must retain the displayed top-left pixel orientation.");
			context.Expect(SceneViewPickPixel({320.0F, 240.0F}, {640.0F, 480.0F}, {320U, 240U})
				== glm::uvec2(160U, 120U), "A half-resolution identity image must use normalized viewport coordinates.");
			context.Expect(SceneViewPickPixel({160.0F, 120.0F}, {320.0F, 240.0F}, {640U, 480U})
				== glm::uvec2(320U, 240U), "An enlarged identity image must map into its actual attachment extent.");
			context.Expect(SceneViewPickPixel({0.0F, 0.0F}, {640.0F, 480.0F}, {320U, 240U})
				== glm::uvec2(0U), "The image's top-left pixel must stay at the attachment's top-left.");
			context.Expect(SceneViewPickPixel({700.0F, -2.0F}, {640.0F, 480.0F}, {320U, 240U})
				== glm::uvec2(319U, 0U), "Boundary overflow must clamp to a valid attachment texel.");
			context.Expect(SceneViewPickPixel({640.0F, 480.0F}, {640.0F, 480.0F}, {320U, 240U})
				== glm::uvec2(319U, 239U), "The exact lower-right image boundary must select its last texel.");
		});

		registry.Add("PostProcess.View.PickingHandlesFractionalDisplayAndInvalidInputs", [](TestContext& context) {
			using TerraEngine::Editor::SceneViewPickPixel;
			// The middle of a fractional ImGui rectangle still identifies the middle
			// attachment texel. A near-edge coordinate stays in the final pixel.
			context.Expect(SceneViewPickPixel({320.25F, 240.25F}, {640.5F, 480.5F}, {320U, 240U})
				== glm::uvec2(160U, 120U), "Fractional UI extents must preserve normalized position.");
			context.Expect(SceneViewPickPixel({640.49F, 480.49F}, {640.5F, 480.5F}, {320U, 240U})
				== glm::uvec2(319U, 239U), "A fractional image edge must not round beyond the identity attachment.");
			context.Expect(SceneViewPickPixel({20.0F, 30.0F}, {640.0F, 480.0F}, {1U, 1U})
				== glm::uvec2(0U), "A single-texel attachment has one selectable pixel.");
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const float infinity = std::numeric_limits<float>::infinity();
			context.Expect(!SceneViewPickPixel({nan, 0.0F}, {640.0F, 480.0F}, {320U, 240U}),
				"A non-finite pointer position must not produce a GPU request.");
			context.Expect(!SceneViewPickPixel({0.0F, infinity}, {640.0F, 480.0F}, {320U, 240U}),
				"An infinite pointer coordinate must be rejected.");
			context.Expect(!SceneViewPickPixel({0.0F, 0.0F}, {infinity, 480.0F}, {320U, 240U}),
				"A non-finite display extent must be rejected.");
			context.Expect(!SceneViewPickPixel({0.0F, 0.0F}, {0.0F, 480.0F}, {320U, 240U}),
				"A zero display extent must be rejected.");
			context.Expect(!SceneViewPickPixel({0.0F, 0.0F}, {640.0F, -1.0F}, {320U, 240U}),
				"A negative display extent must be rejected.");
			context.Expect(!SceneViewPickPixel({0.0F, 0.0F}, {640.0F, 480.0F}, {0U, 240U}),
				"A missing identity attachment extent must be rejected.");
		});

		registry.Add("PostProcess.View.PendingPickExpiresOnAttachmentReplacement", [](TestContext& context) {
			TerraEngine::Editor::SceneViewPickRequest pending;
			pending.viewport = {10.0F, 20.0F, 640.0F, 480.0F};
			pending.identityExtent = {320U, 240U};
			pending.identityTargetGeneration = 7U;
			pending.expiresAt = 2.0;
			context.Expect(pending.IsCurrent(pending, 1.0), "An unchanged attachment remains valid while its click is pending.");
			auto current = pending;
			current.identityExtent = {640U, 480U};
			context.Expect(!pending.IsCurrent(current, 1.0), "Changing internal resolution must invalidate the pending pixel request.");
			current = pending;
			++current.identityTargetGeneration;
			context.Expect(!pending.IsCurrent(current, 1.0), "Replacing an attachment at the same extent must invalidate the old click.");
			current = pending;
			current.viewport.x += 1.0F;
			context.Expect(!pending.IsCurrent(current, 1.0), "Moving the displayed image must invalidate the pending click.");
		});
		registry.Add("PostProcess.View.Graphics.InheritDiffersFromExplicitOff", [](TestContext& test) {
			PreviewFixture fixture(test, true); const auto inherited = fixture.owner.Read();
			test.Expect(inherited->overrides.empty() && PreviewMode(inherited->effective, GraphicsSettingId::UpscalingMode) == 1u
				&& inherited->effective->internalWidth == 320u, "No override must inherit an authored Temporal camera, rather than force native Off.");
			const auto inheritedField = TerraEngine::Editor::BuildGameViewGraphicsPanelField(*inherited, GraphicsSettingId::UpscalingMode);
			test.Expect(inheritedField.overrideValue == nullptr && inheritedField.effective && std::get<std::uint32_t>(*inheritedField.effective) == 1u,
				"The panel must show authored Temporal as inherited, without inventing a sparse preview value.");
			fixture.Apply({{GraphicsSettingId::UpscalingMode, std::uint32_t{0}}, {GraphicsSettingId::InternalResolutionScale, 1.0f}, {GraphicsSettingId::UpscalingSharpness, 0.0f}});
			const auto off = fixture.owner.Read();
			test.Expect(PreviewOverride(*off, GraphicsSettingId::UpscalingMode) && PreviewMode(off->effective, GraphicsSettingId::UpscalingMode) == 0u
				&& off->effective->internalWidth == 640u, "Explicit Upscaling Off is a stored preview value selecting native extent.");
			const auto explicitField = TerraEngine::Editor::BuildGameViewGraphicsPanelField(*off, GraphicsSettingId::UpscalingMode);
			test.Expect(explicitField.overrideValue && std::get<std::uint32_t>(*explicitField.overrideValue) == 0u
				&& explicitField.source == GameViewGraphicsSource::EditorPreview, "The panel must distinguish an accepted explicit zero from Follow.");
			auto follow = fixture.Request(); follow.followSettings = {GraphicsSettingId::UpscalingMode, GraphicsSettingId::InternalResolutionScale, GraphicsSettingId::UpscalingSharpness};
			fixture.Succeed(fixture.Start(std::move(follow)));
			test.Expect(!PreviewOverride(*fixture.owner.Read(), GraphicsSettingId::UpscalingMode)
				&& PreviewMode(fixture.owner.Read()->effective, GraphicsSettingId::UpscalingMode) == 1u, "Follow must remove the sparse override and inherit the current game value.");
		});

		registry.Add("PostProcess.View.Graphics.ResetPublishesOnlyAfterInheritedQualification", [](TestContext& test) {
			PreviewFixture fixture(test, true);
			fixture.Apply({{GraphicsSettingId::UpscalingMode, std::uint32_t{0}}, {GraphicsSettingId::InternalResolutionScale, 1.0f}});
			const auto before = fixture.owner.Read(); auto reset = fixture.Request(); reset.resetAll = true; const auto candidate = fixture.Start(reset);
			test.Expect(fixture.owner.Read()->effective == before->effective && fixture.owner.Read()->overrides == before->overrides, "A pending Reset must retain accepted image settings and sparse values.");
			fixture.owner.Complete({candidate.candidateId, false, 0u, ++fixture.context.frameId, GraphicsRequestReason::Unsupported, "Inherited tuple unavailable in copied completion"});
			fixture.owner.Capture(fixture.context);
			test.Expect(fixture.owner.Read()->effective == before->effective && fixture.owner.Read()->overrides == before->overrides
				&& fixture.owner.ReadReceipt(candidate.requestId)->reason == GraphicsRequestReason::Unsupported, "Failed inherited qualification must atomically roll back Reset.");
			reset = fixture.Request(); reset.resetAll = true; fixture.Succeed(fixture.Start(reset));
			test.Expect(fixture.owner.Read()->overrides.empty() && PreviewMode(fixture.owner.Read()->effective, GraphicsSettingId::UpscalingMode) == 1u, "Successful Reset must publish inherited values and clear every sparse override together.");
		});

		registry.Add("PostProcess.View.Graphics.SessionOverridesSurvivePlayResizeAndBackendChanges", [](TestContext& test) {
			for (int change = 0; change != 4; ++change) {
				PreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}}); const auto revision = fixture.owner.Read()->revision;
				auto request = fixture.Request(); request.patches = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{3}}}; const auto stale = fixture.Start(request);
				if (change == 0) fixture.context.lifecycle.playSessionGeneration = 0u;
				if (change == 1) ++fixture.context.lifecycle.playSessionGeneration;
				if (change == 2) { fixture.context.outputWidth = 641u; fixture.context.outputHeight = 361u; }
				if (change == 3) ++fixture.context.lifecycle.backendResourceGeneration;
				fixture.RefreshBase(); fixture.owner.Capture(fixture.context); fixture.Succeed(stale);
				test.Expect(fixture.owner.Read()->revision == revision && PreviewOverride(*fixture.owner.Read(), GraphicsSettingId::AntiAliasingMode), "Same-project lifecycle changes retain accepted sparse intent and preview revision.");
				const auto receipt = fixture.owner.ReadReceipt(stale.requestId);
				test.Expect(receipt && receipt->state != GraphicsRequestState::Applied, "Old physical work must not apply after Play, resize or backend replacement.");
				fixture.QualifyAutomatic(); test.Expect(PreviewMode(fixture.owner.Read()->effective) == 1u
					&& fixture.owner.Read()->effective->outputWidth == fixture.context.outputWidth, "The retained override must requalify for the new exact native context.");
			}
		});

		registry.Add("PostProcess.View.Graphics.ProjectReplacementClearsOverrides", [](TestContext& test) {
			PreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}}); const auto prior = fixture.owner.Read();
			++fixture.context.projectGeneration; ++fixture.context.lifecycle.projectGeneration; fixture.RefreshBase(); fixture.owner.Capture(fixture.context);
			const auto next = fixture.owner.Read(); test.Expect(next->projectGeneration == fixture.context.projectGeneration && next->overrides.empty(), "A different project must begin with inheritance and no previous project overrides.");
			test.Expect(!next->effective || next->effective->lifecycle.projectGeneration == fixture.context.lifecycle.projectGeneration, "Old-project output cannot qualify the new project.");
			fixture.QualifyAutomatic(); test.Expect(PreviewMode(fixture.owner.Read()->effective) == 0u && PreviewMode(prior->effective) == 1u, "New project inherits its own defaults while retained old snapshots remain immutable.");
		});

		registry.Add("PostProcess.View.Graphics.ExactCameraAndViewRejectStaleRequests", [](TestContext& test) {
			PreviewFixture fixture(test); auto stale = fixture.Request(); stale.patches = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}};
			fixture.context.target->camera->cameraId[0] = 62u; ++fixture.context.target->view->lifetimeGeneration; fixture.RefreshBase(); fixture.owner.Capture(fixture.context); fixture.QualifyAutomatic();
			const auto before = fixture.owner.Read(); const auto receipt = fixture.owner.Enqueue(stale); fixture.owner.Capture(fixture.context);
			test.Expect(!fixture.owner.Prepare(), "A request carrying a replaced exact camera/view must not produce physical work.");
			const auto rejected = fixture.owner.ReadReceipt(receipt.requestId);
			test.Expect(rejected && rejected->state == GraphicsRequestState::Rejected && rejected->reason == GraphicsRequestReason::StaleLifetime
				&& fixture.owner.Read()->effective == before->effective && fixture.owner.Read()->overrides == before->overrides, "Stale camera identity must preserve the accepted view and overrides.");
			auto oldRevision = fixture.Request(); oldRevision.expectedRevision = before->revision + 99u; oldRevision.patches = stale.patches;
			const auto invalid = fixture.owner.Enqueue(oldRevision); fixture.owner.Capture(fixture.context); test.Expect(!fixture.owner.Prepare()
				&& fixture.owner.ReadReceipt(invalid.requestId)->reason == GraphicsRequestReason::StaleRevision, "Preview revision is checked independently of camera/view identity.");
		});

		registry.Add("PostProcess.View.Graphics.MissingCameraRetainsIntentWithoutClaimingOutput", [](TestContext& test) {
			PreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}}); const auto overrides = fixture.owner.Read()->overrides;
			const auto target = fixture.context.target; const auto base = fixture.context.base; fixture.context.target.reset(); fixture.context.base.reset(); fixture.owner.Capture(fixture.context);
			const auto waiting = fixture.owner.Read(); test.Expect(waiting->status == GameViewGraphicsStatus::WaitingForCamera && !waiting->target
				&& !waiting->effective && waiting->overrides == overrides && !fixture.owner.Prepare(), "A camera-free view must retain session intent without inventing an output or GPU candidate.");
			fixture.context.target = target; fixture.context.base = base; fixture.owner.Capture(fixture.context); fixture.QualifyAutomatic();
			test.Expect(PreviewMode(fixture.owner.Read()->effective) == 1u, "Returning camera content must requalify the retained override.");
		});

		registry.Add("PostProcess.View.Graphics.PreviewDoesNotMutateCanonicalOrOtherOutputs", [](TestContext& test) {
			PreviewFixture fixture(test); const auto canonical = fixture.context.base; const auto canonicalValues = canonical->values;
			auto scene = std::make_shared<GraphicsSettingsSnapshot>(*canonical); scene->target.view->viewType = RenderViewType::Scene; scene->target.view->outputKind = RenderOutputKind::SceneView;
			auto standalone = std::make_shared<GraphicsSettingsSnapshot>(*canonical); standalone->target.view->outputKind = RenderOutputKind::MainRuntimeView;
			fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}});
			test.Expect(canonical->values == canonicalValues && scene->values == canonicalValues && standalone->values == canonicalValues
				&& fixture.owner.Read()->effective != canonical && PreviewMode(fixture.owner.Read()->effective) == 1u, "Preview must own a distinct projection without rewriting canonical Camera, Scene or standalone settings.");
			for (const auto kind : {RenderOutputKind::SceneView, RenderOutputKind::MainRuntimeView, RenderOutputKind::OffscreenTexture}) {
				auto wrong = fixture.Request(); wrong.target->view->outputKind = kind; wrong.patches = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{3}}};
				const auto before = fixture.owner.Read()->effective; const auto receipt = fixture.owner.Enqueue(wrong); fixture.owner.Capture(fixture.context);
				test.Expect(!fixture.owner.Prepare() && fixture.owner.ReadReceipt(receipt.requestId)->state == GraphicsRequestState::Rejected
					&& fixture.owner.Read()->effective == before, "Physical output ID reuse cannot admit another output kind into the preview owner.");
			}
		});

		registry.Add("PostProcess.View.Graphics.OptionsAndSnapshotsRemainCoherent", [](TestContext& test) {
			PreviewFixture fixture(test); const auto prior = fixture.owner.Read(); auto request = fixture.Request(); request.patches = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}};
			const auto candidate = fixture.Start(request); const auto pending = fixture.owner.Read();
			test.Expect(pending->effective == prior->effective && pending->requested && PreviewMode(pending->requested) == 1u
				&& !PreviewOverride(*pending, GraphicsSettingId::AntiAliasingMode), "One immutable state must distinguish the accepted effective image from pending requested values and uncommitted overrides.");
			fixture.owner.Complete({candidate.candidateId + 1000u, true, fixture.context.lifecycle.backendResourceGeneration, ++fixture.context.frameId, GraphicsRequestReason::None, {}});
			fixture.owner.Capture(fixture.context);
			test.Expect(fixture.owner.Read()->effective == prior->effective && fixture.owner.Pending()
				&& fixture.owner.Pending()->candidateId == candidate.candidateId, "A foreign completion cannot publish or displace the current pending candidate.");
			const auto pendingField = TerraEngine::Editor::BuildGameViewGraphicsPanelField(*pending, GraphicsSettingId::AntiAliasingMode);
			test.Expect(pendingField.effective && std::get<std::uint32_t>(*pendingField.effective) == 0u
				&& pendingField.requested && std::get<std::uint32_t>(*pendingField.requested) == 1u
				&& !pendingField.overrideValue && pendingField.source == GameViewGraphicsSource::Game,
				"Panel values must borrow the same coherent accepted/requested snapshot instead of promoting pending intent to effective ownership.");
			fixture.owner.Complete({candidate.candidateId, true, fixture.context.lifecycle.backendResourceGeneration, ++fixture.context.frameId, GraphicsRequestReason::None, {}});
			test.Expect(fixture.owner.Read()->effective == prior->effective, "Worker completion alone must not publish outside protected Capture.");
			fixture.owner.Capture(fixture.context); const auto applied = fixture.owner.Read();
			test.Expect(PreviewMode(applied->effective) == 1u && PreviewMode(prior->effective) == 0u && prior->overrides.empty()
				&& applied->qualifiedBackendGeneration == fixture.context.lifecycle.backendResourceGeneration, "Reopening reads the latest complete accepted root while old snapshots stay immutable.");
			const auto source = std::find_if(applied->sources.begin(), applied->sources.end(), [](const auto& f) { return f.id == GraphicsSettingId::AntiAliasingMode; });
			test.Expect(source != applied->sources.end() && source->source == GameViewGraphicsSource::EditorPreview, "Accepted field source must agree with the sparse override in the same snapshot.");
			auto unavailable = fixture.Request(); unavailable.patches = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{2}}}; const auto rejected = fixture.owner.Enqueue(unavailable); fixture.owner.Capture(fixture.context);
			test.Expect(!fixture.owner.Prepare() && fixture.owner.ReadReceipt(rejected.requestId)->reason == GraphicsRequestReason::Unsupported
				&& fixture.owner.Read()->effective == applied->effective && fixture.owner.Read()->overrides == applied->overrides, "Known unavailable options must explain Unsupported without replacing the coherent accepted state.");
		});

		registry.Add("PostProcess.View.Graphics.ManagedSameValueClaimsOnlyMatchedFields", [](TestContext& test) {
			ManagedPreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}, {GraphicsSettingId::FixedExposureCompensation, 1.5f}});
			const auto before = fixture.owner.Read(); const auto input = fixture.Managed({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{0}}});
			const auto staged = fixture.Stage(input);
			test.Expect(fixture.owner.Read() == before && !fixture.owner.CommitManaged(staged), "Stage and unqualified Commit must leave the accepted root untouched.");
			fixture.Commit(staged); const auto first = fixture.owner.Read();
			const auto field = TerraEngine::Editor::BuildGameViewGraphicsPanelField(*first, GraphicsSettingId::AntiAliasingMode);
			const auto* aa = PreviewSource(*first, GraphicsSettingId::AntiAliasingMode);
			test.Expect(!field.overrideValue && field.effective && std::get<std::uint32_t>(*field.effective) == 0u
				&& field.source == GameViewGraphicsSource::ManagedGameplay && aa && aa->intent == input.intent
				&& aa->clearReason == GameViewGraphicsClearReason::ManagedWrite, "An accepted same-value Game write must clear explicit preview AA and report Game(C#).");
			test.Expect(PreviewOverride(*first, GraphicsSettingId::FixedExposureCompensation) && PreviewMode(before->effective) == 1u,
				"A matching AA command must retain compatible exposure and immutable old output.");
			const auto exposure = fixture.Managed({{GraphicsSettingId::FixedExposureCompensation, 0.0f}}, true); fixture.Commit(fixture.Stage(exposure));
			const auto final = fixture.owner.Read(); const auto* exposureSource = PreviewSource(*final, GraphicsSettingId::FixedExposureCompensation);
			test.Expect(final->overrides.empty() && PreviewSource(*final, GraphicsSettingId::AntiAliasingMode)->intent == input.intent
				&& exposureSource && exposureSource->intent == exposure.intent && exposureSource->source == GameViewGraphicsSource::ManagedGameplay,
				"Later camera same-value writes must claim only their footprint, preserving distinct per-field intents.");
		});

		registry.Add("PostProcess.View.Graphics.ManagedUnrelatedAndNonInheritedCameraIsolation", [](TestContext& test) {
			ManagedPreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}});
			const auto before = fixture.owner.Read(); auto unrelated = fixture.Managed({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{3}}}, true);
			auto intent = std::make_shared<GraphicsAcceptedIntent>(*unrelated.intent); intent->target.camera->cameraId[0] = 92u; unrelated.intent = intent;
			const auto ignored = fixture.owner.StageManaged(unrelated);
			test.Expect(!ignored.candidate && ignored.reason == GraphicsRequestReason::None && fixture.owner.Read() == before,
				"A non-displayed camera command must not participate in the displayed preview.");
			// The parent resolved this ID to a camera-authored value, so the Game
			// command has no inherited footprint even when its value is identical.
			auto pinned = fixture.Managed({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{0}}}); pinned.affectedInheritedSettings.clear();
			fixture.Commit(fixture.Stage(pinned)); const auto retained = fixture.owner.Read();
			test.Expect(PreviewOverride(*retained, GraphicsSettingId::AntiAliasingMode) && PreviewMode(retained->effective) == 1u
				&& PreviewSource(*retained, GraphicsSettingId::AntiAliasingMode)->source == GameViewGraphicsSource::EditorPreview,
				"Value equality cannot manufacture inheritance or clear a camera-pinned preview field.");
			auto absent = fixture.context; absent.target.reset(); absent.base.reset(); fixture.owner.Capture(absent);
			const auto waiting = fixture.owner.Read(); const auto noCamera = fixture.owner.StageManaged(pinned);
			test.Expect(!noCamera.candidate && noCamera.reason == GraphicsRequestReason::None && fixture.owner.Read() == waiting,
				"No displayed camera means no preview participant and no guessed output owner.");
		});

		registry.Add("PostProcess.View.Graphics.ManagedClearsOnlyIncompatibleCoupledSurvivors", [](TestContext& test) {
			ManagedPreviewFixture fixture(test);
			fixture.Apply({{GraphicsSettingId::UpscalingMode, std::uint32_t{1}}, {GraphicsSettingId::InternalResolutionScale, 0.5f},
				{GraphicsSettingId::UpscalingSharpness, 0.5f}, {GraphicsSettingId::FixedExposureCompensation, 1.5f}});
			const auto input = fixture.Managed({{GraphicsSettingId::UpscalingMode, std::uint32_t{0}}, {GraphicsSettingId::InternalResolutionScale, 1.0f}});
			const auto staged = fixture.Stage(input);
			const auto cleared = [&](GraphicsSettingId id, GameViewGraphicsClearReason reason) { return std::any_of(staged->clearedFields.begin(), staged->clearedFields.end(),
				[&](const auto& field) { return field.id == id && field.reason == reason; }); };
			test.Expect(cleared(GraphicsSettingId::UpscalingMode, GameViewGraphicsClearReason::ManagedWrite)
				&& cleared(GraphicsSettingId::InternalResolutionScale, GameViewGraphicsClearReason::ManagedWrite)
				&& cleared(GraphicsSettingId::UpscalingSharpness, GameViewGraphicsClearReason::IncompatibleCoupledOverride)
				&& staged->clearedFields.size() == 3u, "Native Off must clear matched fields and only its incompatible sharpening survivor.");
			fixture.Commit(staged); const auto state = fixture.owner.Read(); const auto* sharp = PreviewSource(*state, GraphicsSettingId::UpscalingSharpness);
			test.Expect(state->overrides.size() == 1u && PreviewOverride(*state, GraphicsSettingId::FixedExposureCompensation)
				&& PreviewMode(state->effective, GraphicsSettingId::UpscalingMode) == 0u && state->effective->internalWidth == 640u
				&& sharp && sharp->clearReason == GameViewGraphicsClearReason::IncompatibleCoupledOverride && sharp->intent == input.intent
				&& sharp->source == GameViewGraphicsSource::Game, "Exposure survives; coupled clearing must not falsely claim a direct C# sharpening write.");
		});

		registry.Add("PostProcess.View.Graphics.ManagedFailureAndStaleQualificationRollback", [](TestContext& test) {
			for (int change = 0; change != 4; ++change) {
				ManagedPreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}});
				const auto before = fixture.owner.Read(); const auto candidate = fixture.Stage(fixture.Managed({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{0}}}));
				const auto wrong = fixture.owner.QualifyManaged(candidate, fixture.context.lifecycle.backendResourceGeneration + 1u, fixture.context.frameId + 1u);
				test.Expect(!wrong.candidate && wrong.reason == GraphicsRequestReason::StaleLifetime && fixture.owner.Read() == before
					&& !fixture.owner.CommitManaged(candidate), "Failed exact qualification must preserve accepted values, intent and source as one root.");
				const auto qualified = fixture.owner.QualifyManaged(candidate, fixture.context.lifecycle.backendResourceGeneration, fixture.context.frameId + 1u);
				test.Expect(qualified.candidate != nullptr, "A matching copied completion must qualify before testing replacement races.");
				if (change == 0) ++fixture.context.lifecycle.playSessionGeneration;
				if (change == 1) { ++fixture.context.outputWidth; ++fixture.context.outputHeight; }
				if (change == 2) ++fixture.context.target->view->lifetimeGeneration;
				if (change == 3) ++fixture.context.target->camera->componentGeneration;
				fixture.RefreshBase(); fixture.owner.Capture(fixture.context);
				test.Expect(!fixture.owner.CanCommitManaged(qualified.candidate) && !fixture.owner.CommitManaged(qualified.candidate)
					&& fixture.owner.Read()->overrides == before->overrides && PreviewMode(before->effective) == 1u,
					"Play, resize, view and camera replacement must discard stale clearing without consuming sparse overrides or mutating old roots.");
				fixture.QualifyAutomatic(); test.Expect(PreviewMode(fixture.owner.Read()->effective) == 1u,
					"Retained preview must requalify rather than publish stale managed clearing.");
			}
		});

		registry.Add("PostProcess.View.Graphics.ManagedBoundaryWinsOverCapturedAndLatePreviewEdits", [](TestContext& test) {
			ManagedPreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}});
			auto overlap = fixture.Request(); overlap.patches = {{GraphicsSettingId::AntiAliasingMode, std::uint32_t{3}}}; const auto pending = fixture.Start(overlap);
			auto disjoint = fixture.Request(); disjoint.patches = {{GraphicsSettingId::FixedExposureCompensation, 1.5f}}; const auto survivor = fixture.owner.Enqueue(disjoint);
			const auto candidate = fixture.Stage(fixture.Managed({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{0}}}));
			const auto before = fixture.owner.Read(); const auto late = fixture.owner.Enqueue(overlap);
			test.Expect(fixture.owner.CanCommitManaged(candidate) && fixture.owner.ReadReceipt(pending.requestId)->state != GraphicsRequestState::Cancelled,
				"Late admission cannot invalidate an exact participant; Stage must not cancel live receipts.");
			fixture.Commit(candidate); const auto applied = fixture.owner.Read(); const auto cancelled = fixture.owner.ReadReceipt(pending.requestId);
			test.Expect(cancelled && cancelled->state == GraphicsRequestState::Cancelled && cancelled->reason == GraphicsRequestReason::ConflictingRequest
				&& PreviewMode(applied->effective) == 0u && PreviewSource(*applied, GraphicsSettingId::AntiAliasingMode)->source == GameViewGraphicsSource::ManagedGameplay,
				"Same-boundary managed acceptance must cancel older overlap and atomically become effective.");
			fixture.Succeed(pending); test.Expect(fixture.owner.Read()->effective == applied->effective,
				"Completion from cancelled native work must not restore its preview field.");
			const auto resumed = fixture.owner.Prepare(); test.Expect(resumed && resumed->requestId == survivor.requestId,
				"An older disjoint request must retain its receipt ID and rebase onto the new base.");
			fixture.Succeed(*resumed); test.Expect(!fixture.owner.Prepare(), "Late old-revision edits must settle without preparing replacement output.");
			const auto stale = fixture.owner.ReadReceipt(late.requestId);
			test.Expect(stale && stale->state == GraphicsRequestState::Rejected && stale->reason == GraphicsRequestReason::StaleRevision
				&& PreviewMode(fixture.owner.Read()->effective) == 0u && PreviewOverride(*fixture.owner.Read(), GraphicsSettingId::FixedExposureCompensation)
				&& PreviewMode(before->effective) == 1u, "Late overlap cannot undo C# ownership; disjoint work and old immutable snapshots survive.");
		});

		registry.Add("PostProcess.View.Graphics.LaterPreviewReclaimFollowAndRelifecyclePreserveSource", [](TestContext& test) {
			ManagedPreviewFixture fixture(test); fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}});
			const auto input = fixture.Managed({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{0}}}); fixture.Commit(fixture.Stage(input));
			fixture.Apply({{GraphicsSettingId::AntiAliasingMode, std::uint32_t{3}}}); const auto claimed = fixture.owner.Read();
			const auto* source = PreviewSource(*claimed, GraphicsSettingId::AntiAliasingMode);
			test.Expect(source && source->source == GameViewGraphicsSource::EditorPreview && source->inheritedSource == GameViewGraphicsSource::ManagedGameplay
				&& source->intent == input.intent && PreviewMode(claimed->effective) == 3u, "A later accepted edit reclaims its field while retaining inherited managed provenance.");
			auto follow = fixture.Request(); follow.followSettings = {GraphicsSettingId::AntiAliasingMode}; fixture.Succeed(fixture.Start(follow));
			const auto following = fixture.owner.Read(); const auto panel = TerraEngine::Editor::BuildGameViewGraphicsPanelField(*following, GraphicsSettingId::AntiAliasingMode);
			test.Expect(!panel.overrideValue && panel.source == GameViewGraphicsSource::ManagedGameplay && PreviewMode(following->effective) == 0u
				&& PreviewSource(*following, GraphicsSettingId::AntiAliasingMode)->intent == input.intent, "Follow must reveal Game(C#) instead of erasing accepted inherited ownership.");
			const auto revision = following->revision; ++fixture.context.lifecycle.playSessionGeneration; ++fixture.context.outputWidth; fixture.RefreshBase();
			fixture.owner.Capture(fixture.context); fixture.QualifyAutomatic(); const auto refreshed = fixture.owner.Read();
			test.Expect(refreshed->revision == revision && PreviewSource(*refreshed, GraphicsSettingId::AntiAliasingMode)->source == GameViewGraphicsSource::ManagedGameplay
				&& PreviewSource(*refreshed, GraphicsSettingId::AntiAliasingMode)->intent == input.intent
				&& refreshed->effective->lifecycle == fixture.context.lifecycle && refreshed->effective->outputWidth == fixture.context.outputWidth,
				"Same-project Play/resize refresh must retain per-field source without replaying managed requests or incrementing sparse revision.");
		});

		registry.Add("PostProcess.View.Graphics.PendingRecipeRebasesWithoutPhysicalLifetimeLoss", [](TestContext& test) {
			ManagedPreviewFixture fixture(test);
			const auto working = fixture.owner.Read()->effective;
			auto request = fixture.Request(); request.patches = {
				{GraphicsSettingId::AntiAliasingMode, std::uint32_t{1}}, {GraphicsSettingId::UpscalingMode, std::uint32_t{1}},
				{GraphicsSettingId::InternalResolutionScale, 0.5f}, {GraphicsSettingId::UpscalingSharpness, 0.25f}};
			const auto original = fixture.Start(request);
			// Only revision/publication metadata changes: the exact same values,
			// certificate and accepted-intent owner remain physically compatible.
			auto equivalent = std::make_shared<GraphicsSettingsSnapshot>(*fixture.context.base);
			++equivalent->revision; ++equivalent->publishedFrameId; fixture.context.base = equivalent;
			fixture.owner.Capture(fixture.context);
			test.Expect(fixture.owner.Pending() && fixture.owner.Pending()->candidateId == original.candidateId,
				"Equivalent base republication must not retire compatible pending UI work.");
			// A real inherited value/catalog refresh needs a new candidate, but
			// cannot turn an accepted edit into a false physical-lifetime failure.
			auto changed = std::make_shared<GraphicsSettingsSnapshot>(*equivalent); ++changed->revision;
			for(auto& field : changed->values) if(field.id == GraphicsSettingId::VariableRateShading) field.value = true;
			fixture.context.base = changed;
			fixture.context.descriptors = std::make_shared<std::vector<GraphicsSettingDescriptor>>(*fixture.context.descriptors);
			fixture.owner.Capture(fixture.context);
			test.Expect(!fixture.owner.Pending() && fixture.owner.Read()->effective == working
				&& fixture.owner.ReadReceipt(original.requestId)->state != GraphicsRequestState::Cancelled,
				"Same-owner refresh must retain the usable image and admitted request while discarding stale resource work.");
			fixture.owner.Complete({original.candidateId, true, fixture.context.lifecycle.backendResourceGeneration,
				++fixture.context.frameId, GraphicsRequestReason::None, {}});
			const auto rebased = fixture.owner.Prepare();
			test.Expect(rebased && rebased->requestId == original.requestId && rebased->candidateId != original.candidateId
				&& rebased->context.base == changed, "The original request must rebuild against the current immutable context.");
			fixture.owner.Complete({original.candidateId, true, fixture.context.lifecycle.backendResourceGeneration,
				++fixture.context.frameId, GraphicsRequestReason::None, {}});
			fixture.owner.Capture(fixture.context);
			test.Expect(fixture.owner.Pending()->candidateId == rebased->candidateId && fixture.owner.Read()->effective == working,
				"A late completion for discarded native work must never promote an old base.");
			fixture.Succeed(*rebased);
			test.Expect(fixture.owner.ReadReceipt(original.requestId)->state == GraphicsRequestState::Applied
				&& PreviewMode(fixture.owner.Read()->effective) == 1u && fixture.owner.Read()->effective->internalWidth == 320u,
				"The rebased coupled edit must settle the original receipt after qualification.");
			// ResetAll is a recipe, not the old affected-field diff. After a catalog
			// refresh, an accepted managed write still supersedes that whole reset.
			auto reset = fixture.Request(); reset.resetAll = true; const auto oldReset = fixture.Start(reset);
			fixture.context.descriptors = std::make_shared<std::vector<GraphicsSettingDescriptor>>(*fixture.context.descriptors);
			fixture.owner.Capture(fixture.context); const auto newReset = fixture.owner.Prepare();
			test.Expect(newReset && newReset->requestId == oldReset.requestId && newReset->overrides.empty(),
				"Requalification must preserve the original reset-all operation.");
			fixture.Commit(fixture.Stage(fixture.Managed({{GraphicsSettingId::VariableRateShading, false}})));
			test.Expect(fixture.owner.ReadReceipt(oldReset.requestId)->state == GraphicsRequestState::Cancelled
				&& fixture.owner.ReadReceipt(oldReset.requestId)->reason == GraphicsRequestReason::ConflictingRequest,
				"A managed publication must still supersede an older rebased reset-all recipe.");
		});

		registry.Add("PostProcess.View.Graphics.EditorIngressDeclaresProtectedPostFrameAccess", [](TestContext& test) {
			// Exercise the actual scheduler declaration, not copied source strings:
			// the editor reads publication and queues intent; Render owns visibility.
			const auto declaration = TerraEngine::Editor::MakeEditorSchedulerDeclaration();
			test.Expect(declaration.phase == "PostFrame" && declaration.mainThread && declaration.hardBoundary
				&& declaration.phaseKind == TerraEngine::Scheduling::WorkerSystemPhaseKind::ProtectedCommit
				&& declaration.boundaryClassification == TerraEngine::Scheduling::HardBoundaryClassification::Protected,
				"Game View UI ingress must use the scheduler's existing protected PostFrame boundary.");
			test.Expect(std::find(declaration.reads.begin(), declaration.reads.end(), "GameViewGraphicsPublication") != declaration.reads.end()
				&& std::find(declaration.writes.begin(), declaration.writes.end(), "GameViewGraphicsRequestQueue") != declaration.writes.end(),
				"Editor publication reads and request-queue writes must be visible to scheduler diagnostics.");
			test.Expect(std::find(declaration.writes.begin(), declaration.writes.end(), "GameViewGraphicsPublication") == declaration.writes.end(),
				"Editor request admission must not declare ownership of native effective publication.");
		});

	}
}
