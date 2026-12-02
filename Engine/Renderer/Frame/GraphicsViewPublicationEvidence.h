// Exact CPU settings-to-view association. A sealed frame is not a GPU receipt.
#pragma once

#include <cstdint>
#include <memory>

namespace TerraEngine::Renderer
{
	struct RenderFramePublication;

	// Retaining the original immutable root avoids copying camera, Water, and
	// draw data or accidentally reading replacement owners from a live scene.
	struct GraphicsViewPublicationEvidence
	{
		std::shared_ptr<const RenderFramePublication> publication;
		std::uint32_t publicationIndex = 0;
	};
}
