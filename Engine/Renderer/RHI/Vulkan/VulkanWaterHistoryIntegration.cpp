#include "VulkanWaterHistoryIntegration.h"
#include "VulkanWaterHistoryAnchor.h"
#include "Resource/ResourceManager.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include "Renderer/Graph/RenderGraph.h"
#include <cstring>
#include <glm/gtc/matrix_inverse.hpp>
namespace TerraEngine::Renderer::Vulkan
{
	bool KeepCommissionedWaterTopology(const PostProcessTargetBundle *prior, const RenderViewPresentationInput &view,
									   const GraphicsSettings::GraphicsSettingsSnapshot &settings,
									   const PreparedPostProcessViewResources &resources) noexcept
	{
		if (!prior || !prior->passes || !prior->passes->waterStaging ||
			prior->key != MakePostProcessTargetKey(view, resources.rendererGeneration) ||
			prior->borrowedOffscreenImage != resources.passes.sceneColorSource.image ||
			prior->passes->waterHistoryViewLifetime != (view.graphicsView ? view.graphicsView->lifetimeGeneration : 0))
			return false;
		const auto graph = BuildPostProcessGraphSettings(settings);
		GraphicsSettings::GraphicsAAConfiguration aa;
		if (!graph.temporalResolve || GraphicsSettings::ResolveGraphicsAAConfiguration(settings.values, aa) !=
										  GraphicsSettings::GraphicsRequestReason::None)
			return false;
		const auto native = ReadWaterRasterTarget(prior->passes->waterStaging);
		const auto samples = aa.sampleCount == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
		const auto width = GraphicsSettings::ResolveGraphicsAAInternalDimension(resources.sourceExtent.width, aa);
		const auto height = GraphicsSettings::ResolveGraphicsAAInternalDimension(resources.sourceExtent.height, aa);
		if (native.rendererGeneration != resources.rendererGeneration ||
			native.backendGeneration != resources.backendResourceGeneration ||
			native.targetGeneration != resources.sourceTargetGeneration ||
			native.viewId != resources.passes.waterViewId || prior->sceneColor.format != resources.sourceFormat ||
			native.color.format != resources.sourceFormat || native.depth.format != resources.passes.depthFormat ||
			native.depth.samples != samples || native.depth.extent.width != width ||
			native.depth.extent.height != height || prior->internalExtent.width != width ||
			prior->internalExtent.height != height || prior->outputExtent.width != resources.sourceExtent.width ||
			prior->outputExtent.height != resources.sourceExtent.height ||
			bool(prior->passes->cameraRate) != aa.variableRateShading)
			return false;
		// Scene views have no invented authored camera. Their exact physical
		// owner facts above qualify the tuple; authored-camera metadata adds its
		// independent compatibility certificate whenever that certificate exists.
		if (prior->compatibility)
		{
			const auto &c = *prior->compatibility;
			return c.backendResourceGeneration == resources.backendResourceGeneration &&
				   c.physicalPassGeneration == resources.sourceTargetGeneration &&
				   c.colorFormat == resources.sourceFormat && c.internalWidth == width && c.internalHeight == height &&
				   c.outputWidth == resources.sourceExtent.width && c.outputHeight == resources.sourceExtent.height &&
				   c.rasterSamples == samples && c.variableRateShading == aa.variableRateShading;
		}
		return true;
	}
	struct WaterHistoryCameraCache
	{
		WaterRasterTarget depth;
		std::shared_ptr<WaterHistoryPipeline> pipeline;
		bool supportsEffects = false;
	};
	namespace
	{
		bool Matches(const WaterRasterTarget &a, const WaterRasterTarget &b)
		{
			return a.rendererGeneration == b.rendererGeneration && a.backendGeneration == b.backendGeneration &&
				   a.viewId == b.viewId && a.targetGeneration == b.targetGeneration && a.depth.image == b.depth.image &&
				   a.depth.view == b.depth.view && a.depth.extent.width == b.depth.extent.width &&
				   a.depth.extent.height == b.depth.extent.height && a.depth.samples == b.depth.samples &&
				   a.depth.format == b.depth.format && a.depth.usage == b.depth.usage && a.owner == b.owner;
		}
		bool HasCoherentRetainedOrigins(const WaterSurfaceUpload*source)
		{
			if(!source)return true;
			for(std::size_t i=0;i<source->bodies.size();++i)
				if(!ReadWaterHistoryRenderedAnchor(*source,i))return false;
			return source->bodies.size()==source->preparedBodyRows.size()&&source->bodies.size()==source->renderedRows.size();
		}
		std::vector<std::uint32_t> Words(const char *path)
		{
			auto &m = ResourceManager::Instance();
			const auto bytes = m.ReadFileBytes(m.ResolveEngineAssetPath(path));
			if (bytes.empty() || bytes.size() % 4)
				return {};
			std::vector<std::uint32_t> w(bytes.size() / 4);
			std::memcpy(w.data(), bytes.data(), bytes.size());
			return w;
		}
	} // namespace
	bool PrepareCameraWaterHistory(const WaterHistoryCameraInput &in, std::shared_ptr<WaterHistoryCameraCache> &cache,
								   WaterHistoryCameraPrepared &out, std::string &reason)
	{
		out = {};
		reason.clear();
		if (!in.temporalEnabled)
			return true;
		if (!in.temporal || !in.motion || !in.resolve || !in.temporal->provenance.current ||
			in.motion->prepared.current != in.temporal->provenance.current)
		{
			reason = "Water coverage has no exact actual native motion/history packet.";
			return false;
		}
		try
		{
			WaterHistoryPlanRequest request;
			request.temporalEnabled = true;
			request.currentHistory = in.temporal->provenance.current;
			request.previousHistory = in.temporal->provenance.previous;
			if (in.current)
				request.currentSurface = ReadWaterFrameUpload(*in.current);
			request.currentEffects = in.currentEffects;
			// Only the exact accepted predecessor may supply vacated geometry.
			// A normal cut/resize/rebase has no prior and must not borrow stale Water.
			if (request.previousHistory && in.acceptedPrevious)
				request.acceptedPreviousSurface = ReadWaterFrameUpload(*in.acceptedPrevious);
			if (request.previousHistory)
				request.acceptedPreviousEffects = in.acceptedPreviousEffects;
			std::memcpy(&request.currentView, &in.motion->prepared.shader, sizeof(in.motion->prepared.shader));
			const auto &history = *request.currentHistory;
			if (!history.publication || history.presentationIndex >= history.publication->presentationInputs.size())
			{
				reason = "Water coverage history has no retained native presentation.";
				return false;
			}
			const auto &view = history.publication->presentationInputs[history.presentationIndex];
			request.currentReference = view.referenceFrame.canonicalOrigin;
			request.nativeViewId = in.depth.viewId;
			request.nativeTargetGeneration = in.depth.targetGeneration;
			request.samples = std::uint32_t(in.depth.depth.samples);
			// Commissioned native camera depth is forward RH_ZO LESS/EQUAL. A
			// reverse-depth route needs its exact pipeline convention added here.
			request.reverseDepth = false;
			const auto inverse = glm::inverse(in.motion->prepared.shader.currentRasterViewProjection);
			std::memcpy(request.currentView.inverseCurrentRasterViewProjection.data(), &inverse[0][0], 64);
			// Both camera and planner validate the same retained rendered anchor.
			// Ocean uses its exact prepared view origin; finite River/wave sources
			// retain their canonical boundary anchor without resampling old fields.
			if (!HasCoherentRetainedOrigins(request.currentSurface.get()) ||
				!HasCoherentRetainedOrigins(request.acceptedPreviousSurface.get()))
			{
				reason = "Water history row has a stale or invalid retained rendered origin/field.";
				return false;
			}
			const auto plan = PrepareWaterHistoryPlan(request, reason);
			if (!plan)
				return reason.empty();
			auto candidate = cache;
			const bool needsEffects = !plan->effects.empty();
			if (!candidate || !Matches(candidate->depth, in.depth) || (needsEffects && !candidate->supportsEffects))
			{
				const auto mesh = Words("Shaders/Water/WaterSurface.mesh.spv");
				const auto coverage = Words(request.samples == 4 ? "Shaders/Water/WaterHistoryCoverage4.frag.spv"
																 : "Shaders/Water/WaterHistoryCoverage1.frag.spv");
				const auto normalize = Words("Shaders/Water/WaterHistory.comp.spv");
				const auto effectMesh = needsEffects ? Words("Shaders/Water/WaterStream.mesh.spv") : std::vector<std::uint32_t>{};
				const auto effectCoverage = needsEffects ? Words(request.samples == 4
					? "Shaders/Water/WaterHistoryEffects4.frag.spv" : "Shaders/Water/WaterHistoryEffects1.frag.spv")
					: std::vector<std::uint32_t>{};
				WaterHistoryPipelineRequest pipeline{in.physical,
													 in.device,
													 in.allocator,
													 in.depth,
													 in.meshShaderEnabled,
													 in.fragmentStoresAndAtomicsEnabled,
													 in.sampleRateShadingEnabled,
													 false,
													 mesh,
													 coverage,
													 normalize,
													 effectMesh, effectCoverage};
				candidate = std::make_shared<WaterHistoryCameraCache>();
				candidate->depth = in.depth;
				candidate->supportsEffects = needsEffects;
				if (needsEffects && (effectMesh.empty() || effectCoverage.empty()))
				{
					reason = "Water transient coverage shaders are missing from the installed renderer.";
					return false;
				}
				candidate->pipeline = PrepareWaterHistoryPipeline(pipeline, reason);
				if (!candidate->pipeline)
					return false;
			}
			const auto frame = PrepareWaterHistoryFrame(
				candidate->pipeline, plan, in.current, request.previousHistory ? in.acceptedPrevious : nullptr, reason);
			if (!frame)
				return false;
			const auto bindings =
				PrepareTemporalWaterBindings(in.resolve, frame, in.temporal->writeSlot, in.temporal->readSlot, reason);
			if (!bindings)
				return false;
			out = {frame, bindings};
			cache = std::move(candidate);
			return true;
		}
		catch (const std::exception &error)
		{
			reason = error.what();
			return false;
		}
	}
} // namespace TerraEngine::Renderer::Vulkan
