// GameViewWindow.cpp — Game View Window Implementation
//
// Implements the editor window that renders the live game output, allowing developers to test gameplay within the editor.
// It manages the transition between editor and game camera modes and provides runtime performance statistics.

#include "GameViewWindow.h"
#include "ViewportLoadingIndicator.h"
#include "../Subsystems/MainEditorSubsystem.h"
#include "Engine/Renderer/RenderSystem.h"
#include "Engine/Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include "Engine/Renderer/RendererRecovery.h"
#include "Engine/Components/CameraComponent.h"
#include "Engine/Components/Transform.h"
#include "Engine/Core/Object/ObjectManager.h"
#include "Engine/UI/UISystem.h"
#include "Engine/Audio/AudioSystem.h"
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
#include "Tests/Support/PostProcessing/GameViewGraphicsFixtureControls.h"
#include "Tests/Support/PostProcessing/GameViewGraphicsReplayAdmission.h"
#include "Tests/Support/Water/WaterNativeTrace.h"
#endif
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cctype>
#include <limits>
#include <string>
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
#include "Tests/Support/PostProcessing/EditorPrecedenceBridge.h"
#include <cstdlib>
#include <filesystem>
#endif

namespace
{
	using namespace TerraEngine::Renderer::GraphicsSettings;
	const char* GraphicsReasonLabel(GraphicsRequestReason reason)
	{
		switch(reason)
		{
		case GraphicsRequestReason::None: return "Ready";
		case GraphicsRequestReason::InvalidSetting: return "Setting is not available";
		case GraphicsRequestReason::InvalidValue: return "Value is outside the supported range";
		case GraphicsRequestReason::Unsupported: return "Configuration is not supported";
		case GraphicsRequestReason::InvalidScope: return "Setting cannot be previewed here";
		case GraphicsRequestReason::StaleLifetime: return "View changed; try again";
		case GraphicsRequestReason::StaleRevision: return "Settings changed; try again";
		case GraphicsRequestReason::TargetUnavailable: return "Waiting for a Game camera";
		case GraphicsRequestReason::PreparationFailed: return "Graphics preparation failed";
		case GraphicsRequestReason::ConflictingRequest: return "Another change superseded this request";
		case GraphicsRequestReason::ExplicitCancellation: return "Change cancelled";
		default: return "Change was not applied";
		}
	}
	std::string GraphicsValueLabel(const GraphicsValue* value, GraphicsSettingId id)
	{
		if(!value) return "Not published";
		if(const auto* flag=std::get_if<bool>(value)) return *flag ? "On" : "Off";
		if(const auto* mode=std::get_if<std::uint32_t>(value))
		{
			constexpr const char* aa[]{"Off","FXAA","SMAA","CMAA2","4x MSAA","TAA"};
			constexpr const char* upscaling[]{"Off","Temporal"};
			constexpr const char* tone[]{"Legacy","Neutral","Filmic","GT7"};
			constexpr const char* exposure[]{"Legacy","Fixed","Automatic"};
			if(id==GraphicsSettingId::AntiAliasingMode && *mode<std::size(aa)) return aa[*mode];
			if(id==GraphicsSettingId::UpscalingMode && *mode<std::size(upscaling)) return upscaling[*mode];
			if(id==GraphicsSettingId::ToneMappingMode && *mode<std::size(tone)) return tone[*mode];
			if(id==GraphicsSettingId::ExposureMode && *mode<std::size(exposure)) return exposure[*mode];
			return std::to_string(*mode);
		}
		if(const auto* scalar=std::get_if<float>(value))
		{
			char text[32]; std::snprintf(text,sizeof(text),"%.3g",static_cast<double>(*scalar)); return text;
		}
		return "Configured by game";
	}
	std::string GraphicsFieldLabel(const GraphicsSettingDescriptor& descriptor)
	{
		// Discovery owns the actual field. Present its final name as readable words
		// rather than exposing the internal settings namespace in the popup.
		const auto dot=descriptor.name.find_last_of('.');
		const auto name=std::string_view(descriptor.name).substr(dot==std::string::npos ? 0 : dot+1);
		std::string label;
		for(const unsigned char c : name)
		{
			if(!label.empty() && std::isupper(c)) label+=' ';
			label+=static_cast<char>(c);
		}
		if(!label.empty()) label[0]=static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
		return label;
	}
	void DrawGameViewPlaceholder(const ImVec2& availableSize, const char* message)
	{
		// A content-free Game View emits one background rectangle and one label.
		// It deliberately avoids render-target, texture, stats, and UI-batch reads.
		const ImVec2 cursorPosition = ImGui::GetCursorScreenPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(
			cursorPosition,
			ImVec2(cursorPosition.x + availableSize.x, cursorPosition.y + availableSize.y),
			ImGui::GetColorU32(ImGuiCol_WindowBg));

		const ImVec2 textSize = ImGui::CalcTextSize(message);
		ImGui::SetCursorScreenPos(ImVec2(
			cursorPosition.x + (availableSize.x - textSize.x) * 0.5f,
			cursorPosition.y + (availableSize.y - textSize.y) * 0.5f));
		ImGui::TextUnformatted(message);
	}
}

GameViewWindow::GameViewWindow(MainEditorSubsystem* owner)
	: EditorWindow("Game View", true, "Rendering"), m_Owner(owner) {
	m_AspectRatios.push_back({ "Free Aspect", 0.0f, 0.0f, false });
	m_AspectRatios.push_back({ "16:9 Aspect", 16.0f, 9.0f, false });
	m_AspectRatios.push_back({ "16:10 Aspect", 16.0f, 10.0f, false });
	m_AspectRatios.push_back({ "Full HD (1920x1080)", 1920.0f, 1080.0f, true });
	m_AspectRatios.push_back({ "4K UHD (3840x2160)", 3840.0f, 2160.0f, true });
	m_AspectRatios.push_back({ "Stand. (4:3)", 4.0f, 3.0f, false });
}

// Closing the window ends its bounded diagnostics subscription immediately.
// No immutable scene owner is kept solely because the popup stopped drawing.
bool GameViewWindow::OnCloseRequested()
{
	RenderSystem::Instance().RequestGraphicsViewPublicationEvidence({});
	m_GraphicsEvidenceSettings.reset();
	return true;
}

void GameViewWindow::OnBeforeBegin()
{
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	if(!m_EditorPrecedenceInitialized)
	{
		m_EditorPrecedenceBridge = TerraEngine::TestSupport::EditorPrecedence::Bridge::FromEnvironment();
		m_EditorPrecedenceInitialized = true;
	}
	if(!m_TestGameViewFocused)
	{
		const auto* matrixRoot = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT");
		std::error_code error;
		const bool matrix = matrixRoot && std::filesystem::path(matrixRoot).is_absolute()
			&& std::filesystem::is_directory(matrixRoot, error) && !error;
		const auto* waterRoot = TerraEngine::TestSupport::WaterNativeTrace::OutputRoot();
		error.clear();
		const bool water = waterRoot && std::filesystem::path(waterRoot).is_absolute()
			&& std::filesystem::is_directory(waterRoot, error) && !error;
		const bool playing = RenderSystem::Instance().GetGraphicsSettingsLifecycleSnapshot().playSessionGeneration != 0;
		if((matrix || water || m_EditorPrecedenceBridge || TerraEngine::TestSupport::IsGameViewGraphicsReplayEnabled()) && playing)
		{
			// Select the actual docked tab after Play has installed its layout.
			// An earlier focus request can be lost when the editor opens a project.
			ImGui::SetNextWindowFocus(); ImGui::SetNextWindowCollapsed(false);
			m_TestGameViewFocused = true;
		}
	}
#endif
	// Begin can report a docked tab as collapsed, in which case OnGui is not
	// called. Clear this frame's request first and let an expanded active window
	// explicitly opt back in below. This keeps hidden/collapsed GPU work bounded.
	RenderSystem::Instance().SetGameViewSuppressed(true);
	RenderSystem::Instance().SetGameViewTargetSize(glm::uvec2(0u));
	UISystem::Instance().SetEditorGameViewPointer(glm::vec2(-1.0f, -1.0f), false, false);
}


void GameViewWindow::OnGui() {
	// --- Toolbar ---
	ImGui::SetNextItemWidth(150.0f);

	if (ImGui::BeginCombo("##aspect", m_AspectRatios[m_SelectedAspectRatioIndex].Name.c_str())) {

		for (int i = 0; i < static_cast<int>(m_AspectRatios.size()); i++) {
			bool isSelected = (m_SelectedAspectRatioIndex == i);
			if (ImGui::Selectable(m_AspectRatios[i].Name.c_str(), isSelected)) {
				m_SelectedAspectRatioIndex = i;
			}

			if (isSelected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}

	ImGui::SameLine();
	ImGui::SetNextItemWidth(100.0f);
	ImGui::SliderFloat("Scale", &m_Scale, 1.0f, 5.0f, "%.1fx");

	ImGui::SameLine();
	ImGui::Checkbox("Maximize On Play", &m_MaximizeOnPlay);
	ImGui::SameLine();
	// Reflect external mixer/managed changes every frame, then publish checkbox
	// edits through the same master-mix state without conflating mute with pause.
	m_MuteAudio = TerraEngine::Audio::AudioSystem::Instance().LatestMixSnapshot().master.muted;
	if(ImGui::Checkbox("Mute Audio", &m_MuteAudio)) {
		const auto currentMix = TerraEngine::Audio::AudioSystem::Instance().LatestMixSnapshot();
		std::string diagnostic;
		(void)TerraEngine::Audio::AudioSystem::Instance().SetMasterMix(currentMix.master.volume, m_MuteAudio, diagnostic);
	}
	ImGui::SameLine();
	// Unity-style toolbar text toggle behavior for stats.
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, m_StatsToggleRounding);
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, m_StatsTogglePadding);
	ImGui::PushStyleColor(ImGuiCol_Button, m_Stats ? m_StatsToggleActiveBg : m_StatsToggleInactiveBg);
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, m_StatsToggleHoverBg);
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, m_StatsToggleActiveBg);
	ImGui::PushStyleColor(ImGuiCol_Text, m_StatsToggleText);

	if (ImGui::Button("Stats")) {
		m_Stats = !m_Stats;
	}
	ImGui::PopStyleColor(4);
	ImGui::PopStyleVar(2);
	ImGui::SameLine();
	ImGui::Checkbox("Gizmos", &m_Gizmos);
	ImGui::SameLine();
	constexpr std::uint32_t kGameViewVirtualGeometryOutputId = 2u;
	if (!m_VirtualGeometryDebugModeInitialized)
	{
		m_VirtualGeometryDebugMode = RenderSystem::Instance().GetVirtualGeometryDebugVisualizationMode(RenderViewType::Game, kGameViewVirtualGeometryOutputId);
		m_VirtualGeometryDebugModeInitialized = true;
	}
	const VirtualGeometryDebugVisualizationMode normalizedDebugMode = NormalizeVirtualGeometryDebugVisualizationMode(m_VirtualGeometryDebugMode);
	if (normalizedDebugMode != m_VirtualGeometryDebugMode)
	{
		m_VirtualGeometryDebugMode = normalizedDebugMode;
		RenderSystem::Instance().SetVirtualGeometryDebugVisualizationMode(RenderViewType::Game, kGameViewVirtualGeometryOutputId, m_VirtualGeometryDebugMode);
	}
	int virtualGeometryDebugMode = static_cast<int>(m_VirtualGeometryDebugMode);
	ImGui::SetNextItemWidth(115.0f);
	const VirtualGeometryDebugVisualizationMode currentVirtualGeometryDebugMode =
		static_cast<VirtualGeometryDebugVisualizationMode>(virtualGeometryDebugMode);
	const bool virtualGeometryComboOpen = ImGui::BeginCombo("VG", ToString(currentVirtualGeometryDebugMode));
	if (ImGui::IsItemHovered())
	{
		// Keep the toolbar compact, but reveal the color legend on hover so
		// developers can understand a mode without opening external docs.
		ImGui::SetTooltip(
			"Virtual Geometry Visualizer\n%s",
			GetVirtualGeometryDebugVisualizationLegend(currentVirtualGeometryDebugMode));
	}
	if (virtualGeometryComboOpen)
	{
		for (const VirtualGeometryDebugVisualizationMode mode : GetVirtualGeometryDebugVisualizationModes())
		{
			const int modeIndex = static_cast<int>(mode);
			const bool selected = virtualGeometryDebugMode == modeIndex;
			if (ImGui::Selectable(ToString(mode), selected))
			{
				virtualGeometryDebugMode = modeIndex;
				m_VirtualGeometryDebugMode = mode;
				RenderSystem::Instance().SetVirtualGeometryDebugVisualizationMode(RenderViewType::Game, kGameViewVirtualGeometryOutputId, m_VirtualGeometryDebugMode);
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("%s\n%s", ToString(mode), GetVirtualGeometryDebugVisualizationLegend(mode));
			}
			if (selected)
			{
				ImGui::SetItemDefaultFocus();
			}
		}
		ImGui::EndCombo();
	}

	ImGui::SameLine();
	DrawGraphicsPopup();

	// --- Calculate Render Area ---
	ImVec2 availableSize = ImGui::GetContentRegionAvail();
	if (availableSize.x < 1.0f) availableSize.x = 1.0f;
	if (availableSize.y < 1.0f) availableSize.y = 1.0f;

	ImVec2 imageSize = availableSize;
	AspectRatio& option = m_AspectRatios[m_SelectedAspectRatioIndex];

	if (option.Width > 0 && option.Height > 0) {
		float targetRatio = option.Width / option.Height;
		float currentRatio = availableSize.x / availableSize.y;

		if (currentRatio > targetRatio) {
			imageSize.x = availableSize.y * targetRatio;
			imageSize.y = availableSize.y;
		} else {
			imageSize.x = availableSize.x;
			imageSize.y = availableSize.x / targetRatio;
		}
	}

	imageSize.x *= m_Scale;
	imageSize.y *= m_Scale;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	const bool matrixHost = TerraEngine::TestSupport::IsGameViewGraphicsMatrixHost("EditorGameView");
	const auto replay = TerraEngine::TestSupport::ReadGameViewGraphicsReplayPermit();
	const bool fixedValidationExtent = matrixHost || bool(m_EditorPrecedenceBridge) ||
		TerraEngine::TestSupport::IsGameViewGraphicsReplayEnabled() || TerraEngine::TestSupport::WaterNativeTrace::OutputRoot();
	const auto validationExtent = replay ? replay->outputExtent : glm::uvec2{640u, 360u};
	if (fixedValidationExtent)
	{
		// Use a reproducible real target even when an unattended desktop gives
		// the dock only a sliver of space. Fit the resulting texture in the dock.
		const float fit = std::min(availableSize.x / validationExtent.x, availableSize.y / validationExtent.y);
		imageSize = ImVec2(validationExtent.x * fit, validationExtent.y * fit);
	}
#endif
	// --- Update Cameras ---
	float aspect = (imageSize.y > 0.0001f) ? (imageSize.x / imageSize.y) : 1.0f;
	if (aspect <= 0.0001f) aspect = 1.0f;

	const bool isAssetPrefabEditing = m_Owner != nullptr && m_Owner->IsAssetPrefabEditingMode();
	const bool hasPrefabModeSceneCameras = !isAssetPrefabEditing && (m_Owner != nullptr) && m_Owner->TryApplyPrefabModeGameViewCameras(aspect);
	bool hasCameras = hasPrefabModeSceneCameras;
	std::vector<Object> cameras;
	if (!hasPrefabModeSceneCameras)
	{
		auto& objectManager = ObjectManager::instance();
		const std::uint64_t membershipRevision = objectManager.GetRuntimeActiveMembershipRevision();
		if (m_CameraActivityCache.NeedsRefresh(membershipRevision))
		{
			cameras = objectManager.getObjectsWithComponents<Transform, CameraComponent>();
			m_CameraActivityCache.Store(membershipRevision, !cameras.empty());
		}
		hasCameras = m_CameraActivityCache.hasActiveCamera;
		if (hasCameras && cameras.empty())
		{
			// Active cameras still need current transforms every frame. Only the
			// repeated empty query is retained by the generation cache.
			cameras = objectManager.getObjectsWithComponents<Transform, CameraComponent>();
			hasCameras = !cameras.empty();
			if (!hasCameras)
			{
				// Component enablement can change between the membership-generation
				// read and the component query. Preserve the observed empty result so
				// the remainder of this frame cannot present stale camera content.
				m_CameraActivityCache.Store(membershipRevision, false);
			}
		}

		const TerraEngine::Editor::GameViewUpdateDecision contentDecision =
			TerraEngine::Editor::BuildGameViewUpdateDecision(true, hasCameras, false, m_Stats);
		if (contentDecision.path == TerraEngine::Editor::GameViewUpdatePath::ContentFree)
		{
			RenderSystem::Instance().SetGameViewSuppressed(true);
			const char* message = isAssetPrefabEditing
				? "Game View paused while editing prefab asset"
				: "No objects with cameras in the hierarchy";
			DrawGameViewPlaceholder(availableSize, message);
			return;
		}

		const std::size_t cameraCount = isAssetPrefabEditing ? std::min<std::size_t>(cameras.size(), 1u) : cameras.size();
		// Iterate over the active camera snapshot; asset-prefab preview uses the
		// first active prefab camera only so one camera owns the Game View output.
		for (std::size_t cameraIndex = 0; cameraIndex < cameraCount; ++cameraIndex) {
			Object obj = cameras[cameraIndex];
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
			if (replay && ObjectManager::instance().getUUID(obj) != replay->camera.cameraId) continue;
#endif
			Transform* transform = objectManager.GetComponent<Transform>(obj);
			CameraComponent* camera = objectManager.GetComponent<CameraComponent>(obj);
			if (transform == nullptr || camera == nullptr)
			{
				continue;
			}

			// Each Game View camera owns its own bounded working frame. Keeping the
			// canonical origin with the request lets the renderer reconstruct world
			// identity without ever converting an astronomical address to float.
			const TerraEngine::Scene::WorldPose pose = transform->worldPose;
			const glm::vec3 localCameraPosition(0.0f);
			const glm::quat rot = pose.rotation;

			const glm::vec3 defaultForward(0.0f, 0.0f, -1.0f);
			const glm::vec3 forward = rot * defaultForward;
			glm::vec3 up = rot * camera->up;

			if (glm::length(up) < 0.0001f) up = glm::vec3(0.0f, 1.0f, 0.0f);

			const glm::mat4 view = glm::lookAt(localCameraPosition, localCameraPosition + forward, glm::normalize(up));
			// The Vulkan renderer and Hi-Z culling both expect 0..1 clip-space
			// depth, so use the explicit GLM helper instead of relying on
			// translation-unit include order for GLM_FORCE_DEPTH_ZERO_TO_ONE.
			glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(camera->verticalFovDegrees), aspect, camera->nearPlane, camera->farPlane);
			proj[1][1] *= -1;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
			if (matrixHost) proj = TerraEngine::TestSupport::GameViewGraphicsMatrixProjection();
			if (replay) proj = replay->projection;
#endif
			// Capture real object lifetimes at this protected UI producer. The renderer
			// revalidates this copied identity before publishing camera-scoped settings.
			const TerraEngine::Renderer::GraphicsSettings::GraphicsCameraTarget graphicsCamera{
				objectManager.getUUID(obj), objectManager.GetSceneGeneration(),
				objectManager.getObjectLifetimeGeneration(obj),
				objectManager.getObjectComponentGeneration(obj),
				objectManager.getObjectBindingGeneration(obj)};
			RenderSystem::Instance().SetGameViewCamera(view, proj, pose.position, graphicsCamera);
		}
	}

	const TerraEngine::Renderer::RendererRecoverySnapshot recoverySnapshot =
		RenderSystem::Instance().GetLatestRendererRecoverySnapshot();
	const bool recoveryActive = TerraEngine::Renderer::IsRendererRecoveryActive(recoverySnapshot.state);
	const TerraEngine::Editor::GameViewUpdateDecision updateDecision =
		TerraEngine::Editor::BuildGameViewUpdateDecision(true, hasCameras, recoveryActive, m_Stats);
	if (updateDecision.path == TerraEngine::Editor::GameViewUpdatePath::RendererRecovery)
	{
		const std::string status = std::string("Renderer unavailable: ")
			+ TerraEngine::Renderer::ToString(recoverySnapshot.state)
			+ (recoverySnapshot.message.empty() ? std::string{} : " - " + recoverySnapshot.message);
		DrawGameViewPlaceholder(availableSize, status.c_str());
		return;
	}

	// Only an active, renderable Game View publishes target and viewport work.
	// Hidden, collapsed, recovery, and camera-free paths leave the request empty.
	RenderSystem::Instance().SetGameViewSuppressed(false);
	glm::uvec2 gameTargetSize(
		static_cast<std::uint32_t>(std::max(1.0f, std::ceil(imageSize.x))),
		static_cast<std::uint32_t>(std::max(1.0f, std::ceil(imageSize.y))));
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	if (fixedValidationExtent) gameTargetSize = validationExtent;
#endif
	RenderSystem::Instance().SetGameViewTargetSize(gameTargetSize);
	UISystem::Instance().SetGameViewportSize(glm::vec2(imageSize.x, imageSize.y));

	// --- Draw Render ---
	const bool initialSceneHidden = RenderSystem::Instance().IsInitialSceneViewHidden(RenderViewType::Game);
	void* texID = (!initialSceneHidden && m_Owner != nullptr && updateDecision.queryRenderTexture) ? m_Owner->GetGameTextureID() : nullptr;
	ImVec2 cursorPos = ImGui::GetCursorScreenPos();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->AddRectFilled(cursorPos, ImVec2(cursorPos.x + availableSize.x, cursorPos.y + availableSize.y), ImGui::GetColorU32(ImGuiCol_WindowBg));

	ImVec2 imageMin = cursorPos;
	ImVec2 imageMax = ImVec2(cursorPos.x + availableSize.x, cursorPos.y + availableSize.y);

	if (texID && hasCameras && updateDecision.publishRuntimePointer) {
		float xOffset = (availableSize.x - imageSize.x) * 0.5f;
		float yOffset = (availableSize.y - imageSize.y) * 0.5f;
		imageMin = ImVec2(cursorPos.x + xOffset, cursorPos.y + yOffset);
		imageMax = ImVec2(imageMin.x + imageSize.x, imageMin.y + imageSize.y);

		ImGui::PushClipRect(cursorPos, ImVec2(cursorPos.x + availableSize.x, cursorPos.y + availableSize.y), true);
		ImGui::SetCursorScreenPos(imageMin);
		ImGui::Image((ImTextureID)texID, imageSize);
		ImGui::PopClipRect();

		const ImVec2 mousePosition = ImGui::GetIO().MousePos;
		const bool pointerInsideImage = !m_GraphicsPointerBlocked
			&& mousePosition.x >= imageMin.x
			&& mousePosition.x <= imageMax.x
			&& mousePosition.y >= imageMin.y
			&& mousePosition.y <= imageMax.y;
		glm::vec2 localPointerPosition(-1.0f, -1.0f);

		if (pointerInsideImage)
		{
			const glm::vec2 rawLocalPointerPosition(mousePosition.x - imageMin.x, mousePosition.y - imageMin.y);
			const UIRenderBatch currentUiBatch = UISystem::Instance().GetCombinedFrameBatch();
			const glm::vec2 logicalViewportSize = (currentUiBatch.viewportSize.x > 0.0f && currentUiBatch.viewportSize.y > 0.0f)
				? currentUiBatch.viewportSize
				: glm::vec2(imageSize.x, imageSize.y);

			// Letterboxed and scaled editor Game Views must translate the mouse
			// into the logical UI batch space, otherwise hover/clicks react as if
			// the UI were stretched across the full host window.
			localPointerPosition = glm::vec2(
				(rawLocalPointerPosition.x / std::max(imageSize.x, 1.0f)) * logicalViewportSize.x,
				(rawLocalPointerPosition.y / std::max(imageSize.y, 1.0f)) * logicalViewportSize.y);
		}

		// The editor translates ImGui's screen-space mouse into Game View-local
		// coordinates so UISystem can use the exact same hit-testing code as the
		// exported runtime without guessing about docking offsets.
		UISystem::Instance().SetEditorGameViewPointer(
			localPointerPosition,
			pointerInsideImage,
			ImGui::IsMouseDown(ImGuiMouseButton_Left));
	} else {
		UISystem::Instance().SetEditorGameViewPointer(glm::vec2(-1.0f, -1.0f), false, false);
		if (initialSceneHidden && hasCameras) {
			TerraEngine::Editor::DrawViewportLoadingIndicator(availableSize);
		} else {
			const char* text = !hasCameras ? "No objects with cameras in the hierarchy" : "No Camera Rendering";
			ImVec2 textSize = ImGui::CalcTextSize(text);
			ImGui::SetCursorScreenPos(ImVec2(cursorPos.x + (availableSize.x - textSize.x) * 0.5f, cursorPos.y + (availableSize.y - textSize.y) * 0.5f));
			ImGui::Text("%s", text);
		}
	}

	// The VG toolbar combo still controls visualization modes, but the retired
	// top-left diagnostic panel is intentionally absent. It was sourced from
	// renderer summary snapshots that can lag behind the live Game View path,
	// while the right-side Stats panel reads the completed draw counters.


	if (updateDecision.collectRenderStats) {
		RenderStatsSnapshot stats{};
		const bool statsReady = texID != nullptr
			&& hasCameras
			&& (m_Owner != nullptr)
			&& m_Owner->TryGetGameViewRenderStats(stats);

		std::array<std::string, 5> lines;
		if (statsReady) {
			char buffer[96];
			std::snprintf(buffer, sizeof(buffer), "FPS: %.1f", stats.fps);
			lines[0] = buffer;
			std::snprintf(buffer, sizeof(buffer), "Frame: %.2f ms", stats.frameTimeMs);
			lines[1] = buffer;
			std::snprintf(buffer, sizeof(buffer), "Draw Calls: %u", stats.drawCalls);
			lines[2] = buffer;
			std::snprintf(buffer, sizeof(buffer), "Triangles: %u", stats.triangleCount);
			lines[3] = buffer;
			// Keep the Game View focused on whether the frame is healthy. The
			// detailed meshlet, page, Hi-Z, and packet readbacks now live in the
			// Resource Residency window where they can be grouped without
			// covering the running game.
			lines[4] = stats.detailedRenderDiagnosticsRequested ? "Diagnostics: detailed" : "Diagnostics: compact";
		} else {
			lines[0] = "Stats unavailable";
			lines[1] = "No active camera/render stats";
		}

		float textWidth = 0.0f;
		int lineCount = 0;

		for (const std::string& line : lines) {

			if (line.empty()) {
				continue;
			}
			textWidth = std::max(textWidth, ImGui::CalcTextSize(line.c_str()).x);
			++lineCount;
		}

		const float panelPadding = 8.0f;
		const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
		const float availablePanelWidth = std::max(96.0f, imageSize.x - 20.0f);
		const float panelWidth = std::min(textWidth + panelPadding * 2.0f, availablePanelWidth);
		const float panelHeight = panelPadding * 2.0f + lineHeight * static_cast<float>(lineCount);
		const ImVec2 panelMax = ImVec2(imageMax.x - 10.0f, imageMin.y + 10.0f + panelHeight);
		const ImVec2 panelMin = ImVec2(panelMax.x - panelWidth, imageMin.y + 10.0f);

		drawList->AddRectFilled(panelMin, panelMax, IM_COL32(35, 35, 35, 195), 4.0f);
		float textY = panelMin.y + panelPadding;

		for (const std::string& line : lines) {

			if (line.empty()) {
				continue;
			}
			drawList->AddText(ImVec2(panelMin.x + panelPadding, textY), IM_COL32(232, 232, 232, 255), line.c_str());
			textY += lineHeight;
		}
	}
}

// This UI only queues copied project/view intent. GPU resources and effective
// settings are changed later by the renderer's protected publication boundary.
void GameViewWindow::DrawGraphicsPopup()
{
	auto& renderer=RenderSystem::Instance();
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	using namespace TerraEngine::TestSupport::EditorPrecedence;
	const auto testControl = m_EditorPrecedenceBridge ? m_EditorPrecedenceBridge->Poll(renderer.ReadGameViewGraphicsSettings(),
		renderer.GetGraphicsSettingsSnapshot(), ImGui::IsPopupOpen("GameViewGraphics")) : Control{};
	const auto observe = [&](const std::shared_ptr<const GameViewGraphicsSettingsState>& observed,
		bool drawn, bool open, bool first, std::vector<PanelField> fields = {}) {
		if(!m_EditorPrecedenceBridge) return;
		const auto previewId = m_EditorPrecedenceBridge->PreviewReceiptId(), managedId = m_EditorPrecedenceBridge->ManagedReceiptId();
		const bool backend = renderer.GetContext() && observed && observed->effective && observed->qualifiedBackendGeneration != 0
			&& observed->qualifiedBackendGeneration == observed->lifecycle.backendResourceGeneration && observed->effective->publishedFrameId != 0;
		// This joins the drawn panel to retained immutable CPU owners only.
		// Queue/fence/display proof must still come from the native recorder.
		PanelObservationContext context;
		if(observed && observed->effective)
			context.sealedPublication = renderer.FindGraphicsViewPublicationEvidence(observed->effective, observed->target);
		if(auto pending = renderer.GetPendingGraphicsSettingsResourcePreparation())
		{
			context.pendingSettings = std::make_shared<const GraphicsSettingsSnapshot>(std::move(pending->snapshot));
			context.pendingReceipt = renderer.GetGraphicsSettingsReceipt(pending->requestId);
			context.pendingBaseRevision = pending->baseRevision;
			context.pendingIntent = std::move(pending->acceptedIntent);
		}
		if(const auto scene = renderer.ReadSceneViewGraphicsSettings())
		{
			context.sceneEffective = scene->effective; context.sceneView = scene->view; context.sceneLifecycle = scene->lifecycle;
			context.sceneRevision = scene->revision;
		}
		m_EditorPrecedenceBridge->Observe(observed, renderer.GetGraphicsSettingsSnapshot(), backend, drawn,
			open, m_EditorPrecedenceUpdateSerial, first, std::move(fields),
			previewId ? renderer.ReadGameViewGraphicsSettingsReceipt(previewId) : std::nullopt,
			managedId ? renderer.GetGraphicsSettingsReceipt(managedId) : std::nullopt, context);
	};
#endif
	const bool openGraphics = ImGui::Button("Graphics");
	if(openGraphics
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
		|| testControl.action == Action::Open
#endif
		) ImGui::OpenPopup("GameViewGraphics");
	const bool popupOpen=ImGui::IsPopupOpen("GameViewGraphics");
	// Subscribe only while this diagnostics popup (or its opt-in test observer)
	// needs an exact settings-to-publication association. Closed ordinary UI
	// releases the bounded retained roots instead of keeping world data alive.
	const auto observedSettings = renderer.ReadGameViewGraphicsSettings();
	bool retainPublication = popupOpen;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	retainPublication = retainPublication || bool(m_EditorPrecedenceBridge);
#endif
	const auto evidenceSettings = retainPublication && observedSettings ? observedSettings->effective : nullptr;
	if(m_GraphicsEvidenceSettings.lock() != evidenceSettings)
	{
		renderer.RequestGraphicsViewPublicationEvidence(evidenceSettings);
		m_GraphicsEvidenceSettings = evidenceSettings;
	}
	// Consume the dismissing click too, even when ImGui closed the popup at
	// frame start; that click must never activate gameplay beneath the panel.
	m_GraphicsPointerBlocked=m_GraphicsPopupWasOpen || popupOpen;
	m_GraphicsPopupWasOpen=popupOpen;
	if(!popupOpen) m_GraphicsScalarEditId=0;
	ImGui::SetNextWindowSizeConstraints(ImVec2(400,0),ImVec2(540,640));
	if(!ImGui::BeginPopup("GameViewGraphics"))
	{
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
		observe(renderer.ReadGameViewGraphicsSettings(), false, false, false);
#endif
		return;
	}
	const auto state=renderer.ReadGameViewGraphicsSettings();
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	++m_EditorPrecedenceUpdateSerial;
	const bool firstPublication = state && state->effective && state->effective != m_EditorPrecedenceLastEffective;
	if(state) m_EditorPrecedenceLastEffective = state->effective;
	std::vector<PanelField> observedFields;
#endif
	if(!state)
	{
		#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
		observe(state, true, true, false);
		#endif
		ImGui::TextDisabled("Waiting for graphics settings"); ImGui::EndPopup(); return;
	}
	if(m_GraphicsScalarProject!=state->projectGeneration)
	{
		m_GraphicsScalarProject=state->projectGeneration; m_GraphicsScalarEditId=0; m_GraphicsRequestId=0;
	}
	const bool pending=state->status==GameViewGraphicsStatus::Pending;
	const bool requestBlocked=pending || state->status==GameViewGraphicsStatus::WaitingForCamera;
	if(state->status==GameViewGraphicsStatus::WaitingForCamera) ImGui::TextWrapped("Waiting for a valid Game camera.");
	else if(pending) ImGui::TextDisabled("Preparing change; rendering the previous settings");
	else if(state->status==GameViewGraphicsStatus::Rejected) ImGui::TextDisabled("Change rejected; previous settings retained");
	if(state->effective)
	{
		const auto& active=*state->effective;
		ImGui::Text("Render %u x %u  ->  Output %u x %u",active.internalWidth,active.internalHeight,active.outputWidth,active.outputHeight);
		ImGui::TextDisabled("Toolbar Scale changes display zoom only.");
	}
	else ImGui::TextDisabled("No effective render configuration published");

	// A choice submits only the affected preview settings for native qualification.
	const auto submit=[&](std::vector<GraphicsSettingValue> patches) {
		GameViewGraphicsRequest request;
		request.projectGeneration=state->projectGeneration; request.expectedRevision=state->revision;
		request.lifecycle=state->lifecycle; request.target=state->target;
		request.patches=std::move(patches);
		const auto receipt=renderer.QueueGameViewGraphicsSettings(std::move(request));
		m_GraphicsRequestId=receipt.requestId;
		return receipt;
	};
	const auto descriptorFor=[&](GraphicsSettingId id)->const GraphicsSettingDescriptor* {
		return state->descriptors ? FindGraphicsSetting(*state->descriptors,id) : nullptr;
	};
	const auto patchesFor=[&](GraphicsSettingId id,GraphicsValue value) {
		std::vector<GraphicsSettingValue> patches{{id,std::move(value)}};
		if(id==GraphicsSettingId::UpscalingMode)
		{
			const bool temporal=std::get<std::uint32_t>(patches.front().value)==1;
			patches.push_back({GraphicsSettingId::InternalResolutionScale,temporal ? 0.5f : 1.0f});
			// Explicit Off must remove any inherited sharpening as well as scale.
			// Temporal retains current sharpness, or starts at the identity value.
			float sharpness=0;
			const auto field=TerraEngine::Editor::BuildGameViewGraphicsPanelField(*state,GraphicsSettingId::UpscalingSharpness);
			if(temporal && field.effective) if(const auto* current=std::get_if<float>(field.effective)) sharpness=*current;
			patches.push_back({GraphicsSettingId::UpscalingSharpness,sharpness});
		}
		return patches;
	};
	const auto supported=[&](std::span<const GraphicsSettingValue> patches,std::string& reason) {
		// Native-size Off remains a valid preview operation even when the
		// device has not qualified temporal resources. Only this complete neutral
		// tuple may bypass unavailable temporal-companion descriptor flags.
		const bool neutralOff=patches.size()==3 && std::all_of(patches.begin(),patches.end(),[](const auto& patch) {
			return (patch.id==GraphicsSettingId::UpscalingMode && patch.value==GraphicsValue{std::uint32_t{0}})
				|| (patch.id==GraphicsSettingId::InternalResolutionScale && patch.value==GraphicsValue{1.0f})
				|| (patch.id==GraphicsSettingId::UpscalingSharpness && patch.value==GraphicsValue{0.0f});
		});
		for(const auto& patch : patches)
		{
			const auto* descriptor=descriptorFor(patch.id);
			if(!descriptor || (!descriptor->available && !neutralOff) || !descriptor->cameraScope
				|| descriptor->activation==GraphicsActivation::NextLaunch || descriptor->activation==GraphicsActivation::ProfileOnly)
			{
				reason=descriptor && !descriptor->detail.empty() ? descriptor->detail : "This view has not qualified the setting.";
				return false;
			}
			if(!descriptor->options.empty() && std::find(descriptor->options.begin(),descriptor->options.end(),patch.value)==descriptor->options.end())
			{ reason="This option is not qualified for the current view."; return false; }
		}
		// Request eligibility uses copied values only. Success here is never a
		// claim that native target preparation or an actual rendered frame passed.
		auto values=state->effective ? state->effective->values : std::vector<GraphicsSettingValue>{};
		for(const auto& patch : patches)
		{
			const auto found=std::find_if(values.begin(),values.end(),[&](const auto& value){return value.id==patch.id;});
			if(found==values.end()) values.push_back(patch); else *found=patch;
		}
		GraphicsAAConfiguration configuration;
		const auto result=ResolveGraphicsAAConfiguration(values,configuration);
		if(result!=GraphicsRequestReason::None) { reason=GraphicsReasonLabel(result); return false; }
		return true;
	};
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	if(m_EditorPrecedenceBridge && testControl.action == Action::Patch)
	{
		std::string reason;
		if(requestBlocked) m_EditorPrecedenceBridge->Rejected("The actual popup controls are blocked while pending or waiting for a camera.");
		else if(!supported(testControl.patches, reason)) m_EditorPrecedenceBridge->Rejected(reason);
		else m_EditorPrecedenceBridge->Submitted(submit(testControl.patches));
	}
#endif
	const auto drawSource=[&](GraphicsSettingId id) {
		const auto field=TerraEngine::Editor::BuildGameViewGraphicsPanelField(*state,id);
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
		if(m_EditorPrecedenceBridge)
		{
			PanelField row; row.id = id; row.source = field.source; row.reason = field.reason; row.clearReason = field.clearReason;
			if(field.effective) row.effective = *field.effective;
			if(field.requested) row.requested = *field.requested;
			if(field.overrideValue) row.overrideValue = *field.overrideValue;
			observedFields.push_back(std::move(row));
		}
#endif
		const bool managed=field.source==GameViewGraphicsSource::ManagedGameplay;
		ImGui::TextDisabled("Effective: %s | %s",GraphicsValueLabel(field.effective,id).c_str(),
			field.source==GameViewGraphicsSource::EditorPreview ? "Editor preview" : managed ? "Game (C#)" : "Game");
		if(field.clearReason==GameViewGraphicsClearReason::ManagedWrite)
			ImGui::TextWrapped("The accepted C# change replaced this preview override.");
		else if(field.clearReason==GameViewGraphicsClearReason::IncompatibleCoupledOverride)
			ImGui::TextWrapped("This preview value was removed because it conflicts with the accepted game settings.");
		if(field.requested && (!field.effective || *field.requested!=*field.effective))
			ImGui::TextDisabled("Requested: %s",GraphicsValueLabel(field.requested,id).c_str());
		if(field.reason!=GraphicsRequestReason::None) ImGui::TextWrapped("%s",GraphicsReasonLabel(field.reason));
	};
	const auto drawChoice=[&](GraphicsSettingId id,const char* label,std::span<const GraphicsValue> choices) {
		ImGui::PushID(static_cast<int>(id));
		const auto field=TerraEngine::Editor::BuildGameViewGraphicsPanelField(*state,id);
		// Show the published value for inherited and overridden fields alike.
		const auto preview=GraphicsValueLabel(field.effective,id);
		ImGui::SetNextItemWidth(235);
		ImGui::BeginDisabled(requestBlocked);
		if(ImGui::BeginCombo(label,preview.c_str()))
		{
			for(const auto& value : choices)
			{
				const auto patches=patchesFor(id,value); std::string reason;
				const bool available=supported(patches,reason);
				ImGui::BeginDisabled(!available);
				if(ImGui::Selectable(GraphicsValueLabel(&value,id).c_str(),field.effective && *field.effective==value)) submit(patches);
				if(!available && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s",reason.c_str());
				ImGui::EndDisabled();
			}
			ImGui::EndCombo();
		}
		ImGui::EndDisabled(); drawSource(id); ImGui::PopID();
	};
	const std::array<GraphicsValue,6> aa{0u,1u,2u,3u,4u,5u};
	const std::array<GraphicsValue,2> upscaling{0u,1u}, switches{false,true};
	ImGui::Separator();
	drawChoice(GraphicsSettingId::UpscalingMode,"Upscaling",upscaling);
	// Scale is coupled to upscaling, but its accepted value and source must
	// remain visible when C# changes it independently of the option selector.
	ImGui::TextUnformatted("Internal resolution scale");
	drawSource(GraphicsSettingId::InternalResolutionScale);
	drawChoice(GraphicsSettingId::AntiAliasingMode,"Anti-Aliasing",aa);
	drawChoice(GraphicsSettingId::VariableRateShading,"Variable Rate Shading",switches);

	const auto drawScalar=[&](const GraphicsSettingDescriptor& descriptor,const char* label) {
		const auto id=descriptor.id; const auto field=TerraEngine::Editor::BuildGameViewGraphicsPanelField(*state,id);
		const auto* published=field.effective ? std::get_if<float>(field.effective) : nullptr;
		const auto* fallback=std::get_if<float>(&descriptor.defaultValue);
		float value=m_GraphicsScalarEditId==static_cast<std::uint32_t>(id) ? m_GraphicsScalarEditValue : published ? *published : fallback ? *fallback : 0;
		const auto* minimum=descriptor.minimum ? std::get_if<float>(&*descriptor.minimum) : nullptr;
		const auto* maximum=descriptor.maximum ? std::get_if<float>(&*descriptor.maximum) : nullptr;
		std::string reason; const auto patches=patchesFor(id,value);
		const bool available=supported(patches,reason);
		ImGui::PushID(static_cast<int>(id)); ImGui::BeginDisabled(requestBlocked || !available);
		ImGui::SetNextItemWidth(180);
		if(ImGui::DragFloat(label,&value,0.01f,minimum ? *minimum : 0,maximum ? *maximum : 0,"%.3f",ImGuiSliderFlags_AlwaysClamp))
		{ m_GraphicsScalarEditId=static_cast<std::uint32_t>(id); m_GraphicsScalarEditValue=value; }
		if(ImGui::IsItemDeactivatedAfterEdit())
		{ submit(patchesFor(id,value)); m_GraphicsScalarEditId=0; }
		if(!available && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s",reason.c_str());
		ImGui::EndDisabled(); drawSource(id); ImGui::PopID();
	};
	if(const auto* sharpness=descriptorFor(GraphicsSettingId::UpscalingSharpness)) drawScalar(*sharpness,"Sharpening");
	if(ImGui::TreeNode("Effects and color"))
	{
		if(state->descriptors) for(const auto& descriptor : *state->descriptors)
		{
			const auto number=static_cast<std::uint32_t>(descriptor.id);
			if(number<65 || !descriptor.cameraScope || descriptor.authoringScope!=GraphicsAuthoringScope::None
				|| IsGraphicsAASetting(descriptor.id)) continue;
			const auto label=GraphicsFieldLabel(descriptor);
			if(descriptor.valueKind==GraphicsValueKind::Boolean) drawChoice(descriptor.id,label.c_str(),switches);
			else if(descriptor.valueKind==GraphicsValueKind::Unsigned32 && !descriptor.options.empty()) drawChoice(descriptor.id,label.c_str(),descriptor.options);
			else if(descriptor.valueKind==GraphicsValueKind::Scalar) drawScalar(descriptor,label.c_str());
		}
		ImGui::TreePop();
	}
	auto receipt=state->lastReceipt;
	if(m_GraphicsRequestId)
	{
		const auto own=renderer.ReadGameViewGraphicsSettingsReceipt(m_GraphicsRequestId);
		if(own && (!receipt || own->sequence>=receipt->sequence)) receipt=own;
	}
	if(receipt)
	{
		if(receipt->state==GraphicsRequestState::Rejected || receipt->state==GraphicsRequestState::Cancelled)
			ImGui::TextWrapped("Unchanged: %s",receipt->detail.empty() ? GraphicsReasonLabel(receipt->reason) : receipt->detail.c_str());
		else if(receipt->state!=GraphicsRequestState::Applied) ImGui::TextDisabled("Change pending native qualification");
	}
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	const bool closesPopup = testControl.action == Action::Close;
	if(closesPopup) ImGui::CloseCurrentPopup();
	// The identifier is scoped to the opener. BeginPopup succeeded, so use
	// that fact instead of querying the opener's name inside the popup stack.
	observe(state, true, !closesPopup, firstPublication, std::move(observedFields));
#endif
	ImGui::EndPopup();
}
