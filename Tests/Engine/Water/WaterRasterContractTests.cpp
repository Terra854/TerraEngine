// WaterRasterContractTests.cpp - real dry graph controls before water integration.
// Native raster/pick/VRS correctness is required by the installed early probe;
// headless graph assertions must never certify GPU attachment or fragment use.
#include "TestHarness.h"
#include "Renderer/Graph/RenderGraph.h"
#include <algorithm>
#include <array>
#include <vector>
#include <string_view>

namespace TerraEngine::Tests
{
	namespace
	{
		// ADL depends on the real view/settings types. Old headers compile and
		// report the missing four-argument seam as a failing runtime assertion.
		template<class View, class Settings>
		bool AppendWater(std::vector<Renderer::RenderPassNode>& passes, const View& view,
			const Settings& settings, bool required)
		{
			if constexpr(requires { AppendPostProcessRenderPasses(passes, view, settings, required); })
			{
				AppendPostProcessRenderPasses(passes, view, settings, required);
				return true;
			}
			else return false;
		}

		const Renderer::RenderPassNode& FindPass(TestContext& context,
			const std::vector<Renderer::RenderPassNode>& passes, std::string_view suffix)
		{
			const auto found = std::find_if(passes.begin(), passes.end(), [&](const auto& pass) {
				return pass.passId.ends_with(suffix);
			});
			context.Expect(found != passes.end(), "The actual camera graph omitted a required stage.");
			return *found;
		}

		std::uint64_t Depth(TestContext& context, const std::vector<Renderer::RenderResourceState>& resources)
		{
			const auto found = std::find_if(resources.begin(), resources.end(), [](const auto& resource) {
				return resource.semantic == Renderer::RenderResourceSemantic::SceneDepth;
			});
			context.Expect(found != resources.end(), "A water/dependent stage must declare its exact depth resource.");
			return found->resourceId;
		}

		void CheckWetGraph(TestContext& context, bool effects)
		{
			Renderer::RenderFrameSnapshot snapshot;
			Renderer::RenderFrameViewRequest view{RenderOutputKind::GameView, RenderViewType::Game, {640u, 360u}, 2u};
			snapshot.viewRequests.push_back(view);
			auto passes = Renderer::BuildDefaultRenderPasses(snapshot, {});
			Renderer::PostProcessGraphSettings settings;
			settings.executionAvailable = effects;
			settings.screenSpaceLighting = effects;
			settings.temporalResolve = effects;
			settings.internalSize = settings.outputSize = {640u, 360u};
			context.Expect(AppendWater(passes, view, settings, true),
				"Visible water requires an actual graph demand seam even when AA/effects are Off.");
			const auto& water = FindPass(context, passes, ".post.water-surface");
			const auto& overlay = FindPass(context, passes, ".post.overlay-composite");
			context.Expect(!water.inputs.empty() && !water.outputs.empty(),
				"Water must declare real staged input and final output dependencies.");
			for(const auto& input : water.inputs)
				for(const auto& output : water.outputs)
					context.Expect(input.resourceId != output.resourceId,
						"Water may not sample an attachment that the same stage overwrites.");
			const auto opaqueDepth = Depth(context, water.inputs);
			const auto finalDepth = Depth(context, water.outputs);
			context.Expect(opaqueDepth != finalDepth && Depth(context, overlay.inputs) == finalDepth,
				"Final composition must use visible-water depth, independently of opaque depth.");
			const auto& hiz = FindPass(context, passes, ".virtual-geometry-post-occlusion");
			context.Expect(std::any_of(hiz.inputs.begin(), hiz.inputs.end(), [&](const auto& input) {
				return input.resourceId == opaqueDepth;
			}) && std::none_of(hiz.inputs.begin(), hiz.inputs.end(), [&](const auto& input) {
				return input.resourceId == finalDepth;
			}), "Opaque Hi-Z must continue to consume only its original opaque depth.");
			if(effects)
			{
				const auto& lighting = FindPass(context, passes, ".post.screen-space-lighting");
				const auto& temporal = FindPass(context, passes, ".post.temporal-resolve");
				context.Expect(std::find(water.dependencies.begin(), water.dependencies.end(), lighting.passId) != water.dependencies.end()
					&& std::find(temporal.dependencies.begin(), temporal.dependencies.end(), water.passId) != temporal.dependencies.end(),
					"Qualified camera order must be opaque lighting, water, then temporal resolve.");
				context.Expect(Depth(context, lighting.inputs) == opaqueDepth && Depth(context, temporal.inputs) == finalDepth,
					"Opaque lighting and temporal reconstruction must use their corresponding depth owners.");
			}
			context.Expect(Renderer::ValidateRenderGraph(passes).valid,
				"Water graph ordering and resource dependencies must validate.");
		}
	}

	void RegisterWaterRasterContractTests(TestRegistry& registry)
	{
		registry.Add("Water.Raster.WetOffRequiresIndependentStaging", [](TestContext& context) { CheckWetGraph(context, false); });
		registry.Add("Water.Raster.OpaqueWaterTemporalDepthOrder", [](TestContext& context) { CheckWetGraph(context, true); });
		registry.Add("Water.Raster.DisabledWaterPreservesGraphStorage", [](TestContext& context) {
			Renderer::RenderFrameSnapshot snapshot;
			Renderer::RenderFrameViewRequest view{RenderOutputKind::GameView, RenderViewType::Game, {640u, 360u}, 2u};
			snapshot.viewRequests.push_back(view);
			auto passes = Renderer::BuildDefaultRenderPasses(snapshot, {});
			const auto* storage = passes.data();
			const auto size = passes.size(), capacity = passes.capacity();
			context.Expect(AppendWater(passes, view, Renderer::PostProcessGraphSettings{}, false),
				"The actual graph seam must support explicit disabled water demand.");
			context.Expect(passes.data() == storage && passes.size() == size && passes.capacity() == capacity,
				"Disabled water and effects must return before graph allocation or mutation.");
		});
		registry.Add("Water.Raster.DryOffGraphHasNoWaterStaging", [](TestContext& context) {
			Renderer::RenderFrameSnapshot snapshot;
			snapshot.viewRequests.push_back({RenderOutputKind::GameView, RenderViewType::Game, {640u, 360u}, 2u});
			const auto passes = Renderer::BuildDefaultRenderPasses(snapshot, {});
			constexpr std::array<std::string_view, 4> suffixes{
				".collect", ".virtual-geometry-main-occlusion", ".draw", ".virtual-geometry-post-occlusion"};
			context.Expect(passes.size() == suffixes.size(),
				"A dry AA-Off view must retain the existing four-node chain, without water staging.");
			for(std::size_t index = 0; index < passes.size(); ++index)
				context.Expect(passes[index].passId.ends_with(suffixes[index]),
					"The dry view must preserve existing geometry order and output ownership.");
			context.Expect(Renderer::ValidateRenderGraph(passes).valid,
				"The unchanged dry graph must retain legal resource dependencies.");
		});
	}
}
