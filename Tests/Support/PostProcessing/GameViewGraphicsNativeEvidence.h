// Opt-in test-only serializer for actual normal-camera matrix observations.
#pragma once
#include "FrameColorReadback.h"
#include "GameViewPerformanceTelemetry.h"
#include "Renderer/RHI/Vulkan/VulkanContext.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include <nlohmann/json.hpp>

namespace TerraEngine::TestSupport
{
	struct GameViewNativeDeviceFacts
	{
		std::string adapter;
		std::uint32_t driver=0,api=0;
		std::uint64_t renderer=0,backend=0;
		bool validationRequested=false,validationEnabled=false;
		std::optional<std::uint64_t> validationErrors;
		nlohmann::json targetFormats; // Exact native formats/usages, absent when not captured.
	};
	struct GameViewNativeEvidenceJob
	{
		std::string runNonce,bootId,hostType,caseId,requestId,hostManifestSha256;
		std::shared_ptr<const Renderer::RenderFramePublication> publication;
		std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> canonicalGame;
		VulkanContext::RecordedGraphicsView recorded;
		bool sensitiveRateWitnessFixture = false; // Copied from the hash-checked opt-in host manifest.
	};
	struct GameViewNativeWitness
	{
		std::uint64_t frameId=0,settingsRevision=0,renderer=0,backend=0,viewLifetime=0;
		Renderer::GraphicsSettings::GraphicsViewIdentity view;
		std::uint64_t targetGeneration=0,commandSerial=0;
		std::uint64_t submitSerial=0,completionSerial=0;
		std::uint64_t observedEligibleFragments=0,observedCoarseFragments=0;
		std::optional<std::uint64_t> observedSensitiveFragments,observedSensitiveCoarseFragments;
		// Genuine completed histogram bytes/metadata from the native witness owner.
		nlohmann::json artifact;
	};
	struct GameViewNativeDisplay
	{
		FrameColorIdentity identity;
		std::uint64_t sampledGeneration=0,contentSerial=0,submitSerial=0,completionSerial=0;
	};
	struct GameViewNativeContent
	{
		FrameColorIdentity identity;
		std::string graphicsProfileId,graphicsProfileSha256,poseFileSha256,archiveControlsSha256;
		// Caller verified these actual immutable camera/object/deformation owners.
		// The serializer never manufactures geometry qualification from a name.
		nlohmann::json actualOwnerProof;
	};
	struct GameViewNativeObservation
	{
		GameViewNativeDeviceFacts device;
		std::optional<GameViewPerformanceGpuTiming> performance; // Exact completed native query owner, when available.
		const FrameColorPixels* pixels=nullptr;
		std::optional<std::uint64_t> completionSerial,commandSerial,processingTargetGeneration;
		std::optional<GameViewNativeWitness> witness;
		// Independently completed actual output-resolution UI observations.
		std::optional<GameViewNativeWitness> hudWitness;
		const FrameColorPixels* hudBeforePixels = nullptr;
		std::optional<GameViewNativeDisplay> display;
		std::optional<GameViewNativeContent> content;
		// These resolve facts are supplied only by the real native pass owner.
		std::optional<std::string> colorResolveMode,depthResolveMode,identityResolveMode;
		std::optional<std::uint32_t> motionDepthSample;
	};
	class GameViewGraphicsNativeEvidence
	{
	public:
		~GameViewGraphicsNativeEvidence();
		// All three MATRIX_ROOT/RUN_NONCE/HOST_TYPE variables are mandatory.
		// Disabled/malformed opt-in never writes anywhere or launches anything.
		static std::unique_ptr<GameViewGraphicsNativeEvidence> OpenFromEnvironment(std::string& reason) noexcept;
		bool PublishBaseline(const Renderer::GraphicsSettings::GraphicsCatalogCapabilities& capabilities,
			const GameViewNativeDeviceFacts& device,std::string& reason) noexcept;
		// Caller obtains recorded from ReadRecordedGraphicsViews(publication.frameId)
		// under the protected owner; that native DTO has no independent frame tag.
		std::optional<GameViewNativeEvidenceJob> ResolveNextMatchingJob(
			std::shared_ptr<const Renderer::RenderFramePublication> publication,
			const VulkanContext::RecordedGraphicsView& recorded,
			std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> canonicalGame,
			std::string& reason) noexcept;
		bool SubmitObservation(const GameViewNativeEvidenceJob& job,const GameViewNativeObservation& observation,
			std::string& reason) noexcept;
		// Match the independently authored digest using the mask's little-endian uint ABI.
		static bool MatchesRateMaskDigest(std::span<const std::uint32_t> words, std::string_view digest) noexcept;
	private:
		struct State;
		explicit GameViewGraphicsNativeEvidence(std::unique_ptr<State> value);
		std::unique_ptr<State> state;
	};
}
