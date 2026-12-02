// One settings selection is shared by graph planning and sealed presentation.
// Authoring owns custom effects, but its base values do not replace a qualified
// final Game View preview layer chosen by the common resolver.
#pragma once
#include "Renderer/Graph/RenderGraph.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include "Renderer/GraphicsSettings/PostProcessAuthoringFrame.h"

namespace TerraEngine::Renderer
{
	inline void BindPostProcessPresentationSettings(const RenderFrameSnapshot& snapshot,
		const RenderFrameViewRequest& view,RenderViewPresentationInput& presentation)
	{
		presentation.graphicsSettings=SelectGraphicsSettingsForView(snapshot,view);
		presentation.graphicsAuthoring.reset();
		if(!view.graphicsCamera||!view.graphicsView)return;
		for(const auto& authoring:snapshot.cameraPostProcessAuthoring)
			if(authoring&&authoring->target.camera==view.graphicsCamera&&authoring->target.view==view.graphicsView&&
				authoring->lifecycle==snapshot.graphicsSettingsLifecycle)
			{
				// Retain the same immutable effect/authoring resources independently
				// from the final settings root used for native preparation/recording.
				presentation.graphicsAuthoring=authoring;
				return;
			}
	}
	// First-camera admission requires the exact prepared owner, not equal values
	// or a requested revision. A black loading present supplies none of this proof.
	inline bool HasPreparedRuntimePostProcessOwner(const RenderViewPresentationInput& presentation,
		const std::shared_ptr<const GraphicsSettings::PostProcessAuthoringFrame>& prepared,
		const GraphicsSettings::GraphicsLifecycleStamp& lifecycle) noexcept
	{
		return prepared && prepared->settings && prepared->target.camera && prepared->target.view
			&& prepared->target.view->outputKind == RenderOutputKind::MainRuntimeView
			&& prepared->target.view->outputId == presentation.output.outputId
			&& prepared->target.view->viewType == presentation.output.diagnosticsView
			&& presentation.output.kind == RenderOutputKind::MainRuntimeView
			&& presentation.graphicsAuthoring == prepared && presentation.graphicsSettings == prepared->settings
			&& presentation.graphicsCamera == prepared->target.camera && presentation.graphicsView == prepared->target.view
			&& prepared->lifecycle == lifecycle && prepared->settings->lifecycle == lifecycle
			&& lifecycle.backendResourceGeneration != 0
			&& prepared->settings->postProcessResourceGeneration == lifecycle.backendResourceGeneration;
	}

}
