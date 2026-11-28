// Pure CPU contract tests: no Vulkan submission, image, or quality claim.
#include "TestHarness.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessHistory.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include "Renderer/RHI/Vulkan/VulkanPostProcessTargets.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include <array>
#include <limits>

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Renderer::Vulkan;
		struct HistoryFixture
		{
			PostProcessHistory owner;
			PostProcessHistoryScope scope;
			PostProcessHistorySignature signature;
			HistoryFixture()
			{
				scope.target.view = Renderer::GraphicsSettings::GraphicsViewIdentity{};
				scope.target.view->lifetimeGeneration = 1;
				scope.lifecycle = {1, 1, 1, 1};
				signature = {640, 360, 640, 360, 97, 126, 83, 1, 1, 1, 1, 1, 1, 1};
			}
			std::shared_ptr<Renderer::RenderFramePublication> Publication(std::uint64_t frame)
			{
				auto root = std::make_shared<Renderer::RenderFramePublication>();
				root->frameId = frame;
				root->rendererSessionGeneration = scope.lifecycle.rendererSessionGeneration;
				root->backendResourceGeneration = scope.lifecycle.backendResourceGeneration;
				auto settings = std::make_shared<Renderer::GraphicsSettings::GraphicsSettingsSnapshot>();
				settings->lifecycle = scope.lifecycle;
				Renderer::RenderViewPresentationInput view;
				view.graphicsView = scope.target.view;
				view.graphicsCamera = scope.target.camera;
				view.graphicsSettings = std::move(settings);
				view.output.kind = scope.target.view->outputKind;
				view.output.diagnosticsView = scope.target.view->viewType;
				view.output.outputId = scope.target.view->outputId;
				view.output.targetSize = {signature.outputWidth, signature.outputHeight};
				root->presentationInputs.push_back(std::move(view));
				return root;
			}
			auto Record(std::uint64_t token, std::uint64_t frame)
			{
				return owner.Record(token, scope, signature, Publication(frame), 0, frame, 0);
			}
		};
	}

	void RegisterPostProcessHistoryTests(TestRegistry& registry)
	{
		registry.Add("Renderer.PostProcess.History.AcceptedViewNotProducerTick", [](TestContext& c) {
			HistoryFixture f;
			auto first = f.Record(1, 1);
			c.Expect(first && !first->previous && !f.owner.Previous(f.scope, f.signature), "Recording must not publish history.");
			c.Expect(!f.Record(2, 2), "A second unresolved recording cannot silently share the same predecessor.");
			c.Expect(f.owner.Accept(1), "Exact successful submission can publish first history.");
			auto skipped = f.Record(2, 9);
			c.Expect(skipped && skipped->previous == first->current, "Skipped producer ticks retain the accepted view predecessor.");
			f.owner.Discard(2);
			c.Expect(f.owner.Previous(f.scope, f.signature) == first->current, "Abandoned recording cannot advance history.");
			auto next = f.Record(3, 14);
			c.Expect(next && next->previous == first->current && f.owner.Accept(3), "Next actual render uses accepted predecessor.");
			c.Expect(!f.owner.Accept(3) && !f.Record(3, 15), "Submission and recording tokens cannot replay.");
		});
		registry.Add("Renderer.PostProcess.History.CompletionAndRetirement", [](TestContext& c) {
			HistoryFixture f;
			auto first = f.Record(1, 1);
			c.Expect(first && f.owner.Accept(1), "First submission is retained without a fence.");
			f.owner.Complete(0, 5);
			c.Expect(f.owner.RetainedUseCount() == 1 && !f.owner.AttachCompletion(1, 0, 5), "Old signaled epochs cannot qualify unfenced work.");
			c.Expect(f.owner.AttachCompletion(1, 0, 6), "A newly armed epoch can own the submission.");
			auto second = f.Record(2, 2);
			std::weak_ptr<const Renderer::RenderFramePublication> root = first->current->publication;
			first.reset();
			f.owner.Retire(f.scope);
			c.Expect(!f.owner.Previous(f.scope, f.signature), "Retired view loses lookup eligibility.");
			f.owner.Complete(1, 100);
			c.Expect(f.owner.RetainedUseCount() == 2, "Another slot cannot release this submission.");
			f.owner.Complete(0, 6);
			c.Expect(f.owner.RetainedUseCount() == 1 && !root.expired(), "Recorded borrower retains its predecessor after producer completion.");
			f.owner.CompleteDeviceIdle();
			c.Expect(f.owner.RetainedUseCount() == 1, "Device idle cannot discard never-submitted borrowers.");
			f.owner.Discard(2); second.reset();
			c.Expect(root.expired(), "Final abandoned borrower releases retired publication.");
		});
		registry.Add("Renderer.PostProcess.History.ExactCompatibility", [](TestContext& c) {
			HistoryFixture f;
			c.Expect(f.Record(1, 1).has_value() && f.owner.Accept(1), "Seed accepted history.");
			const auto check = [&](PostProcessHistorySignature other) { c.Expect(!f.owner.Previous(f.scope, other), "A changed compatibility field resets history."); };
			auto s = f.signature; ++s.internalWidth; check(s);
			s = f.signature; ++s.outputHeight; check(s);
			s = f.signature; ++s.colorFormat; check(s);
			s = f.signature; ++s.depthFormat; check(s);
			s = f.signature; ++s.motionFormat; check(s);
			s = f.signature; ++s.scaleNumerator; check(s);
			s = f.signature; ++s.scaleDenominator; check(s);
			s = f.signature; ++s.reconstructionGeneration; check(s);
			s = f.signature; ++s.projectionGeneration; check(s);
			s = f.signature; ++s.cutGeneration; check(s);
			s = f.signature; ++s.worldOriginGeneration; check(s);
			s = f.signature; ++s.surfaceGeneration; check(s);
			auto scope = f.scope; ++scope.target.view->lifetimeGeneration;
			c.Expect(!f.owner.Previous(scope, f.signature), "View lifetimes never alias.");
			scope = f.scope; ++scope.lifecycle.backendResourceGeneration;
			c.Expect(!f.owner.Previous(scope, f.signature), "Backend lifetimes never alias.");
			scope = f.scope; ++scope.lifecycle.playSessionGeneration;
			c.Expect(!f.owner.Previous(scope, f.signature), "Play sessions never alias.");
		});
		registry.Add("Renderer.PostProcess.History.PublicationProofAndIdle", [](TestContext& c) {
			HistoryFixture f;
			auto root = f.Publication(1);
			++root->presentationInputs[0].graphicsView->lifetimeGeneration;
			c.Expect(!f.owner.Record(1, f.scope, f.signature, root, 0, 1, 0), "Copied caller labels cannot replace consumed view provenance.");
			root = f.Publication(1);
			c.Expect(!f.owner.Record(1, f.scope, f.signature, root, 1, 1, 0), "Absent presentation index is rejected.");
			c.Expect(!f.owner.Record(1, f.scope, f.signature, root, 0, 2, 0), "Frame must match the immutable publication.");
			c.Expect(f.Record(1, 1).has_value() && f.owner.Accept(1), "Rejected recordings do not consume token.");
			f.owner.Discard(1);
			c.Expect(f.owner.RetainedUseCount() == 1, "Discard cannot revoke accepted unfenced ownership.");
			f.owner.CompleteDeviceIdle();
			c.Expect(f.owner.RetainedUseCount() == 0 && f.owner.Previous(f.scope, f.signature), "Proven idle releases uses while preserving last accepted state.");
		});
		registry.Add("Renderer.PostProcess.History.CanonicalCameraCutsRejectOnlyTheNewRecording", [](TestContext& c) {
			// Actual copied camera evidence exercises the shared production cut
			// predicate. No Vulkan handle, submission or rendered image is invented.
			for (int kind = 0; kind != 3; ++kind) {
				HistoryFixture f; const auto first = f.Record(1u, 1u); c.Expect(first && f.owner.Accept(1u), "Seed actual accepted CPU provenance.");
				auto cut = f.Publication(2u); auto& pose = cut->presentationInputs[0];
				if (kind == 0) pose.referenceFrame.canonicalOrigin.cell.x = 1; // Both local eye translations remain zero after rebasing.
				if (kind == 1) { pose.viewMatrix[0][0] = -1.0f; pose.viewMatrix[2][2] = -1.0f; }
				if (kind == 2) pose.cameraLocalPosition.x = std::numeric_limits<float>::quiet_NaN();
				const auto& before = first->current->publication->presentationInputs[0];
				c.Expect(!ArePostProcessCamerasContinuous(before, pose), "Canonical teleport, orientation cut and invalid eye positions must all reject history borrowing.");
				auto recording = f.owner.Record(2u, f.scope, f.signature, cut, 0u, 2u, 0u, ArePostProcessCamerasContinuous(before, pose));
				c.Expect(recording && !recording->previous && f.owner.Previous(f.scope, f.signature) == first->current,
					"A reset recording has no predecessor but cannot wipe accepted history before submit acceptance.");
				f.owner.Discard(2u);
				c.Expect(f.owner.Previous(f.scope, f.signature) == first->current, "Discarding a cut preserves the last accepted provenance root.");
				// Invalid poses never qualify a following predecessor. A legitimate
				// cut can seed new accepted history, then continue from that exact view.
				if (kind != 2) {
					auto retry = std::make_shared<Renderer::RenderFramePublication>(*cut); retry->frameId = 3u;
					const auto reset = f.owner.Record(3u, f.scope, f.signature, retry, 0u, 3u, 0u, false);
					c.Expect(reset && !reset->previous && f.owner.Accept(3u), "Successful retry seeds a fresh accepted view after the cut.");
					auto following = std::make_shared<Renderer::RenderFramePublication>(*retry); following->frameId = 4u;
					const auto next = f.owner.Record(4u, f.scope, f.signature, following, 0u, 4u, 1u,
						ArePostProcessCamerasContinuous(retry->presentationInputs[0], following->presentationInputs[0]));
					c.Expect(next && next->previous == reset->current, "The next continuous view borrows only the new accepted cut frame.");
				}
			}
			HistoryFixture f; auto first = f.Publication(1u), rebased = f.Publication(2u);
			rebased->presentationInputs[0].referenceFrame.canonicalOrigin.offsetMetres.x = 1.0;
			c.Expect(ArePostProcessCamerasContinuous(first->presentationInputs[0], rebased->presentationInputs[0]),
				"Ordinary one-metre canonical movement remains continuous even if local eye coordinates both rebase to zero.");
		});

		registry.Add("Renderer.PostProcess.History.OddResizeResetsEvenWhenHalfExtentIsUnchanged", [](TestContext& c) {
			using namespace Renderer::GraphicsSettings;
			GraphicsAAConfiguration aa; const std::array<GraphicsSettingValue, 2> fields{{{GraphicsSettingId::UpscalingMode, std::uint32_t{1}}, {GraphicsSettingId::InternalResolutionScale, 0.5f}}};
			c.Expect(DeriveGraphicsAAConfiguration(fields, aa) == GraphicsRequestReason::None, "Half-resolution reconstruction derives.");
			HistoryFixture f; f.signature.internalWidth = ResolveGraphicsAAInternalDimension(640u, aa); f.signature.internalHeight = ResolveGraphicsAAInternalDimension(360u, aa);
			f.signature.scaleDenominator = 2u;
			const auto first = f.Record(1u, 1u); c.Expect(first && f.owner.Accept(1u), "Seed accepted half-resolution history.");
			const auto oldSignature = f.signature; f.signature.outputWidth = 641u; f.signature.outputHeight = 361u;
			f.signature.internalWidth = ResolveGraphicsAAInternalDimension(641u, aa); f.signature.internalHeight = ResolveGraphicsAAInternalDimension(361u, aa);
			c.Expect(f.signature.internalWidth == oldSignature.internalWidth && f.signature.internalHeight == oldSignature.internalHeight,
				"This odd resize deliberately leaves the floored internal dimensions unchanged.");
			const auto resized = f.Record(2u, 2u);
			c.Expect(resized && !resized->previous && f.owner.Previous(f.scope, oldSignature) == first->current,
				"Output shape is part of consumed history identity even when raster extent is unchanged.");
			f.owner.Discard(2u); c.Expect(f.owner.Previous(f.scope, oldSignature) == first->current, "A failed resize recording retains the last usable predecessor.");
			const auto reset = f.Record(3u, 3u); c.Expect(reset && !reset->previous && f.owner.Accept(3u), "An accepted resized frame establishes the new history.");
			const auto following = f.Record(4u, 4u);
			c.Expect(following && following->previous == reset->current && !f.owner.Previous(f.scope, oldSignature), "Following views must use the resized accepted predecessor, never the old-size frame.");
		});

		registry.Add("Renderer.PostProcess.History.PhysicalRasterAndReconstructionBridgeControlsReuse", [](TestContext& c) {
			using namespace Renderer::GraphicsSettings;
			GraphicsAAConfiguration aa; const std::array<GraphicsSettingValue, 2> fields{{{GraphicsSettingId::UpscalingMode, std::uint32_t{1}}, {GraphicsSettingId::InternalResolutionScale, 0.5f}}};
			c.Expect(DeriveGraphicsAAConfiguration(fields, aa) == GraphicsRequestReason::None, "Temporal reconstruction derives its actual physical requirements.");
			PostProcessTargetCompatibility raster; raster.backendResourceGeneration = 1u; raster.internalWidth = 320u; raster.internalHeight = 180u;
			raster.outputWidth = 640u; raster.outputHeight = 360u; raster.colorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
			raster.depthFormat = VK_FORMAT_D32_SFLOAT; raster.identityFormat = VK_FORMAT_R32G32B32A32_UINT;
			raster.physicalPassGeneration = 7u; raster.historyCompatibilityGeneration = 8u;
			const auto key = BuildPostProcessHistoryConfigurationSignature(aa, raster);
			c.Expect(key != 0u && key == BuildPostProcessHistoryConfigurationSignature(aa, raster), "The real copied physical configuration bridge must be deterministic and nonzero.");
			HistoryFixture f; f.signature.internalWidth = 320u; f.signature.internalHeight = 180u; f.signature.scaleDenominator = 2u; f.signature.reconstructionGeneration = key;
			c.Expect(f.Record(1u, 1u).has_value() && f.owner.Accept(1u), "Seed accepted bridge-qualified history.");
			// Post-resolve filtering and sharpening consume history output rather
			// than change its inputs; they neither duplicate nor invalidate it.
			for (const auto mode : {GraphicsAntiAliasingMode::FXAA, GraphicsAntiAliasingMode::SMAA, GraphicsAntiAliasingMode::CMAA2, GraphicsAntiAliasingMode::TAA}) {
				auto outputOnly = aa; outputOnly.antiAliasing = mode; outputOnly.sharpening = 0.5f;
				c.Expect(BuildPostProcessHistoryConfigurationSignature(outputOnly, raster) == key,
					"TAA plus upscaling shares the same accumulation; changing an output filter or sharpen strength must not create another history owner.");
			}
			for (int changed = 0; changed != 6; ++changed) {
				auto physical = raster; auto derived = aa;
				if (changed == 0) { derived.antiAliasing = GraphicsAntiAliasingMode::MSAA; derived.sampleCount = 4u; physical.rasterSamples = VK_SAMPLE_COUNT_4_BIT; }
				if (changed == 1) { physical.variableRateShading = true; physical.rateTexelWidth = physical.rateTexelHeight = 16u; physical.shadingRateProfileGeneration = 1u; }
				if (changed == 2) ++physical.physicalPassGeneration;
				if (changed == 3) ++physical.backendResourceGeneration;
				if (changed == 4) physical.colorFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
				if (changed == 5) { derived.upscaling = GraphicsUpscalingMode::Off; derived.antiAliasing = GraphicsAntiAliasingMode::TAA; derived.internalScale = 1.0f; physical.internalWidth = 640u; physical.internalHeight = 360u; }
				auto signature = f.signature; signature.reconstructionGeneration = BuildPostProcessHistoryConfigurationSignature(derived, physical);
				c.Expect(signature.reconstructionGeneration != key && !f.owner.Previous(f.scope, signature),
					"Coverage, rate profile, pass, backend, format or reconstruction changes must not borrow an incompatible accepted predecessor.");
			}
			auto activeRate = raster; activeRate.variableRateShading = true; activeRate.rateTexelWidth = activeRate.rateTexelHeight = 16u; activeRate.shadingRateProfileGeneration = 1u;
			auto activeAA = aa; activeAA.variableRateShading = true;
			f.signature.reconstructionGeneration = BuildPostProcessHistoryConfigurationSignature(activeAA, activeRate);
			const auto vrs = f.Record(2u, 2u); c.Expect(vrs && !vrs->previous && f.owner.Accept(2u), "A qualified active-rate profile establishes its own accepted history.");
			++activeRate.shadingRateProfileGeneration; auto replacement = f.signature;
			replacement.reconstructionGeneration = BuildPostProcessHistoryConfigurationSignature(activeAA, activeRate);
			c.Expect(replacement.reconstructionGeneration != f.signature.reconstructionGeneration && !f.owner.Previous(f.scope, replacement),
				"Changing the active VRS profile must invalidate history even when coverage, extents and view identity remain unchanged.");

		});

	}
}
