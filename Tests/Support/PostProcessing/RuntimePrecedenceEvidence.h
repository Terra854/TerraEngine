// Independent opt-in receiver for normal exported runtime precedence evidence.
#pragma once
#include "Renderer/Graph/RenderFramePublication.h"
#include "Renderer/RHI/Vulkan/VulkanContext.h"
#include "GameViewGraphicsNativeEvidence.h"
#include <memory>
#include <optional>
#include <string>

namespace TerraEngine::TestSupport
{
	// Separate image-only handshake around a rejected request. These retained
	// owners describe an actual normal output, never an automation camera render.
	struct PrecedenceImageJob
	{
		std::string runNonce, bootId, hostType, caseId, role;
		std::uint64_t commandId=0, beforeCommandId=0;
		std::shared_ptr<const Renderer::RenderFramePublication> publication;
		VulkanContext::RecordedGraphicsView recorded;
		std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> canonicalGame;
	};
	struct PrecedenceImageObservation
	{
		const FrameColorPixels* pixels=nullptr;
		std::uint64_t completionSerial=0, commandSerial=0;
		std::optional<GameViewNativeDisplay> display;
		bool editorMode=true;
	};
	class TERRAENGINE_API PrecedenceImageEvidence
	{
	public:
		~PrecedenceImageEvidence();
		static std::unique_ptr<PrecedenceImageEvidence> OpenFromEnvironment(std::string& reason) noexcept;
		std::optional<PrecedenceImageJob> ResolveNextMatchingJob(
			std::shared_ptr<const Renderer::RenderFramePublication> publication,
			const VulkanContext::RecordedGraphicsView& recorded,
			std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> canonicalGame,
			std::string& reason) noexcept;
		bool SubmitObservation(const PrecedenceImageJob& job, const PrecedenceImageObservation& observation,
			std::string& reason) noexcept;
	private:
		struct State;
		explicit PrecedenceImageEvidence(std::unique_ptr<State> value);
		std::unique_ptr<State> state;
	};
	struct RuntimePrecedenceFrame
	{
		std::shared_ptr<const Renderer::RenderFramePublication> publication;
		// Read this exact frame's RecordedGraphicsViews under the protected owner.
		VulkanContext::RecordedGraphicsView recorded;
		// Canonical Game root, not a camera projection or editor preview snapshot.
		std::shared_ptr<const Renderer::GraphicsSettings::GraphicsSettingsSnapshot> canonicalGame;
		std::optional<Renderer::GraphicsSettings::GraphicsRequestReceipt> managedReceipt;
		std::uint64_t submittedFrameId=0,submitSerial=0,completionSerial=0,commandSerial=0;
		bool editorMode=true; // Actual backend flag; absent proof fails closed.
	};
	class TERRAENGINE_API RuntimePrecedenceEvidence
	{
	public:
		~RuntimePrecedenceEvidence();
		// Only the exact three PRECEDENCE variables and ExportedRuntime opt in.
		static std::unique_ptr<RuntimePrecedenceEvidence> OpenFromEnvironment(std::string& reason) noexcept;
		std::optional<std::uint64_t> PendingManagedRequestId(std::string& reason) noexcept;
		// Supplied submission/completion serials must cover this actual ordinary
		// MainRuntime output. No requests, graphics writes or GPU work occur here.
		bool ObserveFrame(const RuntimePrecedenceFrame& frame,std::string& reason) noexcept;
		// Normal host may stop after a pinned Collected/Failed managed terminal
		// observation. Nonempty reason distinguishes Failed from clean completion.
		bool ShouldStop(std::string& reason) noexcept;
	private:
		struct State;
		explicit RuntimePrecedenceEvidence(std::unique_ptr<State> value);
		std::unique_ptr<State> state;
	};
}
