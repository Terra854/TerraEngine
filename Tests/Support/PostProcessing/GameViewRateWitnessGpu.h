#pragma once
#include "GameViewRateWitnessProtocol.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsTypes.h"
#include "Renderer/RHI/Vulkan/VulkanCommonIncludes.h"
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace TerraEngine::TestSupport
{
	struct RateWitnessIdentity
	{
		Renderer::GraphicsSettings::GraphicsLifecycleStamp lifecycle;
		Renderer::GraphicsSettings::GraphicsViewIdentity view;
		std::uint64_t frameId=0,settingsRevision=0,targetGeneration=0,rateImageGeneration=0,inputColorFrameId=0;
		std::uint32_t publicationIndex=0;
		VkExtent2D rasterExtent{};
	};
	class GameViewRateWitnessGpu;
	struct RateWitnessRecording
	{
		std::shared_ptr<const GameViewRateWitnessGpu> lifetime;
		std::uint64_t recordingId=0;
		VkCommandBuffer command=VK_NULL_HANDLE;
	};
	struct RateWitnessSubmission
	{
		VkCommandBuffer command=VK_NULL_HANDLE;
		VkFence fence=VK_NULL_HANDLE;
		std::uint64_t fenceEpoch=0,submitSerial=0;
		std::uint32_t frameSlot=0;
		bool operator==(const RateWitnessSubmission&) const = default;
	};
	struct RateWitnessResult
	{
		RateWitnessIdentity identity;
		RateWitnessSubmission submission;
		GameViewRateWitness::Header header;
		GameViewRateWitness::Counters counters;
		GameViewRateWitness::HistogramValidation validation=GameViewRateWitness::HistogramValidation::Malformed;
		std::uint64_t recordingId=0;
	};
	// Testing-only owner, one exact camera command. It submits/waits/polls
	// nothing. Retain its Recording until actual completion or command discard.
	class GameViewRateWitnessGpu final : public std::enable_shared_from_this<GameViewRateWitnessGpu>
	{
	public:
		~GameViewRateWitnessGpu();
		GameViewRateWitnessGpu(const GameViewRateWitnessGpu&)=delete;
		GameViewRateWitnessGpu& operator=(const GameViewRateWitnessGpu&)=delete;
		static std::shared_ptr<GameViewRateWitnessGpu> Create(VkPhysicalDevice,VkDevice,VmaAllocator,
			const GameViewRateWitness::Header&,std::span<const std::uint32_t> mask,
			const RateWitnessIdentity&,std::string& reason) noexcept;
		// Immutable layout: set2,binding0,one storage buffer,fragment-only stages.
		// The actual geometry pipeline retains its original per-mesh set1.
		// Immutable uploaded header, for exact independent HUD admission.
		const GameViewRateWitness::Header& Header() const noexcept;
		VkDescriptorSet DescriptorSet() const noexcept;
		VkDescriptorSetLayout DescriptorSetLayout() const noexcept;
		std::span<const std::uint32_t> EligibleMask() const noexcept;
		std::optional<RateWitnessRecording> RecordBegin(VkCommandBuffer,std::string& reason) noexcept;
		bool RecordEnd(const RateWitnessRecording&,std::string& reason) noexcept;
		bool MarkSubmitted(const RateWitnessRecording&,const RateWitnessSubmission&,std::string& reason) noexcept;
		// Caller supplies the observation of the exact newly armed fence epoch.
		// A completed zero/invalid histogram is returned honestly for rejection.
		bool ReadCompleted(const RateWitnessSubmission&,VkResult observedFenceResult,RateWitnessResult&,std::string& reason) const noexcept;
	private:
		struct State;
		explicit GameViewRateWitnessGpu(std::unique_ptr<State>);
		std::unique_ptr<State> state;
	};
}
