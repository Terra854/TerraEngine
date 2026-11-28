// Immutable, native-prepared authoring state for one exact camera view.
#pragma once
#include "GraphicsSettingsTypes.h"
#include "Renderer/Graph/PostProcessCustomPass.h"
#include <memory>

namespace TerraEngine::Renderer::GraphicsSettings
{
	struct PostProcessViewAuthoringInput;
	struct PostProcessAuthoringFrame
	{
		GraphicsTarget target;
		GraphicsLifecycleStamp lifecycle;
		GraphicsRevision authoringRevision = 0u;
		GraphicsRevision inheritedRevision = 0u;
		GraphicsRevision sourceSettingsRevision = 0u;
		std::uint64_t authoredResourceRevision = 0u;
		std::uint64_t preparedFromFrameId = 0u;
		std::shared_ptr<const GraphicsSettingsSnapshot> settings;
		std::shared_ptr<const PreparedPostProcessCustomPassSet> effects;
		// Retained copied layers, never live scene storage. Joined preparation can
		// reproject these exact authoring inputs against a proposed Game root.
		std::shared_ptr<const PostProcessViewAuthoringInput> source;
		std::vector<GraphicsSettingId> gameInherited;
		bool HasEnabledEffects() const noexcept;
	};
}
