#pragma once
#include <volk.h>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

struct UIRenderBatch;
namespace TerraEngine::TestSupport
{
	class GameViewRateWitnessGpu;
	// The parent supplies the actual output-resolution one-sample overlay pass
	// and retains it with the capture. Device-owned UI/global layouts are borrowed.
	struct GameViewHudRateWitnessCreateInfo
	{
		VkDevice device = VK_NULL_HANDLE;
		VkRenderPass renderPass = VK_NULL_HANDLE;
		std::uint32_t colorAttachmentCount = 0;
		VkDescriptorSetLayout globalLayout = VK_NULL_HANDLE, uiStreamLayout = VK_NULL_HANDLE;
		std::shared_ptr<GameViewRateWitnessGpu> histogram;
		VkExtent2D outputExtent{};
		// True only when actual enabled pipelineFragmentShadingRate and
		// fragmentStoresAndAtomics permit this observing fragment module.
		bool rateObservationEnabled = false;
		std::span<const std::uint32_t> meshShader, fragmentShader;
	};
	// Testing-only pipeline over the real UI triangle stream, never an alternate
	// final composition. The histogram is independent of scene/coarse witnesses.
	class GameViewHudRateWitness final
	{
	public:
		~GameViewHudRateWitness();
		GameViewHudRateWitness(const GameViewHudRateWitness&) = delete;
		GameViewHudRateWitness& operator=(const GameViewHudRateWitness&) = delete;
		static std::shared_ptr<GameViewHudRateWitness> Create(const GameViewHudRateWitnessCreateInfo&, std::string& reason) noexcept;
		VkPipeline Pipeline() const noexcept;
		VkPipelineLayout Layout() const noexcept;
		const std::shared_ptr<GameViewRateWitnessGpu>& Histogram() const noexcept;
		bool MatchesExtent(VkExtent2D) const noexcept;
	private:
		struct State;
		explicit GameViewHudRateWitness(std::unique_ptr<State>);
		std::unique_ptr<State> state;
	};
	// Independent fixed authoring: black/white halves fill [8,8,24,24), outside
	// every matrix score crop. Neither helper reads images or observed rates.
	bool AppendGameViewHudRateMarker(UIRenderBatch&, VkExtent2D outputExtent);
	std::vector<std::uint32_t> MakeGameViewHudRateMask(VkExtent2D outputExtent);
}
