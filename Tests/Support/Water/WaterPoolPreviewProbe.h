// Testing-only observer/ingress. A missing owned plan cannot start simulation.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
namespace TerraEngine::Water { class WaterSystem; }
namespace TerraEngine::TestSupport::WaterPreview
{
	class WaterPoolPreviewProbe
	{
	public:
		~WaterPoolPreviewProbe();
		// Call after the actual protected Water publication, using its real engine
		// observer frame. This is not a renderer accepted/completed frame claim.
		void ObserveProtected(Water::WaterSystem&,std::uint64_t engineFrameId) noexcept;
	private:
		struct State;
		explicit WaterPoolPreviewProbe(std::unique_ptr<State>);
		std::unique_ptr<State> state;
		friend std::unique_ptr<WaterPoolPreviewProbe> CreateOwnedPreviewProbe(std::string&) noexcept;
	};
	// Validate opt-in/output-root/nonce/plan-path/body scope once. The protected
	// observer emits actual owners first, then freezes one late-published plan.
	std::unique_ptr<WaterPoolPreviewProbe> CreateOwnedPreviewProbe(std::string& reason) noexcept;
}
