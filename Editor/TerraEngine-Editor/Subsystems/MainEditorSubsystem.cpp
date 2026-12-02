// MainEditorSubsystem.cpp — Core editor workspace implementation
//
// Implements the primary editor workspace logic, including the main menu bar, toolbars, and global hotkey handling. It manages the lifecycle of all native editor windows and provides the necessary hooks for scene state capture and restoration during play mode.

#include "MainEditorSubsystem.h"
#include "EditorClosePolicy.h"
#include "../Terrain/TerrainCopySourceMetadata.h"
#include "Editor/Export/EditorExportOperationController.h"
#include "Editor/TerraEngine-Editor/Automation/EditorMcpBridge.h"
#include "EditorRuntimeLayout.h"
#include "PhysicsEditorAuthoringState.h"
#include "Editor/AssetCompilers/ModelPackageImporter.h"
#include "ProjectManager.h"
#include "AssetDatabase.h"
#include "../Project/ProjectPhysicsSettingsIO.h"
#include "EditorSystem.h"
#include "../Core/CheckedImGuiVulkanBridge.h"
#include "ScriptCompilationSubsystem.h"
#include "UndoRedoSystem.h"
#include "../Profiling/EditorProfilerService.h"
#include "Engine/Profiling/ProfilerScope.h"
#include "Engine/Core/Logger/Logger.h"
#include "Engine/Core/MainEngine.h"
#include "Engine/Core/Object/ObjectManager.h"
#include "Engine/Core/Scheduling/EcsQueryTaskGraph.h"
#include "Engine/Components/CameraComponent.h"
#include "Engine/Components/MeshRenderComponent.h"
#include "Engine/Components/PrefabLinkComponent.h"
#include "Engine/Components/Transform.h"
#include "Engine/Components/TerrainComponent.h"
#include "Engine/Animation/AnimationSystem.h"
#include "Engine/Audio/AudioSystem.h"
#include "Engine/Locomotion/LocomotionSystem.h"
#if defined(TERRAENGINE_APPLICATION_VALIDATION)
#include "LocomotionValidationHarness.h"
#endif
#include "Engine/Renderer/RenderSystem.h"
#include "Engine/Renderer/GraphicsSettings/PostProcessDiagnostics.h"
#include "Engine/Renderer/Terrain/TerrainRenderProxyRegistry.h"
#include "Engine/Renderer/RHI/Vulkan/VulkanContext.h"
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
#include "Tests/Support/Water/WaterNativeTrace.h"
#endif
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
#include "Tests/Support/PostProcessing/GameViewGraphicsReplayAdmission.h"
#endif
#include "Engine/Scene/SceneManager.h"
#include "Engine/Scene/SceneGraphRuntime.h"
#include "Engine/Scene/Serializer.h"
#include "Engine/Resource/ResourceManager.h"
#include "Engine/Resource/ShaderCollectionAsset.h"
#include "Engine/UI/UISystem.h"
#include "Engine/Scripting/ScriptGlue.h"
#include "Engine/Scripting/ScriptingSystem.h"
#include "Engine/Components/Physics/CharacterControllerComponent.h"
#include "Engine/Components/Physics/ColliderSetComponent.h"
#include "Engine/Components/Physics/ConstraintSetComponent.h"
#include "Engine/Components/Physics/RigidBodyComponent.h"
#include "Engine/Physics/Assets/CookedColliderAsset.h"
#include "Engine/Physics/PhysicsSystem.h"
#include "Engine/Navigation/Agents/NavigationAgentSystem.h"
#include "Engine/Navigation/NavigationSystem.h"
#if defined(TERRAENGINE_APPLICATION_VALIDATION)
#include "NavigationApplicationValidation.h"
#endif
#include "Engine/Runtime/ExportStartupCoordinator.h"
#include "Engine/Scene/SceneMutationQueue.h"
#include "Engine/Utilities/PlatformUtils.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <backends/imgui_impl_vulkan.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <set>
#include <unordered_map>
#include <utility>
#include <nlohmann/json.hpp>

// Include Window Headers
#include "../Windows/HierarchyWindow.h"
#include "../Windows/InspectorWindow.h"
#include "../Windows/TerrainWindow.h"
#include "../Terrain/TerrainIndependentCopyService.h"
#include <charconv>
#include "../Windows/ProjectBrowserWindow.h"
#include "../Windows/GameViewWindow.h"
#include "../Windows/SceneViewWindow.h"
#include "../Windows/NavigationWindow.h"
#include "../Windows/BuildProfilesWindow.h"
#include "../Windows/ProfilerWindow.h"
#include "../Windows/PhysicsDiagnosticsWindow.h"
#include "../Windows/AudioMixerWindow.h"
#include "../Windows/AudioDiagnosticsWindow.h"
#include "../Windows/SchedulerDiagnosticsWindow.h"
#include "../Windows/ResourceResidencyWindow.h"
#include "../Windows/UIBuilderWindow.h"
#include "../Windows/ProjectSettingsWindow.h"
#include "../Windows/PreferencesWindow.h"
#include "../Windows/SkeletonEditorWindow.h"
#include "../Windows/AnimationClipEditorWindow.h"
#include "../Windows/AnimationControllerWindow.h"
#include "../Windows/RetargetEditorWindow.h"
#include "../Windows/MotionDatabaseWindow.h"
#include "../Windows/RagdollEditorWindow.h"
#include "../Windows/AnimationDiagnosticsWindow.h"

namespace
{
	// Use the same bounded saved-pointer reader exercised by native copy tests.
	using TerraEngine::Editor::Terrain::ReadTerrainCopyMetadata;
	using TerraEngine::Editor::Terrain::ReadTerrainCopyRootHash;
	// MainDraw contains viewport registration plus every native editor window.
	// Publish fixed, bounded sub-stages only while a profiler capture is active so
	// developers can identify one scaling window without enabling editor scopes in
	// the game-facing CPU tree. Literal names also avoid hot-path allocations.
	class EditorMainDrawStageBatch final
	{
	public:
		EditorMainDrawStageBatch()
			: active(TerraEngine::Profiling::Profiler::Instance().IsCapturing())
		{
		}

		template<typename Callback>
		void Measure(const char* stageName, Callback&& callback)
		{
			if (!active)
			{
				std::invoke(std::forward<Callback>(callback));
				return;
			}
			const auto start = Clock::now();
			std::invoke(std::forward<Callback>(callback));
			if (stageCount >= stages.size())
			{
				return;
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
				Clock::now() - start).count();
			stages[stageCount++] = {
				stageName,
				static_cast<std::uint64_t>(std::max<std::int64_t>(0, elapsed)),
				1u};
		}

		~EditorMainDrawStageBatch()
		{
			if (!active || stageCount == 0u)
			{
				return;
			}
			TerraEngine::Profiling::Profiler::Instance().RecordEditorStages(
				std::span<const TerraEngine::Profiling::ProfilerEditorStageTiming>(
					stages.data(), stageCount));
		}

	private:
		using Clock = std::chrono::steady_clock;
		std::array<TerraEngine::Profiling::ProfilerEditorStageTiming, 32u> stages{};
		std::size_t stageCount = 0u;
		bool active = false;
	};

	const char* EditorWindowDrawStageName(const std::string_view title)
	{
		if (title == "Scene Hierarchy") return "Editor.Window.SceneHierarchy";
		if (title == "Inspector") return "Editor.Window.Inspector";
		if (title == "Project Browser") return "Editor.Window.ProjectBrowser";
		if (title == "Game View") return "Editor.Window.GameView";
		if (title == "Scene View") return "Editor.Window.SceneView";
		if (title == "Profiler") return "Editor.Window.Profiler";
		if (title == "Animation Diagnostics") return "Editor.Window.AnimationDiagnostics";
		if (title == "Resource Residency") return "Editor.Window.ResourceResidency";
		return "Editor.Window.Other";
	}

	bool IsEnvironmentFlagEnabled(const char* name)
	{
		const char* value = std::getenv(name);
		return value != nullptr && std::string_view(value) == "1";
	}

	// The graph transaction is shared by Asset Browser drag/drop and MCP-backed
	// prefab instantiation. Preparation completes before the first live object is
	// published, and every newly assigned UUID is retained for rollback.
	struct ProtectedPrefabInstantiationResult
	{
		bool ok = false;
		std::string errorCategory;
		std::string message;
		std::vector<entt::entity> roots;
		std::size_t objectCount = 0U;
	};

	ProtectedPrefabInstantiationResult InstantiateRegisteredPrefabGraph(
		const std::filesystem::path& prefabPath,
		const TerraEngine::UUID& prefabGuid,
		nlohmann::json prefabJson,
		std::string_view requestedName,
		std::optional<entt::entity> parent,
		std::size_t rootsPerInstance = 0U);

	constexpr std::uint32_t kMaximumBulkPrefabInstances = 4096u;

	std::uint32_t ResolveBulkGridColumns(const PrefabAuthoringService::BulkInstantiationRequest& request)
	{
		if (request.columns != 0u)
		{
			return request.columns;
		}
		return static_cast<std::uint32_t>(std::ceil(std::sqrt(static_cast<double>(request.count))));
	}

	glm::vec3 ResolveBulkGridPosition(
		const PrefabAuthoringService::BulkInstantiationRequest& request,
		std::uint32_t instanceIndex)
	{
		const std::uint32_t columns = ResolveBulkGridColumns(request);
		const std::uint32_t row = instanceIndex / columns;
		const std::uint32_t column = instanceIndex % columns;
		const float halfWidth = static_cast<float>(columns - 1u) * 0.5f;
		return request.origin + glm::vec3(
			(static_cast<float>(column) - halfWidth) * request.spacing,
			0.0f,
			(static_cast<float>(row) - halfWidth) * request.spacing);
	}

	std::string ResolveBulkInstanceName(
		std::string_view namePrefix,
		std::string_view sourceName,
		std::uint32_t instanceIndex,
		std::uint32_t instanceCount)
	{
		const std::string baseName = namePrefix.empty() ? std::string(sourceName) : std::string(namePrefix);
		if (instanceCount == 1u)
		{
			return baseName;
		}
		return baseName + " " + std::to_string(instanceIndex + 1u);
	}

	bool ApplyBulkRootPosition(nlohmann::json& rootObject, const glm::vec3& position)
	{
		if (!rootObject.is_object())
		{
			return false;
		}
		nlohmann::json& components = rootObject["components"];
		if (components.is_null())
		{
			components = nlohmann::json::object();
		}
		if (!components.is_object())
		{
			return false;
		}
		nlohmann::json& transform = components["Transform"];
		if (transform.is_null())
		{
			transform = nlohmann::json::object();
		}
		if (!transform.is_object())
		{
			return false;
		}
		// Grid placement edits the strict canonical payload before the protected
		// graph publication. Preserve authored rotation/scale while keeping the
		// root's world and parent-relative translations consistent.
		nlohmann::json& worldPose = transform["WorldPose"];
		if (worldPose.is_null())
		{
			worldPose = {{"rotation", {1.0f, 0.0f, 0.0f, 0.0f}}, {"scale", {1.0f, 1.0f, 1.0f}}};
		}
		nlohmann::json& parentRelativePose = transform["ParentRelativePose"];
		if (parentRelativePose.is_null())
		{
			parentRelativePose = {{"rotation", {1.0f, 0.0f, 0.0f, 0.0f}},
				{"scale", {1.0f, 1.0f, 1.0f}}, {"transformSpaceId", 0u}};
		}
		if (!worldPose.is_object() || !parentRelativePose.is_object())
		{
			return false;
		}
		TerraEngine::Scene::WorldPosition canonicalPosition;
		canonicalPosition.offsetMetres = glm::dvec3(position);
		worldPose["position"] = Serializer::SerializeWorldPosition(canonicalPosition);
		parentRelativePose["translationMetres"] = {position.x, position.y, position.z};
		return true;
	}

	std::size_t ApplyBulkAnimationMode(
		nlohmann::json& object,
		TerraEngine::Animation::AnimationExecutionPolicy requestedMode)
	{
		if (!object.is_object())
		{
			return 0u;
		}

		std::size_t modifiedComponents = 0u;
		if (auto components = object.find("components");
			components != object.end() && components->is_object())
		{
			if (auto animator = components->find("AnimatorComponent");
				animator != components->end() && animator->is_object())
			{
				// Mutate only the cloned serialized graph. ObjectManager cannot
				// observe it until the complete batch commits at the protected
				// prefab publication boundary below.
				(*animator)["requestedMode"] =
					static_cast<std::uint8_t>(requestedMode);
				++modifiedComponents;
			}
		}
		if (auto children = object.find("children");
			children != object.end() && children->is_array())
		{
			for (nlohmann::json& child : *children)
			{
				modifiedComponents += ApplyBulkAnimationMode(child, requestedMode);
			}
		}
		return modifiedComponents;
	}

	std::size_t ApplyBulkAnimationDefaults(
		nlohmann::json& object,
		const std::optional<TerraEngine::UUID>& clipAssetId,
		const std::optional<std::uint32_t>& startFrame)
	{
		if (!object.is_object())
		{
			return 0u;
		}

		std::size_t modifiedComponents = 0u;
		if (auto components = object.find("components");
			components != object.end() && components->is_object())
		{
			if (auto animator = components->find("AnimatorComponent");
				animator != components->end() && animator->is_object())
			{
				// Only the private serialized clone is changed. The clip and phase become
				// observable together when the complete prefab batch is published.
				if (clipAssetId.has_value())
				{
					(*animator)["defaultClipAssetId"] = TerraEngine::ToHexString(*clipAssetId);
				}
				if (startFrame.has_value())
				{
					(*animator)["defaultClipStartFrame"] = *startFrame;
				}
				++modifiedComponents;
			}
		}
		if (auto children = object.find("children");
			children != object.end() && children->is_array())
		{
			for (nlohmann::json& child : *children)
			{
				modifiedComponents += ApplyBulkAnimationDefaults(
					child, clipAssetId, startFrame);
			}
		}
		return modifiedComponents;
	}
}

std::string PrefabAuthoringService::ResolvePrefabId(std::string_view identity) const {
	const std::string value(identity);
	if (prefabsById.contains(value)) {
		return value;
	}
	const std::string normalized = std::filesystem::path(value).lexically_normal().generic_string();
	const auto found = prefabIdByPath.find(normalized);
	return found == prefabIdByPath.end() ? std::string{} : found->second;
}

PrefabAuthoringService::Result PrefabAuthoringService::Create(
	entt::entity sourceEntity,
	const std::filesystem::path& projectRelativePath,
	const std::filesystem::path& absolutePath) {
	if (sourceEntity == entt::null || absolutePath.extension() != ".teprefab"
		|| std::filesystem::exists(absolutePath)) {
		return {false, "validation", "Prefab source or destination is invalid."};
	}
	const Object object = ObjectManager::instance().makeObjectHandle(sourceEntity);
	const std::string sourceId = TerraEngine::ToHexString(ObjectManager::instance().getUUID(object));
	const std::string sourceName = ObjectManager::instance().getObjectName(object);
	const std::string prefabId = "prefab-" + std::to_string(nextPrefabId++);
	std::error_code directoryError;
	std::filesystem::create_directories(absolutePath.parent_path(), directoryError);
	if (directoryError) {
		return {false, "internal", "Could not create the prefab directory: " + directoryError.message()};
	}
	nlohmann::json document{
		{"format", std::string(TerraEngine::Scene::kTerraPrefabUnboundedFormat)},
		{"sourceId", sourceId},
		{"name", sourceName},
		{"objects", nlohmann::json::array({Serializer::SerializeObject(sourceEntity)})}
	};
	std::ofstream output(absolutePath, std::ios::binary | std::ios::trunc);
	output << document.dump(2);
	if (!output.good()) {
		return {false, "internal", "Could not publish the prefab asset."};
	}
	const std::string relative = projectRelativePath.lexically_normal().generic_string();
	// Session-created prefabs immediately use the same strict graph path as an
	// indexed asset. There is no lightweight or legacy representation to retain.
	prefabsById[prefabId] = {prefabId, relative, sourceId, sourceName, 1u,
		std::filesystem::absolute(absolutePath).lexically_normal(), TerraEngine::EMPTY_UUID,
		std::move(document), true};
	prefabIdByPath[relative] = prefabId;
	return {true, {}, "Created prefab.", {{"prefabId", prefabId}, {"sourceObjectId", sourceId}, {"path", relative}}};
}

PrefabAuthoringService::Result PrefabAuthoringService::RegisterExistingAsset(
	const std::filesystem::path& projectRelativePath,
	const std::filesystem::path& absolutePath,
	const TerraEngine::UUID& assetGuid,
	std::uint64_t publishedGeneration) {
	const std::filesystem::path relativePath = projectRelativePath.lexically_normal();
	const auto firstSegment = relativePath.begin();
	if (assetGuid == TerraEngine::EMPTY_UUID
		|| relativePath.empty()
		|| relativePath.is_absolute()
		|| relativePath.extension() != ".teprefab"
		|| firstSegment == relativePath.end()
		|| firstSegment->generic_string() != "Assets"
		|| std::find(relativePath.begin(), relativePath.end(), std::filesystem::path("..")) != relativePath.end()
		|| !absolutePath.is_absolute()
		|| absolutePath.extension() != ".teprefab") {
		return {false, "validation", "Registered prefab identity or path is invalid."};
	}

	std::ifstream input(absolutePath, std::ios::binary);
	if (!input) {
		return {false, "missing_target", "Registered prefab file was not found."};
	}

	nlohmann::json document;
	try {
		input >> document;
	} catch (const nlohmann::json::exception&) {
		return {false, "validation", "Registered prefab document is malformed."};
	}
	std::string formatError;
	if (!Serializer::ValidateUnboundedPrefabDocument(document, &formatError)) {
		return {false, "validation", formatError};
	}
	if (document["objects"].empty()) {
		return {false, "validation", "Registered prefab object graph must contain at least one root."};
	}

	// Prefer the authored document name, then its first root, and finally the
	// filename. The strict prefab contract always carries a complete object graph.
	std::string sourceName;
	std::string sourceObjectId;
	if (const auto name = document.find("name"); name != document.end()) {
		if (!name->is_string()) {
			return {false, "validation", "Registered prefab name must be a string."};
		}
		sourceName = name->get<std::string>();
	}
	if (document.contains("objects") && document["objects"].is_array() && !document["objects"].empty()
		&& document["objects"].front().is_object()) {
		const nlohmann::json& firstRoot = document["objects"].front();
		if (sourceName.empty()) {
			if (const auto name = firstRoot.find("name"); name != firstRoot.end()) {
				if (!name->is_string()) {
					return {false, "validation", "Registered prefab root name must be a string."};
				}
				sourceName = name->get<std::string>();
			}
		}
		if (sourceObjectId.empty()) {
			if (const auto sourceId = firstRoot.find("uuid"); sourceId != firstRoot.end()) {
				if (!sourceId->is_string()) {
					return {false, "validation", "Registered prefab root UUID must be a string."};
				}
				sourceObjectId = sourceId->get<std::string>();
			}
		}
	}
	if (sourceName.empty()) {
		sourceName = absolutePath.stem().string();
	}

	const std::string prefabId = TerraEngine::ToHexString(assetGuid);
	const std::string relative = relativePath.generic_string();
	const std::uint64_t generation = std::max<std::uint64_t>(1u, publishedGeneration);
	if (const auto existing = prefabsById.find(prefabId); existing != prefabsById.end()) {
		// A reimport may retain the GUID while moving or republishing the asset.
		// Remove the former alias before publishing the current indexed path.
		prefabIdByPath.erase(existing->second.relativePath);
	}
	prefabsById[prefabId] = {
		prefabId,
		relative,
		sourceObjectId,
		sourceName,
		generation,
		std::filesystem::absolute(absolutePath).lexically_normal(),
		assetGuid,
		std::move(document),
		true
	};
	prefabIdByPath[relative] = prefabId;
	return {true, {}, "Registered existing prefab asset.", {
		{"prefabId", prefabId},
		{"sourceObjectId", sourceObjectId},
		{"path", relative},
		{"prefabGeneration", generation}
	}};
}

PrefabAuthoringService::Result PrefabAuthoringService::Instantiate(
	std::string_view prefabIdentity,
	std::string_view requestedName,
	std::optional<entt::entity> parent) {
	const std::string prefabId = ResolvePrefabId(prefabIdentity);
	if (prefabId.empty()) {
		return {false, "missing_target", "Prefab was not found."};
	}
	if (!activeContextPrefabId.empty() && activeContextPrefabId == prefabId) {
		return {false, "conflict", "A prefab cannot contain itself.", {{"rolledBack", true}}};
	}
	const PrefabState& prefab = prefabsById.at(prefabId);
	if (prefab.hasSerializedGraph) {
		const ProtectedPrefabInstantiationResult graph = InstantiateRegisteredPrefabGraph(
			prefab.absolutePath, prefab.assetGuid, prefab.serializedDocument, requestedName, parent);
		if (!graph.ok || graph.roots.empty()) {
			return {
				false,
				graph.errorCategory.empty() ? "internal" : graph.errorCategory,
				graph.message.empty() ? "Could not instantiate the registered prefab graph." : graph.message,
				{{"rolledBack", true}}
			};
		}

		const Object instance = ObjectManager::instance().makeObjectHandle(graph.roots.front());
		const std::string instanceId = TerraEngine::ToHexString(ObjectManager::instance().getUUID(instance));
		instances[instanceId] = {prefabId, prefab.sourceName};
		return {true, {}, "Instantiated prefab graph.", {
			{"prefabId", prefabId},
			{"instanceId", instanceId},
			{"path", prefab.relativePath},
			{"prefabGeneration", prefab.generation},
			{"rootCount", graph.roots.size()},
			{"objectCount", graph.objectCount}
		}};
	}

	// Fail closed if internal state ever lacks the strict graph. There is no
	// compatibility representation because it cannot preserve canonical poses.
	return {false, "validation", "Prefab does not contain a TerraPrefabUnboundedV1 object graph.", {
		{"rolledBack", true}
	}};
}

PrefabAuthoringService::Result PrefabAuthoringService::InstantiateMany(
	std::string_view prefabIdentity,
	const BulkInstantiationRequest& request)
{
	if (request.count == 0u || request.count > kMaximumBulkPrefabInstances
		|| !std::isfinite(request.spacing) || request.spacing < 0.0f
		|| !std::isfinite(request.origin.x) || !std::isfinite(request.origin.y)
		|| !std::isfinite(request.origin.z)
		|| request.columns > request.count
		|| request.defaultClipAssetIds.size() > kMaximumBulkPrefabInstances
		|| (request.count > 1u && request.defaultClipStartFrameStep
			> std::numeric_limits<std::uint32_t>::max() / (request.count - 1u)))
	{
		return {
			false,
			"validation",
			"Bulk prefab count, spacing, columns, or origin is outside the supported range.",
			{{"rolledBack", true}, {"maximumCount", kMaximumBulkPrefabInstances}}
		};
	}

	const std::string prefabId = ResolvePrefabId(prefabIdentity);
	if (prefabId.empty())
	{
		return {false, "missing_target", "Prefab was not found.", {{"rolledBack", true}}};
	}
	if (!activeContextPrefabId.empty() && activeContextPrefabId == prefabId)
	{
		return {false, "conflict", "A prefab cannot contain itself.", {{"rolledBack", true}}};
	}

	const PrefabState& prefab = prefabsById.at(prefabId);
	if (request.parent.has_value()
		&& !ObjectManager::instance().getObject(*request.parent).has_value())
	{
		return {
			false,
			"validation",
			"Prefab batch parent no longer exists in the hierarchy.",
			{{"rolledBack", true}}
		};
	}
	const std::uint32_t columns = ResolveBulkGridColumns(request);
	nlohmann::json instanceRows = nlohmann::json::array();
	nlohmann::json instanceIds = nlohmann::json::array();

	if (prefab.hasSerializedGraph)
	{
		if (!prefab.serializedDocument.contains("objects")
			|| !prefab.serializedDocument["objects"].is_array()
			|| prefab.serializedDocument["objects"].empty())
		{
			return {false, "validation", "Registered prefab has no root objects.", {{"rolledBack", true}}};
		}

		const std::size_t rootsPerInstance = prefab.serializedDocument["objects"].size();
		nlohmann::json combinedDocument = prefab.serializedDocument;
		combinedDocument["objects"] = nlohmann::json::array();
		std::size_t animationModeOverrideCount = 0u;
		std::size_t animationDefaultsOverrideCount = 0u;
		for (std::uint32_t instanceIndex = 0u; instanceIndex < request.count; ++instanceIndex)
		{
			const std::string name = ResolveBulkInstanceName(
				request.namePrefix, prefab.sourceName, instanceIndex, request.count);
			const glm::vec3 position = ResolveBulkGridPosition(request, instanceIndex);
			const std::optional<TerraEngine::UUID> clipAssetId =
				request.defaultClipAssetIds.empty()
					? std::nullopt
					: std::optional<TerraEngine::UUID>(request.defaultClipAssetIds[
						instanceIndex % request.defaultClipAssetIds.size()]);
			const std::optional<std::uint32_t> startFrame =
				request.defaultClipStartFrameStep == 0u
					? std::nullopt
					: std::optional<std::uint32_t>(
						instanceIndex * request.defaultClipStartFrameStep);
			for (std::size_t rootIndex = 0u; rootIndex < rootsPerInstance; ++rootIndex)
			{
				nlohmann::json rootObject = prefab.serializedDocument["objects"][rootIndex];
				if (rootIndex == 0u)
				{
					rootObject["name"] = name;
					if (!ApplyBulkRootPosition(rootObject, position))
					{
						return {
							false,
							"validation",
							"Prefab root components cannot accept deterministic grid placement.",
							{{"rolledBack", true}}
						};
					}
				}
				if (request.requestedAnimationMode.has_value())
				{
					animationModeOverrideCount += ApplyBulkAnimationMode(
						rootObject, *request.requestedAnimationMode);
				}
				if (clipAssetId.has_value() || startFrame.has_value())
				{
					animationDefaultsOverrideCount += ApplyBulkAnimationDefaults(
						rootObject, clipAssetId, startFrame);
				}
				combinedDocument["objects"].push_back(std::move(rootObject));
			}
		}

		const ProtectedPrefabInstantiationResult graph = InstantiateRegisteredPrefabGraph(
			prefab.absolutePath,
			prefab.assetGuid,
			std::move(combinedDocument),
			{},
			request.parent,
			rootsPerInstance);
		if (!graph.ok || graph.roots.size() != rootsPerInstance * request.count)
		{
			return {
				false,
				graph.errorCategory.empty() ? "internal" : graph.errorCategory,
				graph.message.empty() ? "Could not publish the complete prefab batch." : graph.message,
				{{"rolledBack", true}}
			};
		}

		// Service identity state is published only after ObjectManager accepted
		// the complete graph. Every response row names the canonical root plus
		// any secondary roots created for that prefab instance.
		for (std::uint32_t instanceIndex = 0u; instanceIndex < request.count; ++instanceIndex)
		{
			const std::size_t firstRoot = static_cast<std::size_t>(instanceIndex) * rootsPerInstance;
			const Object canonicalRoot = ObjectManager::instance().makeObjectHandle(graph.roots[firstRoot]);
			const std::string instanceId = TerraEngine::ToHexString(
				ObjectManager::instance().getUUID(canonicalRoot));
			const std::string name = ResolveBulkInstanceName(
				request.namePrefix, prefab.sourceName, instanceIndex, request.count);
			const glm::vec3 position = ResolveBulkGridPosition(request, instanceIndex);
			nlohmann::json rootIds = nlohmann::json::array();
			for (std::size_t rootOffset = 0u; rootOffset < rootsPerInstance; ++rootOffset)
			{
				const Object root = ObjectManager::instance().makeObjectHandle(graph.roots[firstRoot + rootOffset]);
				rootIds.push_back(TerraEngine::ToHexString(ObjectManager::instance().getUUID(root)));
			}
			instances[instanceId] = {prefabId, prefab.sourceName};
			instanceIds.push_back(instanceId);
			instanceRows.push_back({
				{"index", instanceIndex},
				{"name", name},
				{"instanceId", instanceId},
				{"rootIds", std::move(rootIds)},
				{"position", {position.x, position.y, position.z}}
			});
		}

		return {true, {}, "Instantiated prefab batch.", {
			{"prefabId", prefabId},
			{"path", prefab.relativePath},
			{"prefabGeneration", prefab.generation},
			{"instanceCount", request.count},
			{"rootCount", graph.roots.size()},
			{"objectCount", graph.objectCount},
			{"instanceIds", std::move(instanceIds)},
			{"instances", std::move(instanceRows)},
			{"grid", {{"columns", columns}, {"spacing", request.spacing},
				{"origin", {request.origin.x, request.origin.y, request.origin.z}}}},
			{"requestedAnimationMode", request.requestedAnimationMode.has_value()
				? nlohmann::json(static_cast<std::uint8_t>(*request.requestedAnimationMode))
				: nlohmann::json(nullptr)},
			{"animationModeOverrideCount", animationModeOverrideCount},
			{"animationDefaultsOverrideCount", animationDefaultsOverrideCount},
			{"defaultClipVariantCount", request.defaultClipAssetIds.size()},
			{"defaultClipStartFrameStep", request.defaultClipStartFrameStep},
			{"visibilityBoundary", "prefab_bulk_publication"},
			{"rolledBack", false}
		}};
	}

	// A batch must never synthesize an object-only stand-in. Rejecting here keeps
	// publication atomic and guarantees every instance came from the strict graph.
	return {false, "validation", "Prefab does not contain a TerraPrefabUnboundedV1 object graph.", {
		{"rolledBack", true}
	}};
}

PrefabAuthoringService::Result PrefabAuthoringService::InspectOverrides(std::string_view instanceIdentity) const {
	const std::string instanceId(instanceIdentity);
	const auto state = instances.find(instanceId);
	const auto uuid = TerraEngine::ParseUUID(instanceId);
	const auto instance = uuid ? ObjectManager::instance().getObject(*uuid) : std::nullopt;
	if (state == instances.end() || !instance) {
		return {false, "missing_target", "Prefab instance was not found."};
	}
	const PrefabState& prefab = prefabsById.at(state->second.prefabId);
	const std::string currentName = ObjectManager::instance().getObjectName(*instance);
	nlohmann::json overrides = nlohmann::json::array();
	if (currentName != prefab.sourceName) {
		overrides.push_back({{"property", "name"}, {"value", currentName}, {"sourceValue", prefab.sourceName}});
	}
	return {true, {}, "Inspected prefab overrides.", {{"overrides", overrides}, {"prefabGeneration", prefab.generation}}};
}

PrefabAuthoringService::Result PrefabAuthoringService::ApplyOverrides(
	std::string_view instanceIdentity,
	std::optional<std::uint64_t> expectedGeneration) {
	const std::string instanceId(instanceIdentity);
	const auto state = instances.find(instanceId);
	const auto uuid = TerraEngine::ParseUUID(instanceId);
	const auto instance = uuid ? ObjectManager::instance().getObject(*uuid) : std::nullopt;
	if (state == instances.end() || !instance) {
		return {false, "missing_target", "Prefab instance was not found."};
	}
	PrefabState& prefab = prefabsById.at(state->second.prefabId);
	if (expectedGeneration && *expectedGeneration != prefab.generation) {
		return {false, "stale_target", "Prefab source generation changed."};
	}
	prefab.sourceName = ObjectManager::instance().getObjectName(*instance);
	++prefab.generation;
	return {true, {}, "Applied prefab overrides.", {
		{"historyId", "history-prefab-" + std::to_string(prefab.generation)},
		{"prefabGeneration", prefab.generation}}};
}

PrefabAuthoringService::Result PrefabAuthoringService::RevertOverrides(std::string_view instanceIdentity) {
	const std::string instanceId(instanceIdentity);
	const auto state = instances.find(instanceId);
	const auto uuid = TerraEngine::ParseUUID(instanceId);
	const auto instance = uuid ? ObjectManager::instance().getObject(*uuid) : std::nullopt;
	if (state == instances.end() || !instance) {
		return {false, "missing_target", "Prefab instance was not found."};
	}
	ObjectManager::instance().setObjectName(*instance, prefabsById.at(state->second.prefabId).sourceName);
	return {true, {}, "Reverted prefab overrides.", {{"remainingOverrideCount", 0u}}};
}

PrefabAuthoringService::Result PrefabAuthoringService::OpenEditContext(std::string_view prefabIdentity) {
	const std::string prefabId = ResolvePrefabId(prefabIdentity);
	if (prefabId.empty()) {
		return {false, "missing_target", "Prefab was not found."};
	}
	if (!activeContextId.empty()) {
		return {false, "conflict", "Another prefab editing context is already active."};
	}
	activeContextId = "prefab-context-" + std::to_string(nextPrefabId++);
	activeContextPrefabId = prefabId;
	return {true, {}, "Opened prefab editing context.", {{"contextId", activeContextId}, {"prefabId", prefabId}}};
}

PrefabAuthoringService::Result PrefabAuthoringService::CloseEditContext(std::string_view contextIdentity) {
	if (contextIdentity != activeContextId) {
		return {false, "stale_target", "Prefab editing context identity is stale."};
	}
	activeContextId.clear();
	activeContextPrefabId.clear();
	return {true, {}, "Closed prefab editing context."};
}

namespace
{
	MainEditorSubsystem* g_ActiveMainEditorSubsystem = nullptr;

	struct WindowMenuNode
	{
		std::string label;
		std::shared_ptr<EditorWindow> window;
		std::vector<WindowMenuNode> children;
	};

	std::vector<std::string> SplitWindowMenuPath(std::string_view path)
	{
		std::vector<std::string> segments;
		std::size_t segmentStart = 0;
		while (segmentStart < path.size())
		{
			const std::size_t separator = path.find('/', segmentStart);
			const std::size_t segmentEnd = separator == std::string_view::npos ? path.size() : separator;
			if (segmentEnd > segmentStart)
			{
				segments.emplace_back(path.substr(segmentStart, segmentEnd - segmentStart));
			}
			if (separator == std::string_view::npos)
			{
				break;
			}
			segmentStart = separator + 1;
		}
		return segments;
	}

	void AddWindowMenuPath(std::vector<WindowMenuNode>& roots, const std::shared_ptr<EditorWindow>& window)
	{
		if (!window || window->GetWindowMenuCategoryPath().empty())
		{
			// Menu participation is opt-in. Merely registering a drawable window
			// never makes it part of the global Windows menu.
			return;
		}

		const std::vector<std::string> segments = SplitWindowMenuPath(window->GetWindowMenuCategoryPath());
		std::vector<WindowMenuNode>* siblings = &roots;
		WindowMenuNode* currentNode = nullptr;
		for (const std::string& segment : segments)
		{
			auto existing = std::find_if(siblings->begin(), siblings->end(), [&segment](const WindowMenuNode& node) {
				return node.label == segment;
			});
			if (existing == siblings->end())
			{
				siblings->push_back(WindowMenuNode{segment});
				currentNode = &siblings->back();
			}
			else
			{
				currentNode = &*existing;
			}
			siblings = &currentNode->children;
		}

		if (currentNode != nullptr)
		{
			// The category path never repeats the window label. Its registered title
			// becomes the leaf entry beneath the declared category hierarchy.
			currentNode->children.push_back(WindowMenuNode{window->GetTitle(), window});
		}
	}

	void DrawWindowMenuNodes(const std::vector<WindowMenuNode>& nodes)
	{
		for (const WindowMenuNode& node : nodes)
		{
			if (!node.children.empty())
			{
				if (ImGui::BeginMenu(node.label.c_str()))
				{
					DrawWindowMenuNodes(node.children);
					ImGui::EndMenu();
				}
				continue;
			}

			// Window visibility is already obvious from the dockspace itself, so the
			// menu entry remains a plain open/focus command without a checkmark.
			if (node.window && ImGui::MenuItem(node.label.c_str()))
			{
				// Preserve the previous native menu behavior: selecting an entry opens
				// or focuses its window rather than using the menu as a close action.
				node.window->SetVisible(true);
			}
		}
	}

	std::vector<WindowMenuNode> BuildWindowMenuTree(const std::vector<std::shared_ptr<EditorWindow>>& windows)
	{
		std::vector<WindowMenuNode> roots;
		for (const std::shared_ptr<EditorWindow>& window : windows)
		{
			AddWindowMenuPath(roots, window);
		}
		return roots;
	}

	// ResolveEditorRuntimeRoot returns the complete runtime selected at startup.
	// Raw CMake executables live above Build/Editor, so executable-directory-only
	// resolution would point shaders back at the incomplete raw output folder.
	std::filesystem::path ResolveEditorRuntimeRoot()
	{
		const std::filesystem::path executableDirectory = TerraEngine::PlatformUtils::GetExecutableDirectory();
		const TerraEngine::Editor::EditorRuntimeLayout layout =
			TerraEngine::Editor::ResolveEditorRuntimeLayout(
				executableDirectory, std::filesystem::current_path());
		if(layout.complete)
		{
			return layout.runtimeDirectory;
		}

		TERRAENGINE_LOG(LogLevel::Warning, layout.diagnostic
			<< " Falling back to the current working directory for engine root.");
		return std::filesystem::current_path();
	}


	void StopPlayModeFromApplicationQuit()
	{
		if (g_ActiveMainEditorSubsystem != nullptr)
		{
			g_ActiveMainEditorSubsystem->StopPlayMode();
		}
	}

	enum class PlayModeToolbarIcon
	{
		Play,
		Stop,
		Pause,
		Next
	};

	void DrawPlayModeToolbarIconShape(ImDrawList* drawList, PlayModeToolbarIcon icon, const ImVec2& min, const ImVec2& max, ImU32 iconColor)
	{
		const float width = max.x - min.x;
		const float height = max.y - min.y;
		const float unit = std::min(width, height);
		const ImVec2 center(min.x + width * 0.5f, min.y + height * 0.5f);
		const float radius = unit * 0.28f;
		const float thickness = std::max(1.2f, unit * 0.08f);

		switch (icon)
		{
		case PlayModeToolbarIcon::Play:
			drawList->AddTriangleFilled(
				ImVec2(center.x - radius * 0.55f, center.y - radius),
				ImVec2(center.x - radius * 0.55f, center.y + radius),
				ImVec2(center.x + radius * 0.9f, center.y),
				iconColor);
			break;
		case PlayModeToolbarIcon::Stop:
			drawList->AddRectFilled(
				ImVec2(center.x - radius * 0.72f, center.y - radius * 0.72f),
				ImVec2(center.x + radius * 0.72f, center.y + radius * 0.72f),
				iconColor,
				2.0f);
			break;
		case PlayModeToolbarIcon::Pause:
			drawList->AddRectFilled(
				ImVec2(center.x - radius * 0.72f, center.y - radius),
				ImVec2(center.x - radius * 0.18f, center.y + radius),
				iconColor,
				1.5f);
			drawList->AddRectFilled(
				ImVec2(center.x + radius * 0.18f, center.y - radius),
				ImVec2(center.x + radius * 0.72f, center.y + radius),
				iconColor,
				1.5f);
			break;
		case PlayModeToolbarIcon::Next:
			drawList->AddTriangleFilled(
				ImVec2(center.x - radius * 0.9f, center.y - radius),
				ImVec2(center.x - radius * 0.9f, center.y + radius),
				ImVec2(center.x + radius * 0.28f, center.y),
				iconColor);
			drawList->AddLine(
				ImVec2(center.x + radius * 0.72f, center.y - radius),
				ImVec2(center.x + radius * 0.72f, center.y + radius),
				iconColor,
				thickness);
			break;
		}
	}

	void DrawPlayModeToolbarTooltip(const char* tooltip)
	{
		if (tooltip == nullptr)
		{
			return;
		}

		// The main toolbar deliberately removes most window padding so the
		// transport icons can sit tightly together. Tooltips are their own
		// windows, so restore a readable frame padding before drawing the text.
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 2.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::BeginTooltip();
		ImGui::TextUnformatted(tooltip);
		ImGui::EndTooltip();
		ImGui::PopStyleVar(3);
	}

	bool DrawPlayModeToolbarIconButton(const char* id, PlayModeToolbarIcon icon, bool active, const char* tooltip, float size)
	{
		ImGui::PushID(id);
		const bool pressed = ImGui::InvisibleButton("##play_mode_toolbar_icon", ImVec2(size, size));
		const bool hovered = ImGui::IsItemHovered();
		const bool held = ImGui::IsItemActive();
		const ImVec2 min = ImGui::GetItemRectMin();
		const ImVec2 max = ImGui::GetItemRectMax();

		const ImU32 background = active
			? IM_COL32(84, 128, 164, 210)
			: (held ? IM_COL32(76, 80, 84, 210) : (hovered ? IM_COL32(70, 74, 78, 190) : IM_COL32(0, 0, 0, 0)));
		const ImU32 border = active ? IM_COL32(138, 188, 226, 230) : (hovered ? IM_COL32(100, 106, 112, 190) : IM_COL32(0, 0, 0, 0));
		const ImU32 iconColor = active ? IM_COL32(245, 251, 255, 255) : IM_COL32(230, 234, 238, 255);

		// Keep the global Play Mode controls icon-only like a standard editor
		// transport bar; the tooltip below carries the readable command name.
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(min, max, background, 3.0f);
		if (active || hovered)
		{
			drawList->AddRect(min, max, border, 3.0f, active ? 1.4f : 1.0f, 0);
		}
		DrawPlayModeToolbarIconShape(drawList, icon, min, max, iconColor);

		if (hovered)
		{
			DrawPlayModeToolbarTooltip(tooltip);
		}
		ImGui::PopID();
		return pressed;
	}

	std::optional<AssetType> AssetTypeFromImporter(std::string_view importerName)
	{
		if (importerName == "MeshImporter" || TerraEngine::AssetPipeline::IsModelPackageImporterName(importerName))
		{
			return AssetType::Mesh;
		}
		if (importerName == "TextureImporter")
		{
			return AssetType::Texture;
		}
		if (importerName == "MaterialImporter")
		{
			return AssetType::Material;
		}
		if (importerName == "ShaderImporter")
		{
			return AssetType::ShaderCollection;
		}
		return std::nullopt;
	}

	std::optional<std::pair<TerraEngine::UUID, AssetType>> ResolveEditorAssetPath(const std::filesystem::path& assetPath)
	{
		const std::filesystem::path normalizedPath = std::filesystem::absolute(assetPath).lexically_normal();
		for (const auto& [sourcePath, metadata] : AssetDatabase::Instance().GetAssets())
		{
			if (std::filesystem::absolute(sourcePath).lexically_normal() != normalizedPath)
			{
				continue;
			}

			if (auto assetType = AssetTypeFromImporter(metadata.importerName))
			{
				return std::make_pair(metadata.guid, *assetType);
			}
			return std::nullopt;
		}
		return std::nullopt;
	}

	void PublishMeshRenderAssetNeeds(Object object, TerraEngine::Resource::StreamingNeedType needType, std::string_view reason)
	{
		MeshRenderComponent* meshRenderer = ObjectManager::instance().GetComponent<MeshRenderComponent>(object);
		if (meshRenderer == nullptr)
		{
			return;
		}

		ResourceManager& resources = ResourceManager::Instance();
		resources.MarkStreamingNeed(meshRenderer->meshId, AssetType::Mesh, needType, 0u, reason, 80);
		resources.MarkStreamingNeed(meshRenderer->materialId, AssetType::Material, needType, 0u, reason, 80);
	}

	void CollectPrefabAssetNeedsFromObjectJson(const nlohmann::json& objectJson, std::vector<std::pair<TerraEngine::UUID, AssetType>>& assets)
	{
		if (const auto componentsIt = objectJson.find("components"); componentsIt != objectJson.end() && componentsIt->is_object())
		{
			if (const auto meshRendererIt = componentsIt->find("MeshRenderComponent"); meshRendererIt != componentsIt->end() && meshRendererIt->is_object())
			{
				if (const auto meshIdIt = meshRendererIt->find("meshId"); meshIdIt != meshRendererIt->end() && meshIdIt->is_string())
				{
					if (const auto parsed = TerraEngine::ParseUUID(meshIdIt->get<std::string>()))
					{
						assets.emplace_back(*parsed, AssetType::Mesh);
					}
				}
				if (const auto materialIdIt = meshRendererIt->find("materialId"); materialIdIt != meshRendererIt->end() && materialIdIt->is_string())
				{
					if (const auto parsed = TerraEngine::ParseUUID(materialIdIt->get<std::string>()))
					{
						assets.emplace_back(*parsed, AssetType::Material);
					}
				}
			}
		}

		if (const auto childrenIt = objectJson.find("children"); childrenIt != objectJson.end() && childrenIt->is_array())
		{
			for (const nlohmann::json& childJson : *childrenIt)
			{
				CollectPrefabAssetNeedsFromObjectJson(childJson, assets);
			}
		}
	}

	void PublishPrefabAssetPreviewNeeds(const std::filesystem::path& prefabPath)
	{
		std::ifstream prefabInput(prefabPath, std::ios::binary);
		if (!prefabInput)
		{
			return;
		}

		nlohmann::json prefabJson;
		try
		{
			prefabInput >> prefabJson;
		}
		catch (const nlohmann::json::parse_error&)
		{
			return;
		}

		std::vector<std::pair<TerraEngine::UUID, AssetType>> assets;
		if (const auto objectsIt = prefabJson.find("objects"); objectsIt != prefabJson.end() && objectsIt->is_array())
		{
			for (const nlohmann::json& objectJson : *objectsIt)
			{
				CollectPrefabAssetNeedsFromObjectJson(objectJson, assets);
			}
		}

		ResourceManager& resources = ResourceManager::Instance();
		for (const auto& [assetId, assetType] : assets)
		{
			resources.MarkStreamingNeed(assetId, assetType, TerraEngine::Resource::StreamingNeedType::AssetPreview, 0u, "selected prefab asset preview", 70);
		}
	}

	std::optional<TerraEngine::UUID> ReadSerializedObjectUuid(const nlohmann::json& objectJson)
	{
		if (const auto uuidIt = objectJson.find("uuid"); uuidIt != objectJson.end() && uuidIt->is_string())
		{
			return TerraEngine::ParseUUID(uuidIt->get<std::string>());
		}
		return std::nullopt;
	}

	bool CollectPrefabInstanceUuidRemap(
		nlohmann::json& objectJson,
		std::unordered_map<TerraEngine::UUID, TerraEngine::UUID>& uuidRemap,
		std::vector<TerraEngine::UUID>& generatedObjectIds,
		std::string& reason)
	{
		const auto uuidIt = objectJson.find("uuid");
		if (uuidIt != objectJson.end())
		{
			if (!uuidIt->is_string())
			{
				reason = "prefab object UUID is not a string";
				return false;
			}
			const std::optional<TerraEngine::UUID> sourceUuid = TerraEngine::ParseUUID(uuidIt->get<std::string>());
			if (!sourceUuid)
			{
				reason = "prefab object UUID is malformed";
				return false;
			}

			TerraEngine::UUID instanceUuid = TerraEngine::GenerateUUID();
			while (ObjectManager::instance().getObject(instanceUuid).has_value()
				|| std::find(generatedObjectIds.begin(), generatedObjectIds.end(), instanceUuid) != generatedObjectIds.end())
			{
				instanceUuid = TerraEngine::GenerateUUID();
			}
			if (!uuidRemap.emplace(*sourceUuid, instanceUuid).second)
			{
				reason = "prefab graph contains duplicate object UUIDs";
				return false;
			}
			generatedObjectIds.push_back(instanceUuid);
			objectJson["uuid"] = TerraEngine::ToHexString(instanceUuid);
		}
		else
		{
			// Older prefab documents may omit UUIDs. Assign them during immutable
			// preparation so rollback can still identify every created object.
			TerraEngine::UUID instanceUuid = TerraEngine::GenerateUUID();
			while (ObjectManager::instance().getObject(instanceUuid).has_value()
				|| std::find(generatedObjectIds.begin(), generatedObjectIds.end(), instanceUuid) != generatedObjectIds.end())
			{
				instanceUuid = TerraEngine::GenerateUUID();
			}
			generatedObjectIds.push_back(instanceUuid);
			objectJson["uuid"] = TerraEngine::ToHexString(instanceUuid);
		}

		if (auto childrenIt = objectJson.find("children"); childrenIt != objectJson.end() && childrenIt->is_array())
		{
			for (nlohmann::json& childJson : *childrenIt)
			{
				if (!CollectPrefabInstanceUuidRemap(childJson, uuidRemap, generatedObjectIds, reason))
				{
					return false;
				}
			}
		}
		return true;
	}

	void RewritePrefabInstanceUuidReferences(nlohmann::json& value, const std::unordered_map<TerraEngine::UUID, TerraEngine::UUID>& uuidRemap)
	{
		if (value.is_string())
		{
			if (const std::optional<TerraEngine::UUID> parsedUuid = TerraEngine::ParseUUID(value.get<std::string>()))
			{
				if (const auto replacement = uuidRemap.find(*parsedUuid); replacement != uuidRemap.end())
				{
					// Object references inside the prefab should target the new
					// instance IDs, while asset GUIDs stay unchanged because they
					// are not present in this source-object remap.
					value = TerraEngine::ToHexString(replacement->second);
				}
			}
			return;
		}

		if (value.is_array())
		{
			for (nlohmann::json& childValue : value)
			{
				RewritePrefabInstanceUuidReferences(childValue, uuidRemap);
			}
			return;
		}

		if (value.is_object())
		{
			for (auto& [name, childValue] : value.items())
			{
				(void)name;
				RewritePrefabInstanceUuidReferences(childValue, uuidRemap);
			}
		}
	}

	std::filesystem::path ResolvePrefabAssetPath(const AssetMetadata& metadata)
	{
		std::filesystem::path prefabPath = metadata.sourcePath;
		if (!prefabPath.is_absolute())
		{
			prefabPath = AssetDatabase::Instance().GetAssetRoot() / prefabPath;
		}
		return std::filesystem::absolute(prefabPath).lexically_normal();
	}

	bool AttachPrefabLink(entt::entity entity, const TerraEngine::UUID& prefabSourceId, const std::optional<TerraEngine::UUID>& sourceObjectId, const std::filesystem::path& prefabPath)
	{
		std::optional<Object> object = ObjectManager::instance().getObject(entity);
		if (!object)
		{
			return false;
		}

		PrefabLinkComponent* existingLink = ObjectManager::instance().GetComponent<PrefabLinkComponent>(*object);
		PrefabLinkComponent* ensuredLink = existingLink != nullptr ? existingLink : ObjectManager::instance().AddComponent<PrefabLinkComponent>(*object);
		if (ensuredLink == nullptr)
		{
			TERRAENGINE_LOG(LogLevel::Warning, "Failed to attach prefab link metadata to dropped prefab instance.");
			return false;
		}

		PrefabLinkComponent& link = *ensuredLink;
		link.prefabSourceId = prefabSourceId;
		link.sourceObjectId = sourceObjectId.value_or(ObjectManager::instance().getUUID(*object));
		link.prefabName = prefabPath.stem().string();

		std::error_code relativeError;
		const std::filesystem::path relativePrefabPath = std::filesystem::relative(prefabPath, SceneManager::Instance().GetSceneRoot(), relativeError);
		link.prefabPath = relativeError ? prefabPath.generic_string() : relativePrefabPath.generic_string();
		link.overriddenProperties.clear();
		return true;
	}

	ProtectedPrefabInstantiationResult InstantiateRegisteredPrefabGraph(
		const std::filesystem::path& prefabPath,
		const TerraEngine::UUID& prefabGuid,
		nlohmann::json prefabJson,
		std::string_view requestedName,
		std::optional<entt::entity> parent,
		std::size_t rootsPerInstance)
	{
		ProtectedPrefabInstantiationResult result;
		const TerraEngine::Scene::PreparedSceneDecode prepared = Serializer::PreparePrefabDecode(prefabJson);
		if (!prepared.accepted || prepared.cancelled || prepared.objectCount == 0U)
		{
			result.errorCategory = "validation";
			result.message = prepared.reason.empty() ? "Registered prefab has no root objects." : prepared.reason;
			return result;
		}

		ObjectManager& objects = ObjectManager::instance();
		if (objects.IsBulkPublicationActive())
		{
			result.errorCategory = "conflict";
			result.message = "Another protected scene publication is already active.";
			return result;
		}
		std::optional<TerraEngine::UUID> parentUuid;
		if (parent.has_value())
		{
			const std::optional<Object> parentObject = objects.getObject(*parent);
			if (!parentObject)
			{
				result.errorCategory = "validation";
				result.message = "Prefab parent no longer exists in the hierarchy.";
				return result;
			}
			parentUuid = objects.getUUID(*parentObject);
		}

		std::vector<std::optional<TerraEngine::UUID>> sourceRootObjectIds;
		std::vector<TerraEngine::UUID> generatedObjectIds;
		std::string preparationFailure;
		sourceRootObjectIds.reserve(prefabJson["objects"].size());
		if (rootsPerInstance == 0U)
		{
			rootsPerInstance = prefabJson["objects"].size();
		}
		if (rootsPerInstance == 0U || prefabJson["objects"].size() % rootsPerInstance != 0U)
		{
			result.errorCategory = "validation";
			result.message = "Prefab batch root grouping is invalid.";
			return result;
		}
		for (std::size_t instanceRoot = 0U;
			instanceRoot < prefabJson["objects"].size();
			instanceRoot += rootsPerInstance)
		{
			// Repeated instances legitimately repeat authored source UUIDs. Each
			// instance receives its own remap so references stay inside that graph
			// while duplicate UUIDs within one source graph remain a hard error.
			std::unordered_map<TerraEngine::UUID, TerraEngine::UUID> uuidRemap;
			for (std::size_t rootOffset = 0U; rootOffset < rootsPerInstance; ++rootOffset)
			{
				const std::size_t rootIndex = instanceRoot + rootOffset;
				nlohmann::json& objectJson = prefabJson["objects"][rootIndex];
				sourceRootObjectIds.push_back(ReadSerializedObjectUuid(objectJson));
				if (rootIndex == 0U && !requestedName.empty())
				{
					// A multi-root prefab has one canonical response root. Rename only
					// that root so secondary authored roots retain source names.
					objectJson["name"] = std::string(requestedName);
				}
				if (!CollectPrefabInstanceUuidRemap(
					objectJson, uuidRemap, generatedObjectIds, preparationFailure))
				{
					result.errorCategory = "validation";
					result.message = preparationFailure;
					return result;
				}
			}
			for (std::size_t rootOffset = 0U; rootOffset < rootsPerInstance; ++rootOffset)
			{
				RewritePrefabInstanceUuidReferences(
					prefabJson["objects"][instanceRoot + rootOffset], uuidRemap);
			}
		}

		const bool sceneWasDirty = SceneManager::Instance().IsActiveSceneDirty();
		bool publicationActive = false;
		auto rollback = [&]() {
			// IDs are ordered root-before-child, so removing an existing root also
			// removes its descendants; later missing child lookups are harmless.
			for (const TerraEngine::UUID& objectId : generatedObjectIds)
			{
				if (std::optional<Object> object = objects.getObject(objectId))
				{
					objects.removeObject(*object);
				}
			}
			if (publicationActive)
			{
				objects.FinishBulkPublication(false);
				publicationActive = false;
			}
			if (!sceneWasDirty)
			{
				SceneManager::Instance().ClearActiveSceneDirty();
			}
		};

		const TerraEngine::UUID loadedPrefabId = SceneManager::Instance().LoadPrefab(prefabPath);
		const TerraEngine::UUID linkSourceId = loadedPrefabId == TerraEngine::EMPTY_UUID ? prefabGuid : loadedPrefabId;
		std::vector<std::unique_ptr<ICommand>> undoCommands;
		undoCommands.reserve(prefabJson["objects"].size() * (parentUuid.has_value() ? 2U : 1U));
		objects.BeginBulkPublication({prepared.objectCount, prepared.componentCount});
		publicationActive = true;
		try
		{
			for (std::size_t rootIndex = 0U; rootIndex < prefabJson["objects"].size(); ++rootIndex)
			{
				const entt::entity rootEntity = Serializer::DeserializeObjectEntity(prefabJson["objects"][rootIndex], parent);
				if (!objects.getObject(rootEntity).has_value()
					|| !AttachPrefabLink(rootEntity, linkSourceId, sourceRootObjectIds[rootIndex], prefabPath))
				{
					throw std::runtime_error("Prefab root could not be published with its link metadata.");
				}
				result.roots.push_back(rootEntity);
				undoCommands.push_back(std::make_unique<CreateObjectCommand>(rootEntity));
				if (parentUuid.has_value())
				{
					undoCommands.push_back(std::make_unique<SetParentCommand>(rootEntity, std::nullopt, parentUuid));
				}
			}

			for (const TerraEngine::UUID& objectId : generatedObjectIds)
			{
				if (!objects.getObject(objectId).has_value())
				{
					throw std::runtime_error("Prefab graph publication omitted an authored object.");
				}
			}
		}
		catch (const std::exception& error)
		{
			rollback();
			result.roots.clear();
			result.errorCategory = "validation";
			result.message = std::string("Registered prefab graph was rejected: ") + error.what();
			return result;
		}

		objects.FinishBulkPublication(true);
		publicationActive = false;
		UndoRedoSystem::Instance().PushTransactionGroup("Instantiate Prefab", std::move(undoCommands));
		SceneManager::Instance().ForceMarkActiveSceneDirty();
		result.ok = true;
		result.objectCount = prepared.objectCount;
		return result;
	}
}


void MainEditorSubsystem::InitializeTerrainCopyService() {
	using namespace TerraEngine::Editor::Terrain;
	TerrainCopyCallbacks callbacks;
	callbacks.identityAvailable = [](TerraEngine::UUID id) {
		return id != TerraEngine::EMPTY_UUID && !AssetDatabase::Instance().FindAssetByGuid(id)
			&& ResourceManager::Instance().GetRegisteredAssetPath(id, AssetType::Terrain).empty();
	};
	callbacks.validateSource = [this](const TerrainCopyCapture& capture, std::string& error) {
		const AssetMetadata* metadata = AssetDatabase::Instance().FindAssetByGuid(capture.sourceAssetId);
		if(!ctx || !ctx->projectManager->HasActiveProject() || capture.projectEpoch != m_TerrainCopyProjectEpoch
			|| std::filesystem::absolute(AssetDatabase::Instance().GetAssetRoot()).lexically_normal() != capture.assetRoot
			|| !metadata || metadata->importerName != "TerrainImporter"
			|| (capture.assetRoot / metadata->sourcePath).lexically_normal() != capture.sourceDescriptorPath) {
			error = "Terrain copy source or project changed during preparation.";
			return false;
		}
		if(ReadTerrainCopyRootHash(capture.sourceDescriptorPath) != capture.sourceRootHash
			|| ReadTerrainCopyMetadata(capture.sourceDescriptorPath, 1024U * 1024U) != capture.descriptorBytes) {
			error = "Saved terrain changed during copy preparation; retry the copy.";
			return false;
		}
		return true;
	};
	callbacks.registerProvisional = [this](const TerrainCopyPrepared&, const TerrainCopyOwnership& ownership, std::string& error) {
		if(ownership.projectEpoch != m_TerrainCopyProjectEpoch) {
			error = "Terrain copy belongs to a retired project.";
			return false;
		}
		// The service installed and validated complete private outputs. Import runs
		// only here, on the protected owner, and must adopt their fresh durable ID.
		AssetDatabase::Instance().ImportAsset(ownership.descriptorPath, true);
		const auto found = AssetDatabase::Instance().GetAssets().find(ownership.descriptorPath);
		const auto resourcePath = ResourceManager::Instance().GetRegisteredAssetPath(ownership.freshAssetId, AssetType::Terrain);
		if(found == AssetDatabase::Instance().GetAssets().end() || found->second.guid != ownership.freshAssetId
			|| found->second.importerName != "TerrainImporter" || resourcePath.empty()
			|| std::filesystem::absolute(resourcePath).lexically_normal() != ownership.descriptorPath) {
			error = "Terrain copy import did not register its reserved independent identity.";
			return false;
		}
		return true;
	};
	callbacks.finalizeProvisional = [](const TerrainCopyOwnership&) {
		// A committed copy remains an ordinary asset after undo, allowing redo to
		// restore the binding without rebuilding files or allocating another UUID.
	};
	callbacks.rollbackProvisional = [this](const TerrainCopyOwnership& ownership) {
		if(ownership.projectEpoch != m_TerrainCopyProjectEpoch)
			return TerrainCopyCleanupResult{TerrainCopyCleanupDisposition::OwnershipLost, "Terrain copy cleanup project ownership changed."};
		std::string error;
		if(!AssetDatabase::Instance().UnregisterProvisionalTerrainCopy(ownership.descriptorPath, ownership.freshAssetId, error))
			return TerrainCopyCleanupResult{TerrainCopyCleanupDisposition::OwnershipLost, std::move(error)};
		return TerrainCopyCleanupResult{};
	};
	m_TerrainCopies = std::make_unique<TerrainIndependentCopyService>(std::move(callbacks));
}

// Trace storage is allocated only on explicit admission. Each protected frame
// copies bounded plain records; JSON and timing queries occur only on trace.get.
struct MainEditorSubsystem::SceneViewTraceState
{
	using Content = TerraEngine::Renderer::Vulkan::SceneViewContentStamp;
	struct Sample
	{
		TerraEngine::Editor::ViewportTextureRegistration registration{};
		std::optional<Content> content;
		std::array<float, 4> clip{};
		std::uint32_t commandCount = 0;
		std::uint64_t elementCount = 0;
		bool repeatedContent = false;
	};
	struct Event
	{
		std::uint64_t sequence = 0, uiFrameId = 0, queuedPoseSequence = 0;
		std::uint64_t sceneOwnerRevision = 0, effectiveGraphicsRevision = 0, requestedGraphicsRevision = 0;
		std::optional<TerraEngine::Renderer::GraphicsSettings::GraphicsLifecycleStamp> lifecycle;
		std::optional<TerraEngine::Renderer::GraphicsSettings::GraphicsViewIdentity> view;
		TerraEngine::Renderer::Vulkan::EditorPresentResult present;
		std::uint64_t completedUiSubmissionSerial = 0;
		std::array<Sample, 16> samples{};
		std::uint32_t sampleCount = 0, sceneCommandCount = 0, sampleOverflow = 0;
		std::uint32_t framebufferWidth = 0, framebufferHeight = 0;
		bool drawDataInspected = false;
	};
	std::array<Event, 1024> events{};
	std::array<std::optional<Content>, 16> lastWsiContents{};
	Event pending;
	std::uint64_t session = 0, nextSequence = 1, dropped = 0;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	std::uint64_t archivedRows = 0, archivedBytes = 0;
	bool archiveOverflow = false;
#endif
	std::size_t begin = 0, count = 0;
	bool enabled = false, hasPending = false;
};

MainEditorSubsystem::MainEditorSubsystem() = default;
MainEditorSubsystem::~MainEditorSubsystem()
{
	// Detaching waits for worker callbacks before the alert queue is destroyed.
	Logger::Instance().RemoveSink(m_ShaderInterfaceLogSink);
}

bool MainEditorSubsystem::RetireTerrainCopies() {
	if(!m_TerrainCopies) return true;
	// Consume already-committed receipts before any SceneMutationQueue Clear.
	// Physical draining belongs only to explicit close/shutdown, never a frame.
	PublishCommittedEditorTransactionsToUndo();
	if(m_EditorReceiptBatch.HasPending()) {
		TERRAENGINE_LOG(LogLevel::Error, "Project transition waits for retained editor receipt recovery.");
		return false;
	}
	m_TerrainCopies->RetireProject(m_TerrainCopyProjectEpoch);
	if(!m_TerrainCopies->DrainAtShutdown()) {
		TERRAENGINE_LOG(LogLevel::Error, "Project close waits for terrain copy receipt or cleanup recovery; project owners remain alive.");
		return false;
	}
	return true;
}

void MainEditorSubsystem::Initialize(EditorContext& context) {
	ctx = &context;
	if (m_ShaderInterfaceLogSink == 0) {
		m_ShaderInterfaceLogSink = Logger::Instance().AddSink([this](const LogEntry& entry) {
			if (entry.level != LogLevel::Error ||
				entry.category != TerraEngine::Resource::kShaderInterfaceMismatchLogCategory) return;
			// One shader can be linked by several collections. Collapse identical
			// pending errors and bound the queue during large project imports.
			constexpr std::size_t maxAlerts = 16;
			std::lock_guard lock(m_ShaderInterfaceAlertMutex);
			if (std::ranges::find(m_ShaderInterfaceAlerts, entry.message) != m_ShaderInterfaceAlerts.end()) return;
			if (m_ShaderInterfaceAlerts.size() == maxAlerts) m_ShaderInterfaceAlerts.pop_back();
			m_ShaderInterfaceAlerts.push_back(entry.message);
		});
	}
	InitializeTerrainCopyService();
	context.exportController = std::make_shared<EditorExportOperationController>();

	// Set engine root to the executable's directory so default shaders can be found
	// even if the project asset root is changed later.
	ResourceManager::Instance().SetEngineRoot(ResolveEditorRuntimeRoot());
	
	// Initialize Windows
	context.editorProfiler = std::make_shared<EditorProfilerService>();
	context.editorProfiler->Initialize(context);
	m_Windows.push_back(std::make_shared<HierarchyWindow>(this));
	m_Windows.push_back(std::make_shared<InspectorWindow>(this));
	// Terrain authoring is selected-component UI backed by a persistent service.
	// Keeping it outside m_Windows prevents ImGui docking/layout restoration from
	// recreating the obsolete standalone Terrain Tools window.
	m_TerrainTools = std::make_shared<TerrainWindow>();
	m_Windows.push_back(std::make_shared<ProjectBrowserWindow>(this));
	m_Windows.push_back(std::make_shared<GameViewWindow>(this));
	m_Windows.push_back(std::make_shared<SceneViewWindow>(this));
	// Navigation diagnostics is a regular dockable window. Its data extraction
	// remains opt-in and is additionally gated by its visible state in Scene View.
	m_Windows.push_back(std::make_shared<TerraEngine::Editor::Navigation::NavigationWindow>());
	m_Windows.push_back(std::make_shared<ProjectSettingsWindow>(this));
	m_Windows.push_back(std::make_shared<PreferencesWindow>(this));
	m_Windows.push_back(std::make_shared<BuildProfilesWindow>(this));
	m_Windows.push_back(std::make_shared<ProfilerWindow>(this));
	m_Windows.push_back(std::make_shared<PhysicsDiagnosticsWindow>(this));
	m_Windows.push_back(std::make_shared<AudioMixerWindow>(this));
	m_Windows.push_back(std::make_shared<AudioDiagnosticsWindow>(this));
	m_Windows.push_back(std::make_shared<SchedulerDiagnosticsWindow>(this));
	m_Windows.push_back(std::make_shared<ResourceResidencyWindow>(this));
	m_Windows.push_back(std::make_shared<UIBuilderWindow>(this));
	// These windows declare their own Animation menu paths. Registering the
	// persistent objects here lets the existing docking/layout system restore
	// visibility without giving a menu command any authoring side effects.
	// Animation authoring windows observe the shared Project Browser selection.
	// Passing this owner keeps selection lifetime in the workspace subsystem and
	// prevents any window from retaining a transient browser item pointer.
	m_Windows.push_back(std::make_shared<SkeletonEditorWindow>(this));
	m_Windows.push_back(std::make_shared<AnimationClipEditorWindow>(this));
	m_Windows.push_back(std::make_shared<AnimationControllerWindow>(this));
	m_Windows.push_back(std::make_shared<RetargetEditorWindow>(this));
	m_Windows.push_back(std::make_shared<MotionDatabaseWindow>(this));
	m_Windows.push_back(std::make_shared<RagdollEditorWindow>(this));
	m_Windows.push_back(std::make_shared<AnimationDiagnosticsWindow>());

	UndoRedoSystem::Instance().Initialize(context);
	// The coordinator records authoring history only when a protected completion
	// reports success; wiring it here lets Play Mode preserve the same state.
	m_NavigationAuthoringTransactions = std::make_unique<
		TerraEngine::Editor::Navigation::NavigationAuthoringTransactions>(UndoRedoSystem::Instance());
	ScriptCompilationSubsystem::Instance().Initialize(context);

	ObjectManager::instance().SetOnModifiedCallback([this]() {
		if (m_SuppressObjectModifiedCallback)
		{
			return;
		}
		if (ScriptingSystem::Instance().IsRunning())
		{
			// Play mode runs against a temporary scene snapshot. Runtime script
			// changes, spawned objects, and deferred mutation queue flushes should
			// be discarded on Stop instead of marking the authored scene file dirty.
			return;
		}
		if (m_IsPrefabEditingMode)
		{
			m_PrefabEditingDirty = true;
			return;
		}
		SceneManager::Instance().ForceMarkActiveSceneDirty();
	});

	ScriptingSystem::Instance().SetRunning(false);
	// Editor authoring evaluates a fresh tick-zero palette without advancing it.
	// Some imported skins need that palette to display their authored pose; raw
	// unskinned vertex positions are not necessarily the visible reference pose.
	auto& animationSystem = TerraEngine::Animation::AnimationSystem::Instance();
	animationSystem.SetAuthoredComponentPlaybackEnabled(true);
	animationSystem.SetAuthoredComponentPlaybackAdvancing(false);
	ClearPlayModeSceneState();
	g_ActiveMainEditorSubsystem = this;
	SetApplicationEditorStopPlayModeCallback(&StopPlayModeFromApplicationQuit);
}


void MainEditorSubsystem::OnProjectOpened() {
	if (!ctx || !ctx->projectManager->HasActiveProject()) return;
	++m_TerrainCopyProjectEpoch;
	// A new project admits only requests captured for its new generation.
	if (ctx->exportController) ctx->exportController->BeginProject();
	auto& animationSystem = TerraEngine::Animation::AnimationSystem::Instance();
	// Opening a project begins a new scene identity even when the previous project
	// closed without an engine shutdown.  Retire its immutable animation roots
	// before authoring code can schedule the first frame for this project.
	(void)animationSystem.NotifyLifecycleInvalidation(
		TerraEngine::Animation::AnimationLifecycleBoundary::Scene);
	animationSystem.SetAuthoredComponentPlaybackEnabled(true);
	animationSystem.SetAuthoredComponentPlaybackAdvancing(false);

	auto projectRoot = ctx->projectManager->GetProjectRoot();
	std::filesystem::path assetRoot = projectRoot / "Assets";
	std::filesystem::path sceneRoot = assetRoot / "Scenes";
	

	if (!std::filesystem::exists(sceneRoot)) {
		std::filesystem::create_directories(sceneRoot);
	}

	// Set Scene Root to Assets folder so we can load scenes from anywhere inside Assets
	SceneManager::Instance().SetSceneRoot(assetRoot.string());
	ResourceManager::Instance().SetAssetRoot(assetRoot);
	// Open scene admission only after the incoming project roots are captured.
	// This starts an empty lifetime without loading the previous startup scene.
	SceneManager::Instance().BeginLoadSession();
	RenderSystem::Instance().LoadSettings();
	if (auto preferences = GetWindow<PreferencesWindow>())
	{
		preferences->ApplyStoredPreferencesToRenderSystem();
	}
	
	// Installed automation can create a disposable scene after the editor MCP
	// listener becomes ready. Skipping automatic scene restore for that process
	// prevents a user's heavy authored scene from rendering first, while normal
	// interactive launches keep the existing LastScene/fallback behavior.
	const bool suppressAutomaticSceneOpen =
		IsEnvironmentFlagEnabled("TERRAENGINE_SUPPRESS_AUTOMATIC_SCENE_OPEN");
	if (!suppressAutomaticSceneOpen)
	{
		// Check for last opened scene
		std::filesystem::path lastScenePath = projectRoot / "Library" / "LastScene.txt";
		bool loaded = false;


		if (std::filesystem::exists(lastScenePath)) {
			std::ifstream in(lastScenePath);
			std::string relPath;

			if (std::getline(in, relPath) && !relPath.empty()) {
				// Verify it still exists
				if (std::filesystem::exists(assetRoot / relPath)) {
					OpenScene(relPath);
					if (sceneLoaded) loaded = true;
				}
			}
		}


		if (!loaded) {
			bool foundAny = false;
			if (std::filesystem::exists(assetRoot)) {

				for (const auto& entry : std::filesystem::recursive_directory_iterator(assetRoot)) {

					if (entry.is_regular_file() && entry.path().extension() == ".tescene") {
						std::error_code ec;
						auto rel = std::filesystem::relative(entry.path(), assetRoot, ec);

						if (!ec) {
							OpenScene(rel);
							foundAny = true;
							break;
						}
					}
				}
			}


			if (!foundAny) {
				// Maybe create a new one? For now just do nothing or log.
			}
		}
	}

	// Start simulation-essential managed readiness before refreshing editor-only
	// windows. The scene has already crossed its single protected publication
	// boundary, so no panel can observe a partially populated ObjectManager.
	ScriptCompilationSubsystem::Instance().OnProjectOpened();

	// Project Browser, build-profile UI, profiler documents, and UI Builder state
	// are editor metadata. Refresh them only after the active authored scene is
	// complete; this work cannot delay or partially expose simulation state.
	if (auto browser = GetWindow<ProjectBrowserWindow>()) browser->Reset();
	if (auto buildProfiles = GetWindow<BuildProfilesWindow>()) buildProfiles->OnProjectOpened();
	if (ctx->editorProfiler) ctx->editorProfiler->OnProjectOpened();
	if (auto uiBuilder = GetWindow<UIBuilderWindow>()) uiBuilder->ResetForProjectOpen();
	ctx->projectManager->MarkEditorMetadataReady();
}


void MainEditorSubsystem::CapturePlayModeSceneState()
{
	m_HasPlayModeSceneSnapshot = false;
	m_PlayModeSceneSnapshotPacket.reset();
	m_PlayModeSelectedEntityUuid.reset();
	m_PlayModeSelectedEntityUuids.clear();
	m_PlayModeSceneWasDirty = SceneManager::Instance().IsActiveSceneDirty();
	m_PlayModeSceneRenderSettings = SceneManager::Instance().GetActiveSceneRenderSettings();
	m_LastPlayModeRestorationResult = {};

	nlohmann::json snapshotJson;
	const SceneDocument* activeScene = SceneManager::Instance().GetActiveScene();
	// The restore packet uses the same strict, versioned scene decoder as authored
	// files, so identify this in-memory document before worker-safe preparation.
	snapshotJson["format"] = TerraEngine::Scene::kTerraSceneUnboundedFormat;
	snapshotJson["name"] = activeScene != nullptr ? activeScene->name : "ActiveScene";
	snapshotJson["sceneSettings"] = Serializer::SerializeSceneRenderSettings(SceneManager::Instance().GetActiveSceneRenderSettings());
	snapshotJson["objects"] = nlohmann::json::array();

	// Capture the full live hierarchy and reflected component payloads before
	// play starts so Stop can rebuild the exact authored scene state without
	// touching the on-disk scene file.
	for (Object rootObject : ObjectManager::instance().getRootObjects())
	{
		snapshotJson["objects"].push_back(Serializer::SerializeObject(rootObject));
	}

	auto graph = TerraEngine::Scene::BuildSceneGraphFromObjectManager(ObjectManager::instance());
	auto summary = TerraEngine::Scene::BuildSceneRuntimeSummary(graph);
	TERRAENGINE_LOG(LogLevel::Info, "Captured editor play-mode scene summary with " << summary.objects.size() << " objects.");


	if (selectedEntity.has_value())
	{
		if (std::optional<Object> selectedObject = ObjectManager::instance().getObject(*selectedEntity))
		{
			m_PlayModeSelectedEntityUuid = ObjectManager::instance().getUUID(*selectedObject);
		}
	}
	// Store every stable selection ID, not only the primary object. The packet
	// changes EnTT handles during publication, while UUIDs continue to identify
	// the same authored selection after the protected restore boundary.
	m_PlayModeSelectedEntityUuids = selectedEntityUuids;

	// Prepare an owned, deterministic object table before Play begins. This
	// replaces the former text dump/reparse path: the cached packet carries the
	// authored data directly to the one protected Stop boundary.
	const std::uint64_t expectedGeneration = ObjectManager::instance().GetSceneGeneration();
	const TerraEngine::Scene::PreparedSceneDecode prepared = Serializer::PrepareSceneDecode(snapshotJson);
	m_PlayModeSceneSnapshotPacket = TerraEngine::Scene::BuildBulkScenePublicationPacket(
		prepared,
		expectedGeneration,
		expectedGeneration);
	m_LastPlayModeRestorationResult.snapshotCaptured = !m_PlayModeSceneSnapshotPacket->cancelled;
	m_LastPlayModeRestorationResult.preparedGeneration = expectedGeneration;
	m_LastPlayModeRestorationResult.reason = prepared.reason;
	if (!prepared.accepted)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Could not prepare the authored Play Mode restoration packet: " << prepared.reason);
		m_PlayModeSceneSnapshotPacket.reset();
		return;
	}
	m_HasPlayModeSceneSnapshot = true;
}


void MainEditorSubsystem::RestorePlayModeSceneState()
{
	if (!m_HasPlayModeSceneSnapshot || !m_PlayModeSceneSnapshotPacket.has_value())
	{
		return;
	}

	// Runtime code may replace or clear the live scene while Play Mode is active,
	// which legitimately advances ObjectManager's scene generation. The cached
	// packet is owned by this exact Play Mode session, so retarget its optimistic
	// generation check to the live runtime graph at Stop. Project close, editor
	// scene changes, and shutdown clear m_HasPlayModeSceneSnapshot separately;
	// therefore only the active session can authorize this protected restore.
	TerraEngine::Scene::BulkScenePublicationPacket restorePacket = *m_PlayModeSceneSnapshotPacket;
	restorePacket.expectedSceneGeneration = ObjectManager::instance().GetSceneGeneration();

	// Stop runs on the editor's protected lifecycle boundary, so it may make the
	// complete authored graph visible atomically after the session-owned packet
	// has been rebound to the runtime scene generation it is replacing.
	const TerraEngine::Scene::BulkScenePublicationPreflight preflight =
		TerraEngine::Scene::PreflightBulkScenePublication(restorePacket, ObjectManager::instance());
	if (!preflight.accepted)
	{
		m_LastPlayModeRestorationResult.stale = true;
		m_LastPlayModeRestorationResult.reason = preflight.reason;
		TERRAENGINE_LOG(LogLevel::Warning, "Play Mode authored restore was rejected: " << preflight.reason);
		ClearPlayModeSceneState();
		SetSelectedEntity(std::nullopt);
		return;
	}

	const TerraEngine::Scene::BulkScenePublicationResult publication =
		TerraEngine::Scene::PublishBulkScenePacket(restorePacket, ObjectManager::instance());
	m_LastPlayModeRestorationResult.cancelled = publication.cancelled;
	m_LastPlayModeRestorationResult.publishedGeneration = publication.publishedSceneGeneration;
	m_LastPlayModeRestorationResult.reason = publication.reason;
	if (!publication.published)
	{
		m_LastPlayModeRestorationResult.stale = publication.reason.find("stale scene generation") != std::string::npos;
		TERRAENGINE_LOG(LogLevel::Error, "Play Mode authored restore failed: " << publication.reason);
		ClearPlayModeSceneState();
		SetSelectedEntity(std::nullopt);
		return;
	}

	SceneManager::Instance().SetActiveSceneRenderSettings(m_PlayModeSceneRenderSettings);

	ScriptingSystem::Instance().RebuildRestoredSceneBindings();
	auto restoredGraph = TerraEngine::Scene::BuildSceneGraphFromObjectManager(ObjectManager::instance());
	auto restoredSummary = TerraEngine::Scene::BuildSceneRuntimeSummary(restoredGraph);
	TERRAENGINE_LOG(LogLevel::Info, "Restored editor play-mode scene summary with " << restoredSummary.objects.size() << " objects.");

	if (m_PlayModeSceneWasDirty)
	{
		SceneManager::Instance().ForceMarkActiveSceneDirty();
	}
	else
	{
		SceneManager::Instance().ClearActiveSceneDirty();
	}
	m_LastPlayModeRestorationResult.dirtyStateRestored = true;
	m_LastPlayModeRestorationResult.prefabStatePreserved = m_IsPrefabEditingMode;


	std::vector<entt::entity> restoredSelection;
	restoredSelection.reserve(m_PlayModeSelectedEntityUuids.size());
	for (const TerraEngine::UUID objectId : m_PlayModeSelectedEntityUuids)
	{
		if (const std::optional<Object> restoredObject = ObjectManager::instance().getObject(objectId))
		{
			restoredSelection.push_back(restoredObject->EntityId());
		}
	}
	if (!restoredSelection.empty())
	{
		SetSelectedEntities(restoredSelection);
		m_LastPlayModeRestorationResult.selectionRestored = restoredSelection.size() == m_PlayModeSelectedEntityUuids.size();
	}
	else if (m_PlayModeSelectedEntityUuid.has_value())
	{
		if (auto restoredObject = ObjectManager::instance().getObject(*m_PlayModeSelectedEntityUuid))
		{
			SetSelectedEntity(restoredObject->EntityId());
			m_LastPlayModeRestorationResult.selectionRestored = true;
		}
		else
		{
			SetSelectedEntity(std::nullopt);
		}
	}
	else
	{
		SetSelectedEntity(std::nullopt);
	}
	m_LastPlayModeRestorationResult.completed = true;

	ClearPlayModeSceneState();
}


void MainEditorSubsystem::RetireGraphicsPlaySession()
{
	if(!m_GraphicsPlaySessionActive) return;
	m_GraphicsPlaySessionActive = false;
	// Teardown may omit or already retire the renderer. Resolve the engine-owned
	// system instead of reaching through a process-global renderer singleton.
	if(ctx && ctx->engine)
		if(auto* renderer = ctx->engine->GetSystem<RenderSystem>())
			renderer->SetGraphicsSettingsPlaySessionGeneration(0U);
}

void MainEditorSubsystem::ClearPlayModeSceneState()
{
	m_HasPlayModeSceneSnapshot = false;
	m_PlayModeSceneWasDirty = false;
	m_PlayModeSceneSnapshotPacket.reset();
	m_PlayModeSelectedEntityUuid.reset();
	m_PlayModeSelectedEntityUuids.clear();
}

void MainEditorSubsystem::CapturePrefabReturnSceneState()
{
	m_HasPrefabReturnSceneSnapshot = false;
	m_PrefabReturnSceneSnapshotJson.clear();
	m_PrefabReturnSelectedEntityUuid.reset();
	m_PrefabReturnSceneWasDirty = SceneManager::Instance().IsActiveSceneDirty();
	m_PrefabReturnGameViewCameras.clear();

	const auto sceneCameras = ObjectManager::instance().getObjectsWithComponents<Transform, CameraComponent>();
	for (Object cameraObject : sceneCameras)
	{
		const Transform* transform = ObjectManager::instance().GetComponent<Transform>(cameraObject);
		const CameraComponent* camera = ObjectManager::instance().GetComponent<CameraComponent>(cameraObject);
		if (transform == nullptr || camera == nullptr)
		{
			continue;
		}

		// Copy only the render-facing camera fields needed to rebuild the same
		// Game View camera after prefab mode swaps in an isolated ObjectManager.
		PrefabReturnGameViewCamera cachedCamera;
		cachedCamera.worldPose = transform->worldPose;
		cachedCamera.up = camera->up;
		cachedCamera.verticalFovDegrees = camera->verticalFovDegrees;
		cachedCamera.nearPlane = camera->nearPlane;
		cachedCamera.farPlane = camera->farPlane;
		m_PrefabReturnGameViewCameras.push_back(cachedCamera);
	}

	nlohmann::json snapshotJson;
	const SceneDocument* activeScene = SceneManager::Instance().GetActiveScene();
	snapshotJson["name"] = activeScene != nullptr ? activeScene->name : "ActiveScene";
	snapshotJson["sceneSettings"] = Serializer::SerializeSceneRenderSettings(SceneManager::Instance().GetActiveSceneRenderSettings());
	snapshotJson["objects"] = nlohmann::json::array();

	for (Object rootObject : ObjectManager::instance().getRootObjects())
	{
		snapshotJson["objects"].push_back(Serializer::SerializeObject(rootObject));
	}

	if (selectedEntity.has_value())
	{
		if (std::optional<Object> selectedObject = ObjectManager::instance().getObject(*selectedEntity))
		{
			m_PrefabReturnSelectedEntityUuid = ObjectManager::instance().getUUID(*selectedObject);
		}
	}

	m_PrefabReturnSceneSnapshotJson = snapshotJson.dump();
	m_HasPrefabReturnSceneSnapshot = true;
}

void MainEditorSubsystem::RestorePrefabReturnSceneState()
{
	if (!m_HasPrefabReturnSceneSnapshot)
	{
		return;
	}

	if (!LoadPrefabReturnSceneSnapshotIntoObjectManager(true))
	{
		return;
	}

	m_HasPrefabReturnSceneSnapshot = false;
	m_PrefabReturnSceneSnapshotJson.clear();
	m_PrefabReturnSelectedEntityUuid.reset();
	m_PrefabReturnGameViewCameras.clear();
}

void MainEditorSubsystem::CaptureCurrentPrefabEditingState()
{
	if (!m_IsPrefabEditingMode || !m_PrefabObjectsLoadedForEditor)
	{
		return;
	}

	nlohmann::json prefabJson;
	prefabJson["name"] = m_PrefabEditingPath.empty() ? "Prefab" : m_PrefabEditingPath.stem().string();
	prefabJson["objects"] = nlohmann::json::array();
	for (Object rootObject : ObjectManager::instance().getRootObjects())
	{
		prefabJson["objects"].push_back(Serializer::SerializeObject(rootObject));
	}

	if (selectedEntity.has_value())
	{
		if (std::optional<Object> selectedObject = ObjectManager::instance().getObject(*selectedEntity))
		{
			m_PrefabEditingSelectedEntityUuid = ObjectManager::instance().getUUID(*selectedObject);
		}
	}
	else
	{
		m_PrefabEditingSelectedEntityUuid.reset();
	}

	m_PrefabEditingObjectSnapshotJson = prefabJson.dump();
}

bool MainEditorSubsystem::EnsurePrefabObjectsLoadedForEditor()
{
	if (!m_IsPrefabEditingMode || m_PrefabObjectsLoadedForEditor)
	{
		return false;
	}

	return LoadPrefabEditingSnapshotIntoObjectManager();
}

void MainEditorSubsystem::RestoreSceneObjectsForRuntimeDuringPrefabEdit()
{
	if (!m_IsPrefabEditingMode || !m_PrefabObjectsLoadedForEditor)
	{
		return;
	}

	if (!m_PrefabEditOpenedFromSceneObject)
	{
		return;
	}

	CaptureCurrentPrefabEditingState();
	if (LoadPrefabReturnSceneSnapshotIntoObjectManager(false))
	{
		m_PrefabObjectsLoadedForEditor = false;
		SetSelectedEntity(std::nullopt);
	}
}

bool MainEditorSubsystem::LoadPrefabEditingSnapshotIntoObjectManager()
{
	if (m_PrefabEditingObjectSnapshotJson.empty())
	{
		return false;
	}

	nlohmann::json snapshotJson;
	try
	{
		snapshotJson = nlohmann::json::parse(m_PrefabEditingObjectSnapshotJson);
	}
	catch (const nlohmann::json::parse_error& parseError)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Failed to parse prefab editing snapshot at byte " << parseError.byte << ": " << parseError.what());
		SetSelectedEntity(std::nullopt);
		return false;
	}

	m_SuppressObjectModifiedCallback = true;
	ObjectManager::instance().clear();
	if (snapshotJson.contains("objects") && snapshotJson["objects"].is_array())
	{
		for (const nlohmann::json& objectJson : snapshotJson["objects"])
		{
			Serializer::DeserializeObjectEntity(objectJson);
		}
	}
	m_SuppressObjectModifiedCallback = false;

	m_PrefabObjectsLoadedForEditor = true;
	if (m_PrefabEditingSelectedEntityUuid.has_value())
	{
		if (auto restoredObject = ObjectManager::instance().getObject(*m_PrefabEditingSelectedEntityUuid))
		{
			SetSelectedEntity(restoredObject->EntityId());
		}
		else
		{
			SetSelectedEntity(std::nullopt);
		}
	}
	else
	{
		SetSelectedEntity(std::nullopt);
	}

	return true;
}

bool MainEditorSubsystem::LoadPrefabReturnSceneSnapshotIntoObjectManager(bool restoreSelection)
{
	if (!m_HasPrefabReturnSceneSnapshot)
	{
		return false;
	}

	nlohmann::json snapshotJson;
	try
	{
		snapshotJson = nlohmann::json::parse(m_PrefabReturnSceneSnapshotJson);
	}
	catch (const nlohmann::json::parse_error& parseError)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Failed to parse prefab return scene snapshot at byte " << parseError.byte << ": " << parseError.what());
		SetSelectedEntity(std::nullopt);
		return false;
	}

	m_SuppressObjectModifiedCallback = true;
	ObjectManager::instance().clear();
	if (snapshotJson.contains("sceneSettings"))
	{
		SceneManager::Instance().SetActiveSceneRenderSettings(Serializer::DeserializeSceneRenderSettings(snapshotJson["sceneSettings"]));
	}
	if (snapshotJson.contains("objects") && snapshotJson["objects"].is_array())
	{
		for (const nlohmann::json& objectJson : snapshotJson["objects"])
		{
			Serializer::DeserializeObjectEntity(objectJson);
		}
	}
	m_SuppressObjectModifiedCallback = false;

	if (m_PrefabReturnSceneWasDirty)
	{
		SceneManager::Instance().ForceMarkActiveSceneDirty();
	}
	else
	{
		SceneManager::Instance().ClearActiveSceneDirty();
	}

	if (restoreSelection && m_PrefabReturnSelectedEntityUuid.has_value())
	{
		if (auto restoredObject = ObjectManager::instance().getObject(*m_PrefabReturnSelectedEntityUuid))
		{
			SetSelectedEntity(restoredObject->EntityId());
		}
		else
		{
			SetSelectedEntity(std::nullopt);
		}
	}
	else if (restoreSelection)
	{
		SetSelectedEntity(std::nullopt);
	}

	return true;
}

bool MainEditorSubsystem::TryApplyPrefabModeGameViewCameras(float aspect) const
{
	if (!m_IsPrefabEditingMode || m_PrefabReturnGameViewCameras.empty())
	{
		return false;
	}

	if (aspect <= 0.0001f)
	{
		aspect = 1.0f;
	}

	for (const PrefabReturnGameViewCamera& camera : m_PrefabReturnGameViewCameras)
	{
		const glm::vec3 forward = camera.worldPose.rotation * glm::vec3(0.0f, 0.0f, -1.0f);
		glm::vec3 up = camera.worldPose.rotation * camera.up;
		if (glm::length(up) < 0.0001f)
		{
			up = glm::vec3(0.0f, 1.0f, 0.0f);
		}

		// Feed the renderer through its normal Game View camera entry point, so
		// prefab editing only changes camera ownership, not render behavior.
		const glm::mat4 view = glm::lookAt(glm::vec3(0.0f), forward, glm::normalize(up));
		// Keep prefab-return Game View cameras in Vulkan's 0..1 depth space so
		// renderer depth tests and Hi-Z occlusion interpret the same projection.
		glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(camera.verticalFovDegrees), aspect, camera.nearPlane, camera.farPlane);
		proj[1][1] *= -1.0f;
		RenderSystem::Instance().SetGameViewCamera(view, proj, camera.worldPose.position);
	}

	return true;
}

bool MainEditorSubsystem::LoadPrefabIntoIsolatedObjectManager(const std::filesystem::path& path)
{
	std::ifstream input(path, std::ios::binary);
	if (!input)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Failed to open prefab for editing: " << path);
		return false;
	}

	nlohmann::json prefabJson;
	try
	{
		input >> prefabJson;
	}
	catch (const nlohmann::json::parse_error& parseError)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Prefab edit file failed JSON parse at byte " << parseError.byte << ": " << parseError.what() << " Path: " << path);
		return false;
	}

	m_SuppressObjectModifiedCallback = true;
	ObjectManager::instance().clear();
	if (prefabJson.contains("objects") && prefabJson["objects"].is_array())
	{
		for (const nlohmann::json& objectJson : prefabJson["objects"])
		{
			Serializer::DeserializeObjectEntity(objectJson);
		}
	}
	m_SuppressObjectModifiedCallback = false;

	SetSelectedEntity(std::nullopt);
	return true;
}


void MainEditorSubsystem::OpenScene(const std::filesystem::path& path) {
	if(!RetireTerrainCopies()) return;
	++m_TerrainCopyProjectEpoch;
	if(auto terrainTools = GetWindow<TerrainWindow>())
		terrainTools->CancelDetachedPreview("Terrain preview cancelled while opening another scene.");
	if (m_IsPrefabEditingMode)
	{
		ClosePrefabMode();
	}
	ProjectSceneLoadDecision loadDecision;
	TerraEngine::UUID sceneId = TerraEngine::EMPTY_UUID;
	if (ctx != nullptr && ctx->projectManager != nullptr && ctx->projectManager->HasActiveProject())
	{
		std::string preparationError;
		if (!ctx->projectManager->PrepareSceneForLoading(path, loadDecision, &preparationError))
		{
			TERRAENGINE_LOG(LogLevel::Error, "Could not prepare scene '" << path << "': " << preparationError);
			return;
		}
		if (!ctx->projectManager->IsProjectLoadGenerationCurrent(loadDecision.projectGeneration))
		{
			TERRAENGINE_LOG(LogLevel::Warning, "Discarded a prepared scene after its project generation closed or changed.");
			return;
		}
		sceneId = SceneManager::Instance().LoadPreparedScene(
			path,
			std::move(loadDecision.sceneDocument),
			std::move(loadDecision.preparedScene));
	}
	else
	{
		// Projects use a prepared source/derived packet above. The standalone
		// editor path still needs an authoritative reread for explicit open.
		sceneId = SceneManager::Instance().ReloadScene(path);
	}
		if (sceneId != TerraEngine::EMPTY_UUID && SceneManager::Instance().SetActiveScene(sceneId)) {
			sceneLoaded = true;
			m_CurrentScenePath = path;
			ClearPlayModeSceneState();
			UndoRedoSystem::Instance().Clear();

			auto graph = TerraEngine::Scene::BuildSceneGraphFromObjectManager(ObjectManager::instance());
			auto summary = TerraEngine::Scene::BuildSceneRuntimeSummary(graph);
			TERRAENGINE_LOG(LogLevel::Info, "Editor scene graph loaded with " << summary.objects.size() << " objects and " << summary.diagnostics.size() << " diagnostics.");
			for (const auto& diagnostic : summary.diagnostics)
			{
				TERRAENGINE_LOG(LogLevel::Warning, "Editor scene graph diagnostic: " << TerraEngine::Scene::FormatSceneDiagnostic(diagnostic));
			}
			terrainProxyRestorePending = false;
			ObjectManager::instance().forEachObjectWithComponents<TerrainComponent>(
				[this](Object, TerrainComponent& terrain)
				{
					// Asset discovery may still be reconciling .meta files here. Update
					// performs the restore once the descriptor UUID becomes resolvable.
					terrainProxyRestorePending = terrainProxyRestorePending
						|| (terrain.visible && terrain.terrainAssetId != TerraEngine::EMPTY_UUID);
				});
			if (ctx != nullptr && ctx->projectManager != nullptr && loadDecision.prepared)
			{
				ctx->projectManager->MarkSimulationEssentialReady(loadDecision);
			}
	
			// Save to LastScene.txt
	
		if (ctx && ctx->projectManager->HasActiveProject()) {
			auto projectRoot = ctx->projectManager->GetProjectRoot();
			std::filesystem::path libDir = projectRoot / "Library";

			if (!std::filesystem::exists(libDir)) {
				std::filesystem::create_directories(libDir);
			}
			
			std::ofstream out(libDir / "LastScene.txt");
			// path is typically relative to SceneRoot.
			// If path is absolute, we should make it relative if possible,
			// but SceneManager usually takes relative paths.
			// Assuming path is relative to SceneRoot (Assets/Scenes)
			out << path.generic_string();
		}
	}
}

bool MainEditorSubsystem::OpenPrefabAsset(const std::filesystem::path& path)
{
	return OpenPrefabAssetInternal(path, false);
}

bool MainEditorSubsystem::InstantiatePrefabAsset(const TerraEngine::UUID& prefabGuid, std::optional<entt::entity> parent)
{
	const AssetMetadata* metadata = AssetDatabase::Instance().FindAssetByGuid(prefabGuid);
	if (metadata == nullptr || metadata->importerName != "PrefabImporter")
	{
		TERRAENGINE_LOG(LogLevel::Warning, "Dropped prefab payload does not reference a registered prefab asset.");
		return false;
	}

	const std::filesystem::path prefabPath = ResolvePrefabAssetPath(*metadata);
	std::filesystem::path databaseRelativePath = metadata->sourcePath.lexically_normal();
	if (databaseRelativePath.is_absolute())
	{
		std::error_code relativeError;
		databaseRelativePath = std::filesystem::relative(
			databaseRelativePath, AssetDatabase::Instance().GetAssetRoot(), relativeError);
		if (relativeError)
		{
			TERRAENGINE_LOG(LogLevel::Error, "Registered prefab path is outside the active AssetDatabase root: " << prefabPath);
			return false;
		}
	}

	std::uint64_t publishedGeneration = 1U;
	GeneratedModelPackageChildMetadata generatedChild;
	if (AssetDatabase::Instance().TryGetGeneratedModelPackageChildMetadata(
		prefabGuid, GeneratedModelPackageChildKind::Prefab, generatedChild))
	{
		publishedGeneration = std::max<std::uint64_t>(1U, generatedChild.publishedGeneration);
	}

	// Drag/drop and automation register the indexed asset into the same service,
	// then enter one graph transaction. This prevents either caller from drifting
	// into a simplified or partially visible prefab implementation.
	const PrefabAuthoringService::Result registered = prefabAuthoringService.RegisterExistingAsset(
		(std::filesystem::path("Assets") / databaseRelativePath).lexically_normal(),
		prefabPath,
		prefabGuid,
		publishedGeneration);
	const PrefabAuthoringService::Result instantiated = registered.ok
		? prefabAuthoringService.Instantiate(registered.data.value("prefabId", std::string{}), {}, parent)
		: registered;
	if (!instantiated.ok)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Failed to instantiate registered prefab graph: " << instantiated.message << " Path: " << prefabPath);
		return false;
	}

	const std::optional<TerraEngine::UUID> instanceId = TerraEngine::ParseUUID(
		instantiated.data.value("instanceId", std::string{}));
	const std::optional<Object> instance = instanceId ? ObjectManager::instance().getObject(*instanceId) : std::nullopt;
	if (!instance)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Prefab graph transaction returned an invalid canonical root: " << prefabPath);
		return false;
	}
	SetSelectedEntity(instance->EntityId());
	TERRAENGINE_LOG(LogLevel::Info, "Instantiated prefab into hierarchy: " << prefabPath);
	return true;
}

bool MainEditorSubsystem::OpenPrefabAssetInternal(const std::filesystem::path& path, bool openedFromSceneObject)
{
	if(!RetireTerrainCopies()) return false;
	++m_TerrainCopyProjectEpoch;
	if(auto terrainTools = GetWindow<TerrainWindow>())
		terrainTools->CancelDetachedPreview("Terrain preview cancelled while entering prefab editing.");
	const std::filesystem::path absolutePath = std::filesystem::absolute(path).lexically_normal();
	if (absolutePath.extension() != ".teprefab")
	{
		return false;
	}

	if (m_IsPrefabEditingMode && m_PrefabEditingDirty)
	{
		SaveOpenPrefab();
	}

	if (!m_IsPrefabEditingMode)
	{
		CapturePrefabReturnSceneState();
	}

	if (!LoadPrefabIntoIsolatedObjectManager(absolutePath))
	{
		if (!m_IsPrefabEditingMode)
		{
			RestorePrefabReturnSceneState();
		}
		return false;
	}

	m_IsPrefabEditingMode = true;
	m_PrefabEditingDirty = false;
	m_PrefabEditingPath = absolutePath;
	m_PrefabObjectsLoadedForEditor = true;
	m_PrefabEditOpenedFromSceneObject = openedFromSceneObject;
	CaptureCurrentPrefabEditingState();

	TERRAENGINE_LOG(LogLevel::Info, "Opened prefab in isolated edit mode: " << absolutePath);
	return true;
}

bool MainEditorSubsystem::OpenPrefabFromObject(entt::entity object)
{
	std::optional<Object> objectHandle = ObjectManager::instance().getObject(object);
	PrefabLinkComponent* link = objectHandle ? ObjectManager::instance().GetComponent<PrefabLinkComponent>(*objectHandle) : nullptr;
	if (link == nullptr || link->prefabPath.empty())
	{
		return false;
	}

	std::filesystem::path prefabPath = link->prefabPath;
	if (!prefabPath.is_absolute())
	{
		prefabPath = SceneManager::Instance().GetSceneRoot() / prefabPath;
	}
	return OpenPrefabAssetInternal(prefabPath, true);
}

bool MainEditorSubsystem::SaveOpenPrefab()
{
	if (!m_IsPrefabEditingMode || m_PrefabEditingPath.empty())
	{
		return false;
	}

	if (!m_PrefabObjectsLoadedForEditor && !m_PrefabEditingObjectSnapshotJson.empty())
	{
		nlohmann::json snapshotJson;
		try
		{
			snapshotJson = nlohmann::json::parse(m_PrefabEditingObjectSnapshotJson);
		}
		catch (const nlohmann::json::parse_error& parseError)
		{
			TERRAENGINE_LOG(LogLevel::Error, "Failed to save prefab because the cached edit snapshot failed JSON parse at byte " << parseError.byte << ": " << parseError.what());
			return false;
		}

		std::ofstream snapshotOutput(m_PrefabEditingPath, std::ios::binary);
		if (!snapshotOutput)
		{
			TERRAENGINE_LOG(LogLevel::Error, "Failed to save prefab: " << m_PrefabEditingPath);
			return false;
		}
		snapshotOutput << snapshotJson.dump(4);
		m_PrefabEditingDirty = false;
		TERRAENGINE_LOG(LogLevel::Info, "Saved prefab: " << m_PrefabEditingPath);
		return true;
	}

	nlohmann::json prefabJson;
	prefabJson["name"] = m_PrefabEditingPath.stem().string();
	prefabJson["objects"] = nlohmann::json::array();
	for (Object rootObject : ObjectManager::instance().getRootObjects())
	{
		prefabJson["objects"].push_back(Serializer::SerializeObject(rootObject));
	}

	std::ofstream output(m_PrefabEditingPath, std::ios::binary);
	if (!output)
	{
		TERRAENGINE_LOG(LogLevel::Error, "Failed to save prefab: " << m_PrefabEditingPath);
		return false;
	}

	output << prefabJson.dump(4);
	m_PrefabEditingDirty = false;
	TERRAENGINE_LOG(LogLevel::Info, "Saved prefab: " << m_PrefabEditingPath);
	return true;
}

void MainEditorSubsystem::ClosePrefabMode()
{
	if(!RetireTerrainCopies()) return;
	++m_TerrainCopyProjectEpoch;
	if (!m_IsPrefabEditingMode)
	{
		return;
	}

	if (m_PrefabEditingDirty)
	{
		SaveOpenPrefab();
	}

	m_IsPrefabEditingMode = false;
	m_PrefabEditingDirty = false;
	m_PrefabEditingPath.clear();
	m_PrefabObjectsLoadedForEditor = false;
	m_PrefabEditOpenedFromSceneObject = false;
	m_PrefabEditingObjectSnapshotJson.clear();
	m_PrefabEditingSelectedEntityUuid.reset();
	RestorePrefabReturnSceneState();

	TERRAENGINE_LOG(LogLevel::Info, "Closed prefab edit mode and restored the active scene.");
}


void MainEditorSubsystem::Shutdown() {
	if(!RetireTerrainCopies())
		throw std::runtime_error("Editor shutdown cannot discard unresolved terrain copy ownership.");
	RetireGraphicsPlaySession();
	// Export work owns process trees and immutable requests. Settle it while
	// the project, scripts, resource providers and worker pool still exist.
	if (ctx && ctx->exportController) ctx->exportController->StopAndDrain();
	if (ctx && ctx->editorMcpBridge) ctx->editorMcpBridge->PumpExportJobsAtProtectedFrame();
	if(auto terrainTools = GetWindow<TerrainWindow>())
		terrainTools->CancelDetachedPreview("Terrain preview cancelled during editor shutdown.");
	// Provider-owned bodies must be gone before editor teardown can release the
	// authored ObjectManager state referenced by the current physics snapshot.
	TerraEngine::Locomotion::LocomotionSystem::Instance().RevokeAll();
	TerraEngine::Physics::PhysicsSystem::Instance().StopWorld();
	ClearPlayModeSceneState();
	m_PrefabReturnGameViewCameras.clear();
	if (g_ActiveMainEditorSubsystem == this)
	{
		g_ActiveMainEditorSubsystem = nullptr;
	}
	SetApplicationEditorStopPlayModeCallback(nullptr);
	ScriptCompilationSubsystem::Instance().Shutdown();
	UndoRedoSystem::Instance().Shutdown();

	if (ctx != nullptr && ctx->editorProfiler) {
		ctx->editorProfiler->Shutdown();
		ctx->editorProfiler.reset();
	}
	ctx = nullptr;
	m_Windows.clear();
	m_TerrainTools.reset();
	m_TerrainCopies.reset();
	if(m_NavigationAuthoringTransactions)
		m_NavigationAuthoringTransactions->ExitPlayMode();
	TerraEngine::Navigation::NavigationSystem::Instance().RevokeAllOwners(
		TerraEngine::Navigation::NavigationReason::SceneReplaced);
	TerraEngine::Navigation::NavigationAgentSystem::Instance().RevokeAllAgents(
		TerraEngine::Navigation::NavigationReason::SceneReplaced);
	m_NavigationAuthoringTransactions.reset();
}

bool MainEditorSubsystem::StartPlayMode()
{
	if(ScriptingSystem::Instance().IsRunning()) return false;
	// Never reuse an old lifetime even after the counter is exhausted.
	if(m_GraphicsPlaySessionGeneration == (std::numeric_limits<std::uint64_t>::max)()) return false;
	// Prepare collision before creating any runtime owner. A slow cook leaves the
	// edit frame responsive and Play pending; no simulation step can run early.
	if(m_PlayModeEntryPending && (m_PlayModeEntrySceneRoot != SceneManager::Instance().GetSceneRoot()
		|| m_PlayModeEntrySceneGeneration != ObjectManager::instance().GetSceneGeneration())) {
		m_PlayModeEntryPending = false;
		return false;
	}
	if(auto terrainTools = GetWindow<TerrainWindow>()) {
		bool pending = false;
		std::string error;
		if(!terrainTools->QueueAutomaticTerrainCollision(error, &pending, true)) {
			m_PlayModeEntryPending = false;
			TERRAENGINE_LOG(LogLevel::Error, "Play Mode terrain preparation rejected: " << error);
			return false;
		}
		if(pending) {
			m_PlayModeEntryPending = true;
			m_PlayModeEntrySceneRoot = SceneManager::Instance().GetSceneRoot();
			m_PlayModeEntrySceneGeneration = ObjectManager::instance().GetSceneGeneration();
			return true;
		}
	}
	m_PlayModeEntryPending = false;
	if(!RetireTerrainCopies()) return false;
	++m_TerrainCopyProjectEpoch;
	if(ScriptingSystem::Instance().IsRunning())
	{
		TERRAENGINE_LOG(LogLevel::Error,
			"Play Mode entry rejected because scripting is already running.");
		return false;
	}
	if (ctx != nullptr && ctx->projectManager != nullptr && ctx->projectManager->HasActiveProject()
		&& !ctx->projectManager->GetReadinessState().simulationEssentialReady)
	{
		// Play Mode must never start against a project whose scene publication was
		// cancelled, rejected, or is still waiting for its protected boundary.
		TERRAENGINE_LOG(LogLevel::Error,
			"Play Mode entry rejected because simulation-essential project content is not ready.");
		return false;
	}
	if (ctx != nullptr && ctx->projectManager != nullptr && ctx->projectManager->HasActiveProject())
	{
		// Resolve the durable project document before capturing Play Mode state or
		// creating provider objects. This makes solver quality and every other world
		// policy authoritative even when the Project Settings window was never opened.
		TerraEngine::Physics::PhysicsSettings projectPhysicsSettings;
		std::string settingsError;
		if (!TerraEngine::Editor::ProjectSettings::ReadProjectPhysicsSettings(
			ctx->projectManager->GetProjectRoot(), projectPhysicsSettings, settingsError))
		{
			TERRAENGINE_LOG(LogLevel::Error,
				"Play Mode entry rejected because project physics settings are invalid: " << settingsError);
			return false;
		}
		if (!TerraEngine::Physics::PhysicsSystem::Instance().QueueSettingsUpdate(
			std::move(projectPhysicsSettings)))
		{
			TERRAENGINE_LOG(LogLevel::Error,
				"Play Mode entry rejected because validated project physics settings could not be queued.");
			return false;
		}
	}
	// A detached terrain preview is not authored content. Discard it before the
	// play snapshot so a later input event cannot target the runtime scene.
	if(auto terrainTools = GetWindow<TerrainWindow>())
		terrainTools->CancelDetachedPreview("Terrain preview cancelled when Play Mode started.");
	// Commit pending authoring transactions before capturing the exact pre-play
	// snapshot consumed and later restored by both scripting and physics.
	SceneManager::Instance().ApplySceneMutations("play-mode-entry");
	// Capture navigation's complete authoring revision with the scene snapshot;
	// runtime changes must never leak back into the editor configuration on Stop.
	if(m_NavigationAuthoringTransactions)
		m_NavigationAuthoringTransactions->EnterPlayMode();
	CapturePlayModeSceneState();
	if (!m_HasPlayModeSceneSnapshot)
	{
		// Starting runtime systems without a valid authored restore packet would
		// leave Play Mode unable to return the editor to a complete scene.
		TERRAENGINE_LOG(LogLevel::Error,
			"Play Mode entry rejected because the authored scene restore snapshot could not be captured.");
		if(m_NavigationAuthoringTransactions)
			m_NavigationAuthoringTransactions->ExitPlayMode();
		return false;
	}
	if(!TerraEngine::Physics::PhysicsSystem::Instance().StartWorld())
	{
		ClearPlayModeSceneState();
		if(m_NavigationAuthoringTransactions)
			m_NavigationAuthoringTransactions->ExitPlayMode();
		return false;
	}
	if(auto terrainTools = GetWindow<TerrainWindow>())
	{
		// Terrain collision is derived automatically from the current committed
		// height/hole channels. Queue it after world creation so the terrain publish
		// workload makes the static body visible before the first simulation step.
		std::string collisionError;
		if(!terrainTools->QueueAutomaticTerrainCollision(collisionError))
		{
			TERRAENGINE_LOG(LogLevel::Error,
				"Play Mode terrain collision preparation failed: " << collisionError);
			TerraEngine::Physics::PhysicsSystem::Instance().StopWorld();
			ClearPlayModeSceneState();
			if(m_NavigationAuthoringTransactions)
				m_NavigationAuthoringTransactions->ExitPlayMode();
			return false;
		}
	}
	// Optional saved navigation is read as bounded bytes and deferred to the
	// navigation protected boundary. The candidate is never trusted by path or
	// self-declared fingerprints; NavigationSystem compares it with captured
	// scene geometry before allowing any cache reuse.
	if(ctx != nullptr && ctx->projectManager != nullptr && ctx->projectManager->HasActiveProject())
	{
		const std::filesystem::path cachePath = ctx->projectManager->GetProjectRoot()
			/ "Assets" / "Navigation" / "ground.tenav";
		std::error_code cacheError;
		const std::uintmax_t cacheSize = std::filesystem::file_size(cachePath, cacheError);
		if(!cacheError && cacheSize != 0U && cacheSize <= TerraEngine::Navigation::kMaximumSavedNavigationBytes)
		{
			std::ifstream cacheInput(cachePath, std::ios::binary);
			std::vector<std::byte> cacheBytes(static_cast<std::size_t>(cacheSize));
			if(cacheInput.read(reinterpret_cast<char*>(cacheBytes.data()), static_cast<std::streamsize>(cacheBytes.size())))
			{
				TerraEngine::Navigation::NavigationSystem::SavedNavigationCacheCandidate candidate{};
				candidate.bytes = std::move(cacheBytes);
				candidate.logicalPath = "Assets/Navigation/ground.tenav";
				(void)TerraEngine::Navigation::NavigationSystem::Instance().QueueSavedGroundCacheImport(std::move(candidate));
			}
		}
	}
	if(ctx != nullptr && ctx->engine != nullptr)
		ctx->engine->ResetFrameTimer();
	// The world is now live, so no entry failure can leave an otherwise valid edit
	// publication unnecessarily retired.  This boundary prevents completed edit
	// work from becoming visible after Play Mode owns the simulation clock.
	(void)TerraEngine::Animation::AnimationSystem::Instance()
		.NotifyLifecycleInvalidation(TerraEngine::Animation::AnimationLifecycleBoundary::PlayMode);
	// Entering Play Mode invalidates stopped edit-domain bindings. Their next
	// protected synchronization starts each authored default clip atomically.
	TerraEngine::Animation::AnimationSystem::Instance()
		.SetAuthoredComponentPlaybackEnabled(true);
	TerraEngine::Animation::AnimationSystem::Instance()
		.SetAuthoredComponentPlaybackAdvancing(true);
	TerraEngine::Audio::AudioSystem::Instance().SetRuntimePlaybackEnabled(true);
	// All entry checks succeeded. Capture the transient settings lifetime before
	// managed callbacks can submit their first runtime graphics request.
	++m_GraphicsPlaySessionGeneration;
	m_GraphicsPlaySessionActive = true;
	if(ctx && ctx->engine)
		if(auto* renderer = ctx->engine->GetSystem<RenderSystem>())
			renderer->SetGraphicsSettingsPlaySessionGeneration(m_GraphicsPlaySessionGeneration);
	ScriptingSystem::Instance().SetRunning(true);
	ScriptingSystem::Instance().SetPaused(false);
	(void)TerraEngine::Physics::PhysicsSystem::Instance().SetPaused(false);
	return true;
}

bool MainEditorSubsystem::SetPlayModePaused(bool paused)
{
	if(!ScriptingSystem::Instance().IsRunning())
		return false;
	if(!TerraEngine::Physics::PhysicsSystem::Instance().SetPaused(paused))
		return false;
	ScriptingSystem::Instance().SetPaused(paused);
	TerraEngine::Audio::AudioSystem::Instance().SetRuntimePlaybackPaused(paused);
	return true;
}

bool MainEditorSubsystem::StepPlayMode()
{
	if(!ScriptingSystem::Instance().IsRunning() || !ScriptingSystem::Instance().IsPaused())
		return false;
	auto& physics = TerraEngine::Physics::PhysicsSystem::Instance();
	if(!physics.RequestExplicitStep())
		return false;
	ScriptingSystem::Instance().StepExplicit(physics.FixedTimeStep(), 1);
	return true;
}


void MainEditorSubsystem::StopPlayMode()
{
	// Stop also cancels a requested Play that has not created runtime owners yet.
	m_PlayModeEntryPending = false;
	if(!RetireTerrainCopies()) return;
	++m_TerrainCopyProjectEpoch;
	if (!ScriptingSystem::Instance().IsRunning()
		&& !TerraEngine::Physics::PhysicsSystem::Instance().WorldHandle().IsValid()
		&& !m_HasPlayModeSceneSnapshot
		&& !m_GraphicsPlaySessionActive)
	{
		return;
	}

	if(auto terrainTools = GetWindow<TerrainWindow>())
		terrainTools->CancelDetachedPreview("Terrain preview cancelled when Play Mode stopped.");
	RetireGraphicsPlaySession();
	// Route every stop request through one helper so toolbar clicks and
	// Application.Quit() both restore the same cached pre-play scene snapshot.
	// Retire the running-world authority before physics and scene restoration can
	// reuse object slots.  The next edit-domain frame publishes a fresh tick-zero
	// pose instead of exposing a retained Play Mode root.
	TerraEngine::Locomotion::LocomotionSystem::Instance().RevokeAll();
	(void)TerraEngine::Animation::AnimationSystem::Instance()
		.NotifyLifecycleInvalidation(TerraEngine::Animation::AnimationLifecycleBoundary::PlayMode);
	// Stop and drain provider work before restoring or destroying authored
	// objects. Runtime body handles never survive across editor play sessions.
	TerraEngine::Physics::PhysicsSystem::Instance().StopWorld();
	TerraEngine::Audio::AudioSystem::Instance().SetRuntimePlaybackEnabled(false);
	ScriptingSystem::Instance().SetRunning(false);
	ScriptingSystem::Instance().SetPaused(false);
	TerraEngine::Navigation::NavigationSystem::Instance().RevokeAllOwners(
		TerraEngine::Navigation::NavigationReason::SceneReplaced);
	TerraEngine::Navigation::NavigationAgentSystem::Instance().RevokeAllAgents(
		TerraEngine::Navigation::NavigationReason::SceneReplaced);
	// Recreate component-owned playback at tick zero before the authored snapshot
	// returns. Edit Mode continues publishing that frozen reference palette, so
	// Stop cannot retain the last runtime deformation or expose raw skin vertices.
	TerraEngine::Animation::AnimationSystem::Instance()
		.SetAuthoredComponentPlaybackAdvancing(false);
	RestorePlayModeSceneState();
	// Restore the matching profile/settings revision after the scene
	// packet has published, so navigation authoring never observes mixed modes.
	if(m_NavigationAuthoringTransactions)
		m_NavigationAuthoringTransactions->ExitPlayMode();
}

#if defined(TERRAENGINE_APPLICATION_VALIDATION)
nlohmann::json MainEditorSubsystem::RunNavigationAgentPlayValidationFrame(nlohmann::json options)
{
	// EditorSystem calls this only from its protected post-frame work. The shared
	// validator therefore observes a completed real editor frame and must never
	// recursively enter Engine::Update from inside the scheduler callback.
	if(ctx == nullptr || ctx->engine == nullptr || ctx->projectManager == nullptr
		|| !ctx->projectManager->HasActiveProject())
		return {{"succeeded", false}, {"pending", false},
			{"failure", "Navigation validation requires an open editor project."}};
	if(!ctx->projectManager->GetReadinessState().simulationEssentialReady)
		return {{"succeeded", false}, {"pending", false},
			{"failure", "Navigation validation started before simulation-essential project content was published."}};

	try
	{
		const bool enteringPlayMode = !ScriptingSystem::Instance().IsRunning();
		// Installed navigation lanes are intentionally source-free, but their terrain
		// collision still comes from the ordinary TerrainWindow authoring service.
		// There is no user selection in the validation host, so synchronize the first
		// authored terrain once, before Play Mode captures the scene. This is test-host
		// setup matching interactive selection, not a general multi-terrain policy.
		if(enteringPlayMode) {
			auto terrainTools = GetWindow<TerrainWindow>();
			if(!terrainTools) return {{"succeeded", false}, {"pending", true}};
			std::optional<TerraEngine::UUID> terrainObjectId;
			ObjectManager::instance().forEachObjectWithComponents<TerrainComponent>(
				[&terrainObjectId](const Object& object, const TerrainComponent& terrain) {
					if(!terrainObjectId && terrain.visible && terrain.terrainAssetId != TerraEngine::EMPTY_UUID)
						terrainObjectId = ObjectManager::instance().getUUID(object);
				});
			if(terrainObjectId) {
				terrainTools->SynchronizeEditingSelection(terrainObjectId);
				// AssetDatabase reconciliation is asynchronous. Do not enter Play
				// Mode while the authored terrain GUID is still unregistered: the
				// normal terrain authoring window must first open its real persisted
				// root so StartPlayMode can queue its collision recipe.
				if(!terrainTools->IsEditingTargetSelected(terrainObjectId))
					return {{"succeeded", false}, {"pending", true}};
			}
		}
		if(enteringPlayMode && !StartPlayMode())
			return {{"succeeded", false}, {"pending", false},
				{"failure", "The normal editor Play Mode lifecycle could not start navigation validation."}};
		if(enteringPlayMode) {
			// StartPlayMode runs from this PostFrame callback, after Navigation and
			// rendering for the current edit frame have already completed. Defer the
			// first observation until the next PostFrame so the validator sees one
			// complete real Play Mode scheduler and presentation frame.
			return {{"succeeded", false}, {"pending", true}};
		}

		// The editor host always requires the renderer-backed proof. The shared
		// core obtains the evidence from RenderSystem, not from this input flag.
		options["executionMode"] = "editor-play";
		options["headlessCpuFallback"] = false;
		options["requireRenderedPresentation"] = true;
		return TerraEngine::Navigation::Validation::RunNavigationApplicationValidation(*ctx->engine, options);
	}
	catch(const std::exception& exception)
	{
		return {{"succeeded", false}, {"pending", false},
			{"failure", std::string("Navigation editor Play Mode validation failed: ") + exception.what()}};
	}
}

nlohmann::json MainEditorSubsystem::RunLocomotionPlayValidationFrame(nlohmann::json options)
{
	if(ctx == nullptr || ctx->engine == nullptr || ctx->projectManager == nullptr
		|| !ctx->projectManager->HasActiveProject())
		return {{"succeeded", false}, {"pending", false},
			{"failure", "Locomotion validation requires an open editor project."}};
	if(!ctx->projectManager->GetReadinessState().simulationEssentialReady)
		return {{"succeeded", false}, {"pending", true}};
	try {
		if(!m_LocomotionValidationSceneOpened) {
			const std::string scene = options.value("scenePath", std::string{});
			if(scene != "Scenes/Smoke.tescene" && scene != "Scenes/Semantic.tescene"
				&& scene != "Scenes/Startup.tescene")
				return {{"succeeded", false}, {"pending", false},
					{"failure", "Locomotion validation requires one exact generated fixture scene."}};
			// OpenScene uses ProjectManager's prepared scene transaction and leaves
			// its authored source unchanged. The next normal frame sees its contents.
			OpenScene(std::filesystem::path(scene));
			if(m_CurrentScenePath.generic_string() != scene)
				return {{"succeeded", false}, {"pending", false},
					{"failure", "The installed editor could not open the requested locomotion fixture scene."}};
			m_LocomotionValidationSceneOpened = true;
			return {{"succeeded", false}, {"pending", true}};
		}
		if(!ScriptingSystem::Instance().IsRunning()) {
			if(!StartPlayMode()) return {{"succeeded", false}, {"pending", false},
				{"failure", "The normal editor Play Mode lifecycle could not start locomotion validation."}};
			// The current PostFrame preceded Play Mode's first scheduled frame.
			return {{"succeeded", false}, {"pending", true}};
		}
		options["executionMode"] = "editor-play";
		return TerraEngine::Locomotion::Validation::RunLocomotionApplicationValidation(*ctx->engine, options);
	} catch(const std::exception& exception) {
		return {{"succeeded", false}, {"pending", false},
			{"failure", std::string("Editor locomotion validation failed: ") + exception.what()}};
	}
}
#endif

TerraEngine::Editor::Navigation::NavigationAuthoringTransactions*
MainEditorSubsystem::GetNavigationAuthoringTransactions() noexcept
{
	return m_NavigationAuthoringTransactions.get();
}

TerraEngine::Runtime::PhysicsInvariantReport MainEditorSubsystem::RunPhysicsExportInvariantFixture()
{
	// The installed editor executes the real serialized startup scene through
	// the same Engine scheduler and PhysicsSystem path as the export launcher.
	using namespace TerraEngine::Physics;
	TerraEngine::Runtime::PhysicsInvariantReport serializedReport;
	if (ctx == nullptr || ctx->engine == nullptr || ctx->projectManager == nullptr
		|| !ctx->projectManager->HasActiveProject()) {
		serializedReport.diagnostic = "The installed editor physics invariant run requires an already-open project.";
		return serializedReport;
	}

	try {
		const std::filesystem::path projectRoot = ctx->projectManager->GetProjectRoot();
		const std::filesystem::path settingsPath = projectRoot / "ProjectSettings" / "PhysicsSettings.json";
		const std::vector<std::uint8_t> settingsBytes = ResourceManager::Instance().ReadFileBytes(settingsPath);
		const nlohmann::json settingsJson = nlohmann::json::parse(settingsBytes.begin(), settingsBytes.end());
		PhysicsSettings settings = PhysicsSettings::Defaults();
		settings.schemaVersion = settingsJson.value("schemaVersion", settings.schemaVersion);
		if (!settingsJson.contains("gravity") || !settingsJson["gravity"].is_array() || settingsJson["gravity"].size() != 3U
			|| !settingsJson.contains("layers") || !settingsJson["layers"].is_array() || settingsJson["layers"].size() != settings.layers.size()) {
			serializedReport.diagnostic = "The serialized fixture PhysicsSettings.json is missing gravity or the complete layer table.";
			return serializedReport;
		}
		settings.gravity = {settingsJson["gravity"][0].get<float>(), settingsJson["gravity"][1].get<float>(), settingsJson["gravity"][2].get<float>()};
		settings.fixedTimeStep = settingsJson.value("fixedTimeStep", settings.fixedTimeStep);
		for (std::size_t index = 0U; index < settings.layers.size(); ++index) {
			const nlohmann::json& source = settingsJson["layers"][index];
			settings.layers[index].id = source.value("id", settings.layers[index].id);
			settings.layers[index].name = source.value("name", settings.layers[index].name);
			settings.layers[index].collisionMask = source.value("collisionMask", settings.layers[index].collisionMask);
			settings.layers[index].broadPhaseGroup = source.value("broadPhaseGroup", settings.layers[index].broadPhaseGroup);
			settings.layers[index].enabled = source.value("enabled", settings.layers[index].enabled);
		}
		if (!settings.Validate().accepted) {
			serializedReport.diagnostic = "The serialized fixture PhysicsSettings.json is invalid.";
			return serializedReport;
		}

		const std::filesystem::path cookedPath = projectRoot / "Build" / "Assets" / "Colliders" / "Startup.tepcoll";
		const std::vector<std::uint8_t> rawCooked = ResourceManager::Instance().ReadFileBytes(cookedPath);
		std::vector<std::byte> cookedBytes(rawCooked.size());
		if (!rawCooked.empty()) std::memcpy(cookedBytes.data(), rawCooked.data(), rawCooked.size());
		CookedColliderDiagnostics cookedDiagnostics;
		const std::optional<CookedColliderAsset> cooked = CookedColliderAsset::Deserialize(cookedBytes, cookedDiagnostics);
		if (!cooked) {
			serializedReport.diagnostic = "The serialized fixture could not load its installed cooked collider envelope.";
			return serializedReport;
		}
		ResourceManager::Instance().RegisterAssetPath(cooked->Envelope().assetId, cookedPath, AssetType::CookedCollider);

		// StartPlayMode reads and queues the durable project settings exactly once,
		// then applies them at its protected world-creation boundary. Prequeuing
		// here would occupy the single pending slot and reject normal Play entry.
		if (!StartPlayMode()) {
			serializedReport.diagnostic = "The serialized fixture could not start editor Play Mode with its project settings.";
			return serializedReport;
		}
		serializedReport = ctx->engine->RunPhysicsInvariantFixture();
		// The common runner stops provider work. This second stop is intentional:
		// it restores the editor's captured pre-play scene snapshot through the
		// normal lifecycle rather than manually clearing ObjectManager state.
		StopPlayMode();
		return serializedReport;
	}
	catch (const std::exception& exception) {
		serializedReport.diagnostic = std::string("Serialized editor physics fixture failed: ") + exception.what();
		StopPlayMode();
		return serializedReport;
	}

}

void MainEditorSubsystem::RefreshViewportTextures(VulkanContext& vulkan)
{
	VulkanContext::EditorHandles handles;
	vulkan.GetEditorHandles(handles);
	const auto progress = vulkan.GetEditorSubmissionProgress();
	const auto registerTexture = [&vulkan](void* imageView, void* sampler) -> void* {
		void* descriptor = nullptr;
		const auto result = TerraEngine::Editor::CheckedImGuiVulkanBridge::Execute(
			TerraEngine::Renderer::Vulkan::EditorUiFrameStage::RecordDrawData,
			[&]() {
				// AddTexture allocates and writes the editor descriptor pool. Join the
				// same renderer-state/queue boundary as ImGui font uploads so shutdown
				// or swapchain replacement cannot overlap this host-side mutation.
				vulkan.RunWithQueueAccess([&]() {
					// Dear ImGui 1.92.9 owns the linear/nearest sampler descriptor
					// separately, so custom texture registration now needs only the view.
					(void)sampler;
					const VkDescriptorSet set = ImGui_ImplVulkan_AddTexture(
						reinterpret_cast<VkImageView>(imageView),
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
					descriptor = reinterpret_cast<void*>(set);
				});
			});
		return result.success ? descriptor : nullptr;
	};
	if (!viewportTextures.Refresh(TerraEngine::Editor::ViewportTextureKind::Scene,
		handles.sceneImageView, handles.sceneSampler, handles.sceneImageGeneration,
		progress.lastSubmittedSerial, registerTexture)) {
		TERRAENGINE_LOG(LogLevel::Warning, "Scene viewport texture registration is pending; retaining the previous valid generation.");
	} else {
		vulkan.AcknowledgeViewportTextureGeneration(VulkanContext::ViewType::Scene,
			handles.sceneImageGeneration, progress.lastSubmittedSerial);
	}
	if (!viewportTextures.Refresh(TerraEngine::Editor::ViewportTextureKind::Game,
		handles.gameImageView, handles.gameSampler, handles.gameImageGeneration,
		progress.lastSubmittedSerial, registerTexture)) {
		TERRAENGINE_LOG(LogLevel::Warning, "Game viewport texture registration is pending; retaining the previous valid generation.");
	} else {
		vulkan.AcknowledgeViewportTextureGeneration(VulkanContext::ViewType::Game,
			handles.gameImageGeneration, progress.lastSubmittedSerial);
	}
	ReleaseCompletedViewportTextures(progress.completedSerial);
}

void MainEditorSubsystem::CaptureViewportDrawDataUses()
{
	viewportTextures.BeginDrawDataUsage();
	const ImDrawData* drawData = ImGui::GetDrawData();
	SceneViewTraceState::Event* trace = nullptr;
	VulkanContext* vulkan = nullptr;
	if (sceneViewTrace && sceneViewTrace->enabled)
	{
		sceneViewTrace->pending = {};
		sceneViewTrace->hasPending = true;
		trace = &sceneViewTrace->pending;
		trace->uiFrameId = static_cast<std::uint64_t>(std::max(0, ImGui::GetFrameCount()));
		if (const auto window = GetWindow<SceneViewWindow>()) trace->queuedPoseSequence = window->GetQueuedPoseSequence();
		if (auto* renderer = ctx && ctx->engine ? ctx->engine->GetSystem<RenderSystem>() : nullptr)
		{
			vulkan = dynamic_cast<VulkanContext*>(renderer->GetContext());
			if (const auto settings = renderer->ReadSceneViewGraphicsSettings())
			{
				trace->lifecycle = settings->lifecycle;
				trace->view = settings->view;
				trace->sceneOwnerRevision = settings->revision;
				trace->effectiveGraphicsRevision = settings->effective ? settings->effective->revision : 0;
				trace->requestedGraphicsRevision = settings->requested ? settings->requested->revision : trace->effectiveGraphicsRevision;
			}
		}
	}
	bool inspectViewportEvidence = trace != nullptr;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	// Test runs observe the ordinary docked Game image; they never insert a
	// draw or registers a substitute texture. Normal builds keep the old path.
	const auto* matrixRoot = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_ROOT");
	const auto* matrixNonce = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_RUN_NONCE");
	const auto* matrixHost = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_MATRIX_HOST_TYPE");
	const auto* sequenceHost = std::getenv("TERRAENGINE_GAME_VIEW_GRAPHICS_SEQUENCE_HOST_TYPE");
	const bool observeTestGame = (matrixRoot && *matrixRoot && matrixNonce && *matrixNonce
		&& matrixHost && std::strcmp(matrixHost, "EditorGameView") == 0)
		|| (TerraEngine::TestSupport::IsGameViewGraphicsReplayEnabled()
			&& sequenceHost && std::strcmp(sequenceHost, "EditorGameView") == 0);
	inspectViewportEvidence |= observeTestGame;
	if (observeTestGame && !vulkan)
		if (auto* renderer = ctx && ctx->engine ? ctx->engine->GetSystem<RenderSystem>() : nullptr)
			vulkan = dynamic_cast<VulkanContext*>(renderer->GetContext());
#endif
	if (drawData == nullptr) return;
	const float framebufferWidth = inspectViewportEvidence ? drawData->DisplaySize.x * drawData->FramebufferScale.x : 0.0f;
	const float framebufferHeight = inspectViewportEvidence ? drawData->DisplaySize.y * drawData->FramebufferScale.y : 0.0f;
	const bool usableFramebuffer = std::isfinite(framebufferWidth) && std::isfinite(framebufferHeight)
		&& framebufferWidth >= 1.0f && framebufferHeight >= 1.0f
		&& framebufferWidth < static_cast<float>(std::numeric_limits<std::uint32_t>::max())
		&& framebufferHeight < static_cast<float>(std::numeric_limits<std::uint32_t>::max());
	if (trace)
	{
		trace->drawDataInspected = true;
		if (usableFramebuffer)
		{
			trace->framebufferWidth = static_cast<std::uint32_t>(framebufferWidth);
			trace->framebufferHeight = static_cast<std::uint32_t>(framebufferHeight);
		}
	}
	// Preserve existing fence lifetime accounting for every descriptor mention.
	// Provenance additionally requires an actual ordinary, nonempty raster draw.
	for (int listIndex = 0; listIndex < drawData->CmdLists.Size; ++listIndex)
	{
		const ImDrawList* list = drawData->CmdLists[listIndex];
		for (const ImDrawCmd& command : list->CmdBuffer)
		{
			void* descriptor = reinterpret_cast<void*>(command.GetTexID());
			viewportTextures.MarkDrawDataUse(descriptor);
			if (!inspectViewportEvidence || !usableFramebuffer || command.ElemCount == 0 || command.UserCallback != nullptr) continue;
			std::array<float, 4> clip{
				(command.ClipRect.x - drawData->DisplayPos.x) * drawData->FramebufferScale.x,
				(command.ClipRect.y - drawData->DisplayPos.y) * drawData->FramebufferScale.y,
				(command.ClipRect.z - drawData->DisplayPos.x) * drawData->FramebufferScale.x,
				(command.ClipRect.w - drawData->DisplayPos.y) * drawData->FramebufferScale.y};
			if (!std::all_of(clip.begin(), clip.end(), [](float value) { return std::isfinite(value); })) continue;
			clip[0] = std::max(0.0f, clip[0]); clip[1] = std::max(0.0f, clip[1]);
			clip[2] = std::min(framebufferWidth, clip[2]); clip[3] = std::min(framebufferHeight, clip[3]);
			if (clip[2] - clip[0] < 1.0f || clip[3] - clip[1] < 1.0f) continue;
			const auto registration = viewportTextures.FindDescriptor(descriptor);
			if (!registration) continue;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
			if (observeTestGame && vulkan && registration->kind == TerraEngine::Editor::ViewportTextureKind::Game)
			{
				// This is the actual retained descriptor referenced by a nonempty,
				// unclipped UI command. Native code joins it to queue acceptance.
				vulkan->ObserveGameViewGraphicsEditorSample(registration->imageView, registration->resourceGeneration);
			}
#endif
			if (!trace || registration->kind != TerraEngine::Editor::ViewportTextureKind::Scene) continue;
			++trace->sceneCommandCount;
			auto found = std::find_if(trace->samples.begin(), trace->samples.begin() + trace->sampleCount,
				[descriptor](const auto& sample) { return sample.registration.descriptor == descriptor; });
			if (found == trace->samples.begin() + trace->sampleCount)
			{
				if (trace->sampleCount == trace->samples.size()) { ++trace->sampleOverflow; continue; }
				found = trace->samples.begin() + trace->sampleCount++;
				found->registration = *registration;
				found->clip = clip;
				// This callback already owns the renderer queue boundary. No Scene
				// writer can overtake this exact image-owner query before UI submit.
				if (vulkan) found->content = vulkan->GetSceneViewContentStamp(registration->imageView, registration->resourceGeneration);
			}
			else
			{
				found->clip[0] = std::min(found->clip[0], clip[0]); found->clip[1] = std::min(found->clip[1], clip[1]);
				found->clip[2] = std::max(found->clip[2], clip[2]); found->clip[3] = std::max(found->clip[3], clip[3]);
			}
			++found->commandCount;
			found->elementCount += command.ElemCount;
		}
	}
}

void MainEditorSubsystem::StartSceneViewPresentationTrace()
{
	if (!sceneViewTrace) sceneViewTrace = std::make_unique<SceneViewTraceState>();
	auto& trace = *sceneViewTrace;
	++trace.session;
	trace.enabled = true;
	trace.begin = trace.count = 0;
	trace.dropped = 0;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	trace.archivedRows = trace.archivedBytes = 0;
	trace.archiveOverflow = false;
#endif
	trace.hasPending = false;
	trace.lastWsiContents = {};
}

bool MainEditorSubsystem::IsSceneViewPresentationTraceEnabled() const noexcept
{
	return sceneViewTrace && sceneViewTrace->enabled;
}

void MainEditorSubsystem::StopSceneViewPresentationTrace()
{
	if (!sceneViewTrace) return;
	sceneViewTrace->enabled = false;
	sceneViewTrace->hasPending = false;
}

void MainEditorSubsystem::SettleSceneViewPresentationTrace(const TerraEngine::Renderer::Vulkan::EditorPresentResult& result)
{
	if (!sceneViewTrace || !sceneViewTrace->enabled) return;
	auto& trace = *sceneViewTrace;
	if (!trace.hasPending)
	{
		// Acquire/minimize/recording failures can skip the prepare callback.
		// Retain that attempt without inventing descriptor or sampled content.
		trace.pending = {};
		trace.pending.uiFrameId = static_cast<std::uint64_t>(std::max(0, ImGui::GetFrameCount()));
		if (const auto window = GetWindow<SceneViewWindow>()) trace.pending.queuedPoseSequence = window->GetQueuedPoseSequence();
	}
	auto& event = trace.pending;
	event.sequence = trace.nextSequence++;
	event.present = result;
	if (auto* renderer = ctx && ctx->engine ? ctx->engine->GetSystem<RenderSystem>() : nullptr)
		if (auto* vulkan = dynamic_cast<VulkanContext*>(renderer->GetContext()))
			event.completedUiSubmissionSerial = vulkan->GetEditorSubmissionProgress().completedSerial;
	for (std::uint32_t index = 0; index < event.sampleCount; ++index)
	{
		auto& sample = event.samples[index];
		if (!sample.content || result.submissionSerial == 0) continue;
		const auto& content = *sample.content;
		sample.repeatedContent = std::any_of(trace.lastWsiContents.begin(), trace.lastWsiContents.end(), [&](const auto& prior) {
			return prior && prior->rendererSessionGeneration == content.rendererSessionGeneration
				&& prior->targetGeneration == content.targetGeneration && prior->imageContentSerial == content.imageContentSerial
				&& prior->imageStage == content.imageStage;
		});
	}
	if (result.wsiEnqueued && result.submissionSerial != 0)
	{
		trace.lastWsiContents = {};
		for (std::uint32_t index = 0; index < event.sampleCount; ++index) trace.lastWsiContents[index] = event.samples[index].content;
	}
	if (trace.count == trace.events.size())
	{
		trace.begin = (trace.begin + 1) % trace.events.size();
		--trace.count;
		++trace.dropped;
	}
	trace.events[(trace.begin + trace.count) % trace.events.size()] = event;
	++trace.count;
	trace.hasPending = false;
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
	// RPC latency can exceed the ring's retention at high frame rates. Archive
	// the actual settled row, rather than trying to reconstruct an evicted use.
	// This explicit validation lane has bounded IO and never affects UI admission.
	const auto* archive = std::getenv("TERRAENGINE_WATER_SCENE_AA_UI_ARCHIVE");
	if (archive && std::string_view(archive) == "1" && TerraEngine::TestSupport::WaterNativeTrace::Enabled())
	{
		try
		{
			if (trace.archivedRows < 32768 && trace.archivedBytes < 128ULL * 1024 * 1024)
			{
				const auto page = ReadSceneViewPresentationTrace(event.sequence - 1, 1);
				if (!page["events"].empty())
				{
					const auto& row = page["events"][0];
					std::set<std::uint64_t> frames;
					for (std::uint32_t i = 0; i < event.sampleCount; ++i)
						if (event.samples[i].content && result.submissionSerial)
							frames.insert(event.samples[i].content->frameId);
					for (const auto frame : frames)
					{
						auto evidence = nlohmann::json{{"frame", std::to_string(frame)}, {"traceSession", std::to_string(trace.session)}, {"event", row}};
						const auto bytes = evidence.dump().size();
						if (trace.archivedRows == 32768 || trace.archivedBytes + bytes > 128ULL * 1024 * 1024)
						{
							trace.archivedRows = 32768;
							break;
						}
						++trace.archivedRows;
						trace.archivedBytes += bytes;
						TerraEngine::TestSupport::WaterNativeTrace::Observe("scene-ui-presentation", [&] { return evidence; });
					}
				}
			}
			if (!trace.archiveOverflow && (trace.archivedRows == 32768 || trace.archivedBytes >= 128ULL * 1024 * 1024))
			{
				trace.archiveOverflow = true;
				TerraEngine::TestSupport::WaterNativeTrace::Observe("scene-ui-archive-overflow", [&] {
					return nlohmann::json{{"traceSession", std::to_string(trace.session)}, {"rows", trace.archivedRows}, {"bytes", trace.archivedBytes}};
				});
			}
		}
		catch (...) { /* Missing evidence remains a failed join, never a fake use. */ }
	}
#endif
}

nlohmann::json MainEditorSubsystem::ReadSceneViewPresentationTrace(std::uint64_t afterSequence, std::uint32_t limit) const
{
	using namespace TerraEngine::Renderer;
	using namespace TerraEngine::Renderer::GraphicsSettings;
	const auto wide = [](std::uint64_t value) { return std::to_string(value); };
	const auto availableWide = [&wide](std::uint64_t value) -> nlohmann::json { return value ? nlohmann::json(wide(value)) : nlohmann::json(nullptr); };
	const auto lifecycleJson = [&wide](const GraphicsLifecycleStamp& stamp) -> nlohmann::json {
		return {{"projectGeneration", wide(stamp.projectGeneration)}, {"playSessionGeneration", wide(stamp.playSessionGeneration)},
			{"rendererSessionGeneration", wide(stamp.rendererSessionGeneration)}, {"backendResourceGeneration", wide(stamp.backendResourceGeneration)}};
	};
	const auto stageName = [](RenderCaptureImageStage stage) {
		switch (stage) {
		case RenderCaptureImageStage::Raw: return "raw";
		case RenderCaptureImageStage::Processed: return "processed";
		case RenderCaptureImageStage::Composited: return "composited";
		default: return "legacy";
		}
	};
	nlohmann::json result = {{"schemaVersion", 1}, {"affectedScope", "EditorSceneView"}, {"traceSession", "0"},
		{"enabled", false}, {"capacity", 1024}, {"sampleCapacity", 16}, {"droppedCount", "0"},
		{"oldestSequence", "0"}, {"latestSequence", "0"}, {"nextCursor", wide(afterSequence)},
		{"events", nlohmann::json::array()}, {"gpuTimings", nlohmann::json::array()}, {"readObservation", nullptr}};
	RenderSystem* renderer = ctx && ctx->engine ? ctx->engine->GetSystem<RenderSystem>() : nullptr;
	VulkanContext* vulkan = renderer ? dynamic_cast<VulkanContext*>(renderer->GetContext()) : nullptr;
	if (renderer)
	{
		nlohmann::json observation = {{"queuedPoseSequence", nullptr}, {"lifecycle", nullptr}, {"sceneOwnerRevision", nullptr}, {"effectiveGraphicsRevision", nullptr}};
		if (const auto window = GetWindow<SceneViewWindow>()) observation["queuedPoseSequence"] = wide(window->GetQueuedPoseSequence());
		if (const auto settings = renderer->ReadSceneViewGraphicsSettings())
		{
			observation["lifecycle"] = lifecycleJson(settings->lifecycle);
			observation["sceneOwnerRevision"] = wide(settings->revision);
			observation["effectiveGraphicsRevision"] = settings->effective ? availableWide(settings->effective->revision) : nlohmann::json(nullptr);
		}
		result["readObservation"] = std::move(observation);
	}
	if (sceneViewTrace)
	{
		const auto& trace = *sceneViewTrace;
		result["traceSession"] = wide(trace.session); result["enabled"] = trace.enabled; result["droppedCount"] = wide(trace.dropped);
		if (trace.count)
		{
			result["oldestSequence"] = wide(trace.events[trace.begin].sequence);
			result["latestSequence"] = wide(trace.events[(trace.begin + trace.count - 1) % trace.events.size()].sequence);
		}
		limit = std::clamp(limit, 1U, 1024U);
		for (std::size_t index = 0; index < trace.count && result["events"].size() < limit; ++index)
		{
			const auto& event = trace.events[(trace.begin + index) % trace.events.size()];
			if (event.sequence <= afterSequence) continue;
			const auto& present = event.present;
			nlohmann::json row = {{"eventSequence", wide(event.sequence)}, {"uiFrameId", wide(event.uiFrameId)},
				{"queuedPoseSequence", wide(event.queuedPoseSequence)}, {"sceneOwnerRevision", availableWide(event.sceneOwnerRevision)},
				{"effectiveGraphicsRevision", availableWide(event.effectiveGraphicsRevision)}, {"requestedGraphicsRevision", availableWide(event.requestedGraphicsRevision)},
				{"lifecycle", event.lifecycle ? lifecycleJson(*event.lifecycle) : nlohmann::json(nullptr)},
				{"view", nullptr},
				{"drawDataInspected", event.drawDataInspected}, {"sceneDrawCommandCount", event.sceneCommandCount}, {"sampleOverflow", event.sampleOverflow},
				{"framebufferWidth", event.framebufferWidth}, {"framebufferHeight", event.framebufferHeight},
				{"submissionSerial", availableWide(present.submissionSerial)}, {"presentSequence", availableWide(present.presentSequence)},
				{"queuePresentBeginQpc", availableWide(present.queuePresentBeginQpc)}, {"queuePresentEndQpc", availableWide(present.queuePresentEndQpc)},
				{"qpcFrequency", availableWide(present.qpcFrequency)}, {"completedUiSubmissionSerial", wide(event.completedUiSubmissionSerial)},
				{"outcome", static_cast<std::uint32_t>(present.outcome)}, {"stage", static_cast<std::uint32_t>(present.stage)}, {"nativeResult", present.nativeResult},
				{"presentAttempted", present.presentSequence != 0}, {"wsiEnqueued", present.wsiEnqueued},
				{"presentationDiscarded", present.submissionSerial != 0 && !present.wsiEnqueued}, {"acquiredImage", nullptr},
				{"windowProof", nullptr}, {"samples", nlohmann::json::array()}};
			if (event.view)
				row["view"] = {{"outputKind", static_cast<std::uint32_t>(event.view->outputKind)}, {"viewType", static_cast<std::uint32_t>(event.view->viewType)},
					{"outputId", event.view->outputId}, {"lifetimeGeneration", wide(event.view->lifetimeGeneration)}};
			if (present.acquiredImage)
				row["acquiredImage"] = {{"frameSlot", present.acquiredImage->frameSlot}, {"imageIndex", present.acquiredImage->imageIndex},
					{"presentationGeneration", wide(present.acquiredImage->presentationGeneration)}};
			if (present.windowHandle != 0)
				row["windowProof"] = {{"windowHandle", wide(present.windowHandle)}, {"monitorBefore", availableWide(present.monitorBefore)},
					{"monitorAfter", availableWide(present.monitorAfter)}, {"foregroundWindowBefore", availableWide(present.foregroundWindowBefore)},
					{"foregroundWindowAfter", availableWide(present.foregroundWindowAfter)}, {"windowVisibleBefore", present.windowVisibleBefore},
					{"windowVisibleAfter", present.windowVisibleAfter}};
			for (std::uint32_t sampleIndex = 0; sampleIndex < event.sampleCount; ++sampleIndex)
			{
				const auto& sample = event.samples[sampleIndex];
				const bool submitted = present.submissionSerial != 0;
				nlohmann::json use = {{"descriptorSessionIdentity", wide(sample.registration.sessionIdentity)},
					{"resourceGeneration", wide(sample.registration.resourceGeneration)}, {"commandCount", sample.commandCount},
					{"elementCount", wide(sample.elementCount)}, {"clipRectFramebuffer", sample.clip},
					{"submittedDescriptorUse", submitted}, {"sampledByAcceptedUiSubmit", submitted && sample.content.has_value()},
					{"content", nullptr}, {"repeatedContent", nullptr}, {"stalePose", nullptr}, {"staleGraphics", nullptr}, {"staleAaRevision", nullptr}};
				if (sample.content)
				{
					const auto& content = *sample.content;
					use["content"] = {{"frameId", wide(content.frameId)}, {"poseSequence", wide(content.poseSequence)},
						{"settingsRevision", wide(content.settingsRevision)}, {"sceneAaRevision", wide(content.sceneAaRevision)},
						{"targetGeneration", wide(content.targetGeneration)}, {"postProcessTargetGeneration", wide(content.postProcessTargetGeneration)},
						{"backendResourceGeneration", wide(content.backendResourceGeneration)}, {"rendererSessionGeneration", wide(content.rendererSessionGeneration)},
						{"projectGeneration", wide(content.projectGeneration)}, {"playSessionGeneration", wide(content.playSessionGeneration)},
						{"imageContentSerial", wide(content.imageContentSerial)}, {"viewLifetimeGeneration", wide(content.viewLifetimeGeneration)},
						{"viewType", content.viewType}, {"outputKind", content.outputKind}, {"outputId", content.outputId},
						{"internalWidth", content.internalWidth}, {"internalHeight", content.internalHeight},
						{"outputWidth", content.outputWidth}, {"outputHeight", content.outputHeight}, {"aaMode", content.aaMode}, {"imageStage", stageName(content.imageStage)}};
					if (submitted)
					{
						use["repeatedContent"] = sample.repeatedContent;
						if (event.queuedPoseSequence != 0) use["stalePose"] = content.poseSequence != event.queuedPoseSequence;
						if (event.effectiveGraphicsRevision != 0) use["staleGraphics"] = content.settingsRevision != event.effectiveGraphicsRevision;
						if (event.sceneOwnerRevision != 0) use["staleAaRevision"] = content.sceneAaRevision != event.sceneOwnerRevision;
					}
				}
				row["samples"].push_back(std::move(use));
			}
			result["events"].push_back(std::move(row)); result["nextCursor"] = wide(event.sequence);
		}
	}
	if (vulkan)
	{
		// Retain the query owner's exact identity. Only the native validator may
		// turn completed available timestamps into a numeric duration.
		for (const auto& sample : vulkan->GetCompletedPostProcessTimings())
		{
			if (sample.owner.view.outputKind != RenderOutputKind::SceneView || sample.owner.view.viewType != RenderViewType::Scene || sample.owner.view.outputId != 1U) continue;
			result["gpuTimings"].push_back({{"effectId", sample.effect.stableId}, {"passKind", static_cast<std::uint32_t>(sample.effect.passKind)},
				{"frameId", wide(sample.owner.frameId)}, {"settingsRevision", wide(sample.owner.settingsRevision)},
				{"lifecycle", lifecycleJson(sample.owner.lifecycle)}, {"outputKind", static_cast<std::uint32_t>(sample.owner.view.outputKind)},
				{"viewType", static_cast<std::uint32_t>(sample.owner.view.viewType)}, {"outputId", sample.owner.view.outputId},
				{"viewLifetimeGeneration", wide(sample.owner.view.lifetimeGeneration)}, {"targetGeneration", wide(sample.owner.targetGeneration)},
				{"commandSerial", wide(sample.owner.commandSerial)}, {"queryPoolGeneration", wide(sample.owner.queryPoolGeneration)},
				{"submitSerial", wide(sample.submitSerial)}, {"completionSerial", wide(sample.completionSerial)},
				{"availability", static_cast<std::uint32_t>(sample.availability)}, {"reason", static_cast<std::uint32_t>(sample.reason)},
				{"durationMilliseconds", HasMeasuredPostProcessGpuDuration(sample) ? nlohmann::json(*sample.durationMilliseconds) : nlohmann::json(nullptr)}});
		}
	}
	return result;
}

void MainEditorSubsystem::CommitViewportDrawDataUses(std::uint64_t submittedSerial)
{
	viewportTextures.CommitDrawDataUsage(submittedSerial);
}

void MainEditorSubsystem::AbandonViewportDrawDataUses()
{
	viewportTextures.AbandonDrawDataUsage();
}

void MainEditorSubsystem::ReleaseCompletedViewportTextures(std::uint64_t completedSerial)
{
	RenderSystem* renderSystem = ctx && ctx->engine ? ctx->engine->GetSystem<RenderSystem>() : nullptr;
	auto* vulkan = renderSystem ? dynamic_cast<VulkanContext*>(renderSystem->GetContext()) : nullptr;
	if (!vulkan) return;
	viewportTextures.ReleaseCompleted(completedSerial,
		[&](void* descriptor) { return vulkan->FreeEditorDescriptorSet(descriptor); });
}

void MainEditorSubsystem::ShutdownViewportTextures(bool deviceLost)
{
	if(deviceLost)
	{
		// A device-loss boundary invalidates visual preview assumptions. Keep the
		// committed terrain root intact and discard only the detached brush data.
		if(auto terrainTools = GetWindow<TerrainWindow>())
			terrainTools->CancelDetachedPreview("Terrain preview cancelled after renderer device loss.");
	}
	RenderSystem* renderSystem = ctx && ctx->engine ? ctx->engine->GetSystem<RenderSystem>() : nullptr;
	auto* vulkan = renderSystem ? dynamic_cast<VulkanContext*>(renderSystem->GetContext()) : nullptr;
	viewportTextures.Shutdown(deviceLost, vulkan
		? TerraEngine::Editor::ViewportTextureRegistry::ReleaseCallback(
			[&](void* descriptor) { return vulkan->FreeEditorDescriptorSet(descriptor); })
		: TerraEngine::Editor::ViewportTextureRegistry::ReleaseCallback{});
}


void MainEditorSubsystem::OnBackendReady() {
	if (!ctx || !ctx->engine) return;
	
	RenderSystem* renderSystem = ctx->engine->GetSystem<RenderSystem>();

	if (!renderSystem) return;

	RHIContext* rhi = renderSystem->GetContext();
	VulkanContext* vulkan = dynamic_cast<VulkanContext*>(rhi);

	if (!vulkan) return;

	RefreshViewportTextures(*vulkan);
}


void MainEditorSubsystem::Update(float deltaTime) {
	// Worker results are adopted only here on the protected editor owner. No
	// window/ECS pointer is captured by detached prefab or collision preparation.
	PollPrefabInstanceReset();
	if(m_PlayModeEntryPending) {
		if(!StartPlayMode()) m_PlayModeEntryPending = false;
	}
	// Future adoption and launch eligibility belong to this protected editor
	// boundary, never to a worker callback or a hidden panel's lifetime.
	if (ctx && ctx->exportController) ctx->exportController->Poll();
	if (auto buildProfiles = GetWindow<BuildProfilesWindow>()) buildProfiles->PollExportAtProtectedFrame();
	// Reconcile derived state against durable component membership before any
	// restore attempt. Removing the last TerrainComponent must retire the cached
	// render binding and every provider heightfield body for that asset.
	std::unordered_set<TerraEngine::UUID> liveTerrainAssets;
	ObjectManager::instance().forEachObjectWithComponents<TerrainComponent>(
		[&liveTerrainAssets](Object, TerrainComponent& terrain)
		{
			if(terrain.terrainAssetId != TerraEngine::EMPTY_UUID)
				liveTerrainAssets.insert(terrain.terrainAssetId);
		});
	for(const TerraEngine::UUID& removedAsset : observedTerrainComponentAssets)
	{
		if(liveTerrainAssets.contains(removedAsset)) continue;
		(void)TerraEngine::Renderer::Terrain::TerrainRenderProxyRegistry::Instance().Remove(removedAsset);
		(void)TerraEngine::Physics::PhysicsSystem::Instance().RemoveTerrainCollisions(removedAsset);
		if(auto terrainTools = GetWindow<TerrainWindow>())
			terrainTools->ReleaseSceneTerrain(removedAsset);
	}
	observedTerrainComponentAssets = std::move(liveTerrainAssets);
	// Component mutations can originate from the Inspector, undo/redo, scene
	// automation, or a loaded scene. Detect the durable state itself so every
	// producer gets the same renderer-derived proxy path and none must add a
	// generated MeshRenderComponent as an implementation detail.
	ObjectManager::instance().forEachObjectWithComponents<TerrainComponent>(
		[this](Object, TerrainComponent& terrain)
		{
			if(!terrain.visible || terrain.terrainAssetId == TerraEngine::EMPTY_UUID
				|| AssetDatabase::Instance().FindAssetByGuid(terrain.terrainAssetId) == nullptr)
			{
				return;
			}
			if(!TerraEngine::Renderer::Terrain::TerrainRenderProxyRegistry::Instance()
				.Resolve(terrain.terrainAssetId))
			{
				terrainProxyRestorePending = true;
			}
		});
	if(terrainProxyRestorePending)
	{
		bool durableTerrainRegistered = false;
		ObjectManager::instance().forEachObjectWithComponents<TerrainComponent>(
			[&durableTerrainRegistered](Object, TerrainComponent& terrain)
			{
				durableTerrainRegistered = durableTerrainRegistered
					|| (terrain.visible && terrain.terrainAssetId != TerraEngine::EMPTY_UUID
						&& AssetDatabase::Instance().FindAssetByGuid(terrain.terrainAssetId) != nullptr);
			});
		if(durableTerrainRegistered)
		{
			if(auto terrainTools = GetWindow<TerrainWindow>())
				terrainProxyRestorePending = !terrainTools->RestoreSceneTerrainProxy();
		}
	}
	// Keep the Scene View's selection priority synchronized with the detached
	// terrain stroke state. Merely selecting the terrain tool does not capture
	// input, preserving normal selection outside an active stroke.
	if (auto terrainTools = GetWindow<TerrainWindow>())
	{
		std::optional<TerraEngine::UUID> selectedTerrainObjectId;
		if(selectedEntity)
		{
			if(const std::optional<Object> object = ObjectManager::instance().getObject(*selectedEntity);
				object && ObjectManager::instance().GetComponent<TerrainComponent>(*object) != nullptr)
			{
				selectedTerrainObjectId = ObjectManager::instance().getUUID(*object);
			}
		}
		// Selection is the terrain-tool lifecycle. This update runs even when the
		// Inspector is hidden, so Scene View never depends on a button or window
		// being drawn before the selected terrain becomes editable.
		terrainTools->SynchronizeEditingSelection(selectedTerrainObjectId);
		if (auto sceneView = GetWindow<SceneViewWindow>())
		{
			sceneView->SetTerrainBrushCapture(terrainTools->IsBrushStrokeActive());
			if(const auto area = terrainTools->ConsumeDiagnosticLocateRequest())
			{
				TerraEngine::Scene::WorldPosition terrainOrigin{};
				if(selectedEntity)
				{
					if(const auto object = ObjectManager::instance().getObject(*selectedEntity);
						object && ObjectManager::instance().GetComponent<TerrainComponent>(*object))
					{
						if(const Transform* transform = ObjectManager::instance().GetComponent<Transform>(*object))
							terrainOrigin = transform->worldPose.position;
					}
				}
				bool overflowX = false, overflowZ = false, moduloOverflowX = false, moduloOverflowZ = false;
				const auto cellX = TerraEngine::Terrain::FloorDivideTerrainCoordinate(area->x, 256, overflowX);
				const auto cellZ = TerraEngine::Terrain::FloorDivideTerrainCoordinate(area->z, 256, overflowZ);
				const auto remainderX = TerraEngine::Terrain::FloorModuloTerrainCoordinate(area->x, 256, moduloOverflowX);
				const auto remainderZ = TerraEngine::Terrain::FloorModuloTerrainCoordinate(area->z, 256, moduloOverflowZ);
				if(!overflowX && !overflowZ && !moduloOverflowX && !moduloOverflowZ)
				{
					TerraEngine::Scene::WorldDelta delta;
					delta.cellDelta = {cellX, 0, cellZ};
					delta.offsetMetres = {static_cast<double>(remainderX * 256 + 128), 0.0,
						static_cast<double>(remainderZ * 256 + 128)};
					if(const auto focus = TerraEngine::Scene::ApplyWorldDelta(terrainOrigin, delta); focus.Succeeded())
						sceneView->FrameTerrainDiagnostic(focus.position);
				}
			}
		}
		// The profiler receives the same immutable value shown by residency UI.
		// Terrain stages own their clocks; this handoff never estimates timings.
		if(ctx != nullptr && ctx->editorProfiler)
			ctx->editorProfiler->PublishTerrainDiagnostics(terrainTools->DiagnosticSnapshot());
	}
	PublishCommittedEditorTransactionsToUndo();
	if(m_TerrainCopies) {
		// Workers publish owned prepared bundles. Registration, cleanup and typed
		// queue admission occur only in this declared protected editor workload.
		m_TerrainCopies->PollPrepared(m_TerrainCopyProjectEpoch);
		m_TerrainCopies->RetryCleanup(m_TerrainCopyProjectEpoch);
	}
	// Advance the scripting coordinator after asset watcher events have been
	// processed so queued C# rebuilds can start and completed async builds can
	// clear their in-flight state during the same editor frame.
	ScriptCompilationSubsystem::Instance().Update(deltaTime);

	// Physics authoring widgets publish value-only requests. This editor update is
	// the protected main-thread handoff: the physics scheduler consumes settings
	// from its one-item queue at the next PhysicsSnapshot boundary, while component
	// edits are rediscovered through the immutable authoring snapshot. No ImGui
	// callback is allowed to rebuild or touch the live provider world directly.
	if (auto projectSettings = GetWindow<ProjectSettingsWindow>())
	{
		const auto& request = projectSettings->GetPendingPhysicsSettingsRequestForTests();
		if (request && TerraEngine::Physics::PhysicsSystem::Instance().QueueSettingsUpdate(request->settings))
		{
			projectSettings->AcknowledgePhysicsSettingsRequest(request->requestSequence);
		}
	}
	if (auto inspector = GetWindow<InspectorWindow>())
	{
		const std::vector<InspectorWindow::PhysicsRebuildIntent> intents =
			inspector->DrainPhysicsRebuildIntentsForProtectedBoundary();
		if (!intents.empty())
		{
			// Capturing all affected component generations in PhysicsSnapshot makes
			// these stable IDs visible atomically; draining merely closes the editor
			// ownership boundary and prevents per-widget requests from accumulating.
			TERRAENGINE_LOG(LogLevel::Debug, "Queued " << intents.size()
				<< " physics authoring rebuild intent(s) for the protected snapshot boundary.");
		}
	}

	// Ensure UI system updates even when the game is not playing so we get live previews.

	if (!ScriptingSystem::Instance().IsRunning())
	{
		UISystem::Instance().Update(deltaTime);
	}

	PublishEditorStreamingNeeds();

	// A blocking script compile pauses editor-side interactions until the build
	// either reloads the new assembly or restores the previous working one.
	if (ScriptCompilationSubsystem::Instance().ShouldBlockEditorInteraction()) {
		return;
	}

	// Logic update

	if (ctx != nullptr)
	{
		std::optional<uint32_t> watchedObjectId;

		if (selectedEntity.has_value())
		{
			watchedObjectId = static_cast<uint32_t>(*selectedEntity);
		}

		ctx->scripting.hasWatchedObject = watchedObjectId.has_value();
		ctx->scripting.watchedObjectId = watchedObjectId.value_or(0);
		ScriptingSystem::Instance().UpdateInspectorWatch(watchedObjectId, ctx->scripting.selectionVersion);
	}

	// Process editor-wide hotkeys.

	if (ImGui::IsKeyDown(ImGuiKey_LeftCtrl) || ImGui::IsKeyDown(ImGuiKey_RightCtrl)) {
		if (ImGui::IsKeyPressed(ImGuiKey_S)) {
			if (m_IsPrefabEditingMode) {
				SaveOpenPrefab();
			} else {
				// The disk write and undo save point form one editor action. Recording
				// the state only after a successful write lets undo return to the exact
				// revision represented by the file on disk.
				if (SceneManager::Instance().SaveScene()) {
					std::string terrainSaveError;
					if(auto terrainTools = GetWindow<TerrainWindow>(); !terrainTools || terrainTools->SaveTerrain(terrainSaveError))
						UndoRedoSystem::Instance().SetSavePoint();
					else TERRAENGINE_LOG(LogLevel::Error, "Scene was saved but terrain root remains dirty: " << terrainSaveError);
				}
			}
		}

		if (ImGui::IsKeyPressed(ImGuiKey_Z)) {
			UndoRedoSystem::Instance().Undo();
		}
		// Traditional Windows redo shortcut (Ctrl+Y).

		if (ImGui::IsKeyPressed(ImGuiKey_Y)) {
			UndoRedoSystem::Instance().Redo();
		}
		

		if (ImGui::IsKeyPressed(ImGuiKey_B)) {
			if (ImGui::IsKeyDown(ImGuiKey_LeftShift) || ImGui::IsKeyDown(ImGuiKey_RightShift)) {
				if (auto win = GetWindow<BuildProfilesWindow>()) {
					win->SetVisible(true);
				}
			} else {

				if (auto win = GetWindow<BuildProfilesWindow>()) {
					win->SetVisible(true);
					win->StartExportAndRun();
				}
			}
		}
	}
}

nlohmann::json MainEditorSubsystem::RunTerrainLiveValidationFixture()
{
	if(ctx == nullptr || ctx->projectManager == nullptr)
		return {{"schemaVersion", 1}, {"succeeded", false}, {"failure", "The active project manager is unavailable."}};
	const auto terrainTools = GetWindow<TerrainWindow>();
	if(!terrainTools)
		return {{"schemaVersion", 1}, {"succeeded", false}, {"failure", "Terrain Tools is unavailable in the live editor workspace."}};
	const std::string suffix = TerraEngine::ToHexString(TerraEngine::GenerateUUID());
	const auto destination = ctx->projectManager->GetProjectRoot() / "Assets" / "TerrainLiveValidation" / ("Live-" + suffix + ".teterrain");
	nlohmann::json report = terrainTools->RunLiveValidationFixture(destination);
	if(report.value("succeeded", false))
	{
		// The explicit installed-editor fixture also exercises the real project-close
		// boundary after terrain edits have entered history. This catches lifetime
		// regressions where a window-owned terrain store is destroyed before the
		// history commands that release retained immutable blobs.
		CloseCurrentProject();
		const bool projectClosed = !ctx->projectManager->HasActiveProject();
		report["projectClosed"] = projectClosed;
		report["succeeded"] = projectClosed;
		if(!projectClosed) report["failure"] = "The live terrain fixture completed, but project close did not release the active project.";
	}
	return report;
}

std::vector<TerraEngine::Scheduling::FrameWorkloadDeclaration> MainEditorSubsystem::DeclareTerrainAuthoringWorkloads(float deltaTime)
{
	if(auto terrainTools = GetWindow<TerrainWindow>()) return terrainTools->DeclareAuthoringWorkloads(deltaTime);
	return {};
}

void MainEditorSubsystem::PublishEditorStreamingNeeds()
{
	// This publisher runs once per editor frame and only emits compact need
	// records. ResourceManager owns the synchronized mutation and expiry, so the
	// inspector, project browser, and prefab workflow do not need to duplicate
	// residency bookkeeping in their ImGui draw code.
	if (selectedEntity.has_value())
	{
		if (std::optional<Object> object = ObjectManager::instance().getObject(*selectedEntity))
		{
			PublishMeshRenderAssetNeeds(*object, TerraEngine::Resource::StreamingNeedType::EditorSelection, "editor selected object");
			PublishMeshRenderAssetNeeds(*object, TerraEngine::Resource::StreamingNeedType::InspectorPreview, "inspector selected object preview");
		}
	}

	if (selectedAsset.has_value())
	{
		const std::filesystem::path selectedPath = std::filesystem::absolute(*selectedAsset).lexically_normal();
		if (auto resolvedAsset = ResolveEditorAssetPath(selectedPath))
		{
			ResourceManager::Instance().MarkStreamingNeed(
				resolvedAsset->first,
				resolvedAsset->second,
				TerraEngine::Resource::StreamingNeedType::AssetPreview,
				0u,
				"project browser selected asset preview",
				70);
		}
		else if (selectedPath.extension() == ".teprefab")
		{
			PublishPrefabAssetPreviewNeeds(selectedPath);
		}
	}

	if (m_IsPrefabEditingMode)
	{
		ObjectManager::instance().forEachObjectWithComponents<MeshRenderComponent>([](Object object, MeshRenderComponent&) {
			PublishMeshRenderAssetNeeds(object, TerraEngine::Resource::StreamingNeedType::PrefabEditing, "open prefab editing session");
		});
	}
}


void MainEditorSubsystem::SetOnProjectClosedCallback(std::function<void()> callback) {
	onProjectClosed = callback;
}


void MainEditorSubsystem::SetSelectedEntity(std::optional<entt::entity> entity)
{
	selectedEntity = std::nullopt;
	selectedEntityUuids.clear();
	if (entity)
	{
		if (const std::optional<Object> object = ObjectManager::instance().getObject(*entity))
		{
			selectedEntity = entity;
			selectedEntityUuids.push_back(ObjectManager::instance().getUUID(*object));
		}
	}

	if (selectedEntity)
	{
		selectedAsset = std::nullopt;
		selectedPackageChildAsset = std::nullopt;
	}


	if (ctx != nullptr)
	{
		ctx->scripting.selectionVersion++;
		ctx->scripting.hasWatchedObject = selectedEntity.has_value();
		ctx->scripting.watchedObjectId = selectedEntity.has_value() ? static_cast<std::uint32_t>(*selectedEntity) : 0;
	}
}

bool MainEditorSubsystem::CreateIndependentTerrainCopy(entt::entity entity, std::string& outError)
{
	try {
		ObjectManager& objects = ObjectManager::instance();
		const TerrainComponent* terrain = objects.getRegistry().try_get<TerrainComponent>(entity);
		const std::optional<Object> object = objects.getObject(entity);
		if(!m_TerrainCopies || !ctx || !ctx->projectManager->HasActiveProject()
			|| !terrain || !object || terrain->terrainAssetId == TerraEngine::EMPTY_UUID) {
			outError = "Select a registered terrain instance in an active project.";
			return false;
		}
		const AssetMetadata* source = AssetDatabase::Instance().FindAssetByGuid(terrain->terrainAssetId);
		if(!source || source->importerName != "TerrainImporter") {
			outError = "The selected terrain asset is not available in the Asset Database.";
			return false;
		}
		TerraEngine::Editor::Terrain::TerrainCopyCapture capture;
		capture.projectEpoch = m_TerrainCopyProjectEpoch;
		capture.selectedObjectId = objects.getUUID(*object);
		capture.sourceAssetId = terrain->terrainAssetId;
		capture.assetRoot = std::filesystem::absolute(AssetDatabase::Instance().GetAssetRoot()).lexically_normal();
		capture.sourceDescriptorPath = (capture.assetRoot / source->sourcePath).lexically_normal();
		// Staging stays outside Assets so the watcher cannot import incomplete work.
		capture.privateStagingRoot = capture.assetRoot.parent_path() / ".terrain-copy-staging";
		capture.sourceRootHash = ReadTerrainCopyRootHash(capture.sourceDescriptorPath);
		capture.descriptorBytes = ReadTerrainCopyMetadata(capture.sourceDescriptorPath, 1024U * 1024U);
		TerraEngine::Scene::TransactionalMutationBuilder observation(
			"terrain-copy-observation", TerraEngine::Scene::TransactionOrigin::Editor, "Terrain Independent Copy");
		observation.ObserveScene(objects).ObserveObject(objects, capture.selectedObjectId);
		capture.observedReadSet = observation.Build().readSet;
		const auto selectedObjectId = capture.selectedObjectId;
		auto submission = m_TerrainCopies->Begin(std::move(capture));
		if(submission.operationId != TerraEngine::EMPTY_UUID) {
			m_TerrainCopyAdmissions[m_TerrainCopyAdmissionNext] = {selectedObjectId, submission.operationId};
			m_TerrainCopyAdmissionNext = (m_TerrainCopyAdmissionNext + 1U) % m_TerrainCopyAdmissions.size();
			m_TerrainCopyAdmissionCount = std::min(m_TerrainCopyAdmissionCount + 1U, m_TerrainCopyAdmissions.size());
		}
		outError = std::move(submission.message);
		return submission.accepted;
	} catch(const std::exception& error) {
		outError = std::string("Independent terrain copy could not start: ") + error.what();
		return false;
	}
}

std::string MainEditorSubsystem::GetIndependentTerrainCopyStatus(entt::entity entity) const
{
	if(!m_TerrainCopies) return {};
	const auto object = ObjectManager::instance().getObject(entity);
	if(!object) return {};
	const auto objectId = ObjectManager::instance().getUUID(*object);
	const auto statuses = m_TerrainCopies->SnapshotStatus();
	for(std::size_t index = 0U; index < m_TerrainCopyAdmissionCount; ++index) {
		const auto& admission = m_TerrainCopyAdmissions[(m_TerrainCopyAdmissionNext + m_TerrainCopyAdmissions.size() - 1U - index) % m_TerrainCopyAdmissions.size()];
		if(admission.first != objectId) continue;
		for(const auto& status : statuses) if(status.operationId == admission.second) return status.diagnostic;
		return {};
	}
	return {};
}
std::vector<entt::entity> MainEditorSubsystem::GetSelectedEntities() const
{
	std::vector<entt::entity> entities;
	entities.reserve(selectedEntityUuids.size());
	for (const TerraEngine::UUID objectId : selectedEntityUuids)
	{
		if (const std::optional<Object> object = ObjectManager::instance().getObject(objectId))
		{
			entities.push_back(object->EntityId());
		}
	}
	return entities;
}

std::optional<entt::entity> MainEditorSubsystem::GetSelectedEntity() const
{
	if (selectedEntityUuids.empty()) return std::nullopt;
	if (const std::optional<Object> object = ObjectManager::instance().getObject(selectedEntityUuids.back()))
	{
		return object->EntityId();
	}
	return std::nullopt;
}

bool MainEditorSubsystem::IsEntitySelected(entt::entity entity) const
{
	const std::optional<Object> object = ObjectManager::instance().getObject(entity);
	if (!object)
	{
		return false;
	}
	const TerraEngine::UUID objectId = ObjectManager::instance().getUUID(*object);
	return std::find(selectedEntityUuids.begin(), selectedEntityUuids.end(), objectId) != selectedEntityUuids.end();
}

void MainEditorSubsystem::SetSelectedEntities(const std::vector<entt::entity>& entities)
{
	TerraEngine::Editor::StableEditorSelection selection = TerraEngine::Editor::BuildStableEditorSelection(entities);
	selectedEntityUuids = std::move(selection.objectIds);
	selectedEntity = selection.primaryEntity;
	if (selectedEntity)
	{
		selectedAsset = std::nullopt;
		selectedPackageChildAsset = std::nullopt;
	}
	if (ctx != nullptr)
	{
		ctx->scripting.selectionVersion++;
		ctx->scripting.hasWatchedObject = selectedEntity.has_value();
		ctx->scripting.watchedObjectId = selectedEntity ? static_cast<std::uint32_t>(*selectedEntity) : 0U;
	}
}

void MainEditorSubsystem::ToggleSelectedEntity(entt::entity entity)
{
	std::vector<entt::entity> entities = GetSelectedEntities();
	const auto existing = std::find(entities.begin(), entities.end(), entity);
	if (existing == entities.end())
	{
		entities.push_back(entity);
	}
	else
	{
		entities.erase(existing);
	}
	SetSelectedEntities(entities);
}

void MainEditorSubsystem::PublishCommittedEditorTransactionsToUndo()
{
	try {
		m_EditorReceiptBatch.Publish(
			[] { return TerraEngine::Scene::SceneMutationQueue::Instance().DrainCompletedEditorTransactions(); },
			[this](const TerraEngine::Scene::EditorTransactionCompletion& completion) {
				// Every provisional asset settles before any fallible history work.
				// The retained batch retries a thrown consumer without another drain.
				if(m_TerrainCopies) (void)m_TerrainCopies->HandleTransactionResult(completion.result);
			},
			[this](const TerraEngine::Scene::EditorTransactionCompletion& completion) {
				const auto& transaction = completion.transaction;
				const auto& result = completion.result;
				UndoRedoSystem& history = UndoRedoSystem::Instance();
				if(history.CompleteDeferredReplay(result)) return;
				if(result.status == TerraEngine::Scene::TransactionStatus::Committed) {
					// A callback may throw after history publication. On retry, a
					// matching top ID proves this receipt already created its entry.
					if(history.GetUndoHistoryId() != transaction.id)
						(void)history.RecordCommittedTransaction(transaction, result);
				} else {
					TERRAENGINE_LOG(LogLevel::Warning, "Editor transaction '" << result.transactionId
						<< "' was rejected; no undo history entry was created.");
				}
				// The same terminal receipt settles Water's detached edits and
				// selection after the history owner records the actual commit.
				if (auto hierarchy = GetWindow<HierarchyWindow>())
					hierarchy->ObserveWaterAuthoringCompletion(completion);
				if (auto inspector = GetWindow<InspectorWindow>())
					inspector->ObserveWaterAuthoringCompletion(completion);
				if (auto scene = GetWindow<SceneViewWindow>())
					scene->ObserveWaterAuthoringCompletion(completion);
			});
	} catch(const std::exception& error) {
		TERRAENGINE_LOG(LogLevel::Error, "Editor receipts remain owned for retry: " << error.what());
	} catch(...) {
		TERRAENGINE_LOG(LogLevel::Error, "Editor receipts remain owned after an unexpected consumer failure.");
	}
}

void MainEditorSubsystem::SetSelectedAsset(std::optional<std::filesystem::path> asset)
{
	selectedAsset = asset;
	selectedPackageChildAsset = std::nullopt;

	if (asset)
	{
		selectedEntity = std::nullopt;
		selectedEntityUuids.clear();
	}


	if (ctx != nullptr)
	{
		ctx->scripting.selectionVersion++;
		ctx->scripting.hasWatchedObject = false;
		ctx->scripting.watchedObjectId = 0;
	}
}

bool MainEditorSubsystem::OpenAnimationAssetEditor(const std::filesystem::path& path)
{
	const std::string extension = path.extension().string();
	const char* title = nullptr;
	if(extension == ".teskel") title = "Skeleton Editor";
	else if(extension == ".teanim") title = "Animation Clip Editor";
	else if(extension == ".teanimctrl") title = "Animation Controller";
	else if(extension == ".teretarget") title = "Retarget Editor";
	else if(extension == ".temotiondb") title = "Motion Database";
	else if(extension == ".teragdoll") title = "Ragdoll Editor";
	else if(extension == ".teanimmask") {
		// Masks currently use the selected-asset inspector; there is no standalone
		// mask window to reveal. Selection still performs a complete Open action.
		SetSelectedAsset(std::filesystem::absolute(path));
		return true;
	}
	else return false;

	SetSelectedAsset(std::filesystem::absolute(path));
	for(const std::shared_ptr<EditorWindow>& window : m_Windows) {
		if(window && window->GetTitle() == title) {
			window->SetVisible(true);
			return true;
		}
	}
	return false;
}

bool MainEditorSubsystem::RebuildAssetFromInspector(const std::filesystem::path& path, std::string* outError) {
	const std::filesystem::path absolutePath = std::filesystem::absolute(path);
	if (!std::filesystem::exists(absolutePath)) {
		if (outError != nullptr) {
			*outError = "Source asset does not exist.";
		}
		return false;
	}

	// Reuse the asset database import boundary so Inspector-triggered rebuilds
	// follow the same atomic compile, sidecar, ResourceManager, and renderer
	// reload behavior as Project Browser and file-watcher imports.
	AssetDatabase::Instance().ImportAssetWithProgress(absolutePath, true);
	return true;
}

// MainEditorSubsystem::SetSelectedPackageChildAsset records a read-only generated child selection from a model package.
void MainEditorSubsystem::SetSelectedPackageChildAsset(std::optional<SelectedPackageChildAsset> asset)
{
	selectedPackageChildAsset = asset;
	selectedAsset = asset ? std::optional<std::filesystem::path>(asset->packagePath) : std::nullopt;

	if (asset)
	{
		selectedEntity = std::nullopt;
		selectedEntityUuids.clear();
	}


	if (ctx != nullptr)
	{
		ctx->scripting.selectionVersion++;
		ctx->scripting.hasWatchedObject = false;
		ctx->scripting.watchedObjectId = 0;
	}
}


bool MainEditorSubsystem::IsInspectorValueDragging() const {
	auto inspector = const_cast<MainEditorSubsystem*>(this)->GetWindow<InspectorWindow>();
	if (inspector) return inspector->IsInspectorValueDragging();
	return false;
}


bool MainEditorSubsystem::TryGetGameViewRenderStats(RenderStatsSnapshot& outStats) const {
	if (!ctx || !ctx->engine) {
		return false;
	}

	RenderSystem* renderSystem = ctx->engine->GetSystem<RenderSystem>();

	if (!renderSystem) {
		return false;
	}

	outStats = renderSystem->GetLatestRenderStats(RenderViewType::Game);
	return outStats.valid;
}

void MainEditorSubsystem::OpenProjectSettings(TerraEngine::Editor::ProjectSettings::ProjectSettingsCategoryId categoryId)
{
	if (auto projectSettings = GetWindow<ProjectSettingsWindow>())
	{
		projectSettings->OpenToCategory(categoryId);
	}
}

void MainEditorSubsystem::OpenPreferences(TerraEngine::Editor::Preferences::PreferencesCategoryId categoryId)
{
	if (auto preferences = GetWindow<PreferencesWindow>())
	{
		preferences->OpenToCategory(categoryId);
	}
}

void MainEditorSubsystem::DrawProjectHubWindows()
{
	// Preferences owns only user/editor state, so it is safe to draw without an
	// active project. Do not iterate every registered editor window here because
	// most of them read project, scene, asset, or renderer-owned workspace data.
	if (auto preferences = GetWindow<PreferencesWindow>())
	{
		preferences->Draw();
	}
}


void MainEditorSubsystem::DrawUI() {
	EditorMainDrawStageBatch mainDrawStages;
	EnsurePrefabObjectsLoadedForEditor();

	// Check for resize/recreation of offscreen resources
	if (ctx && ctx->engine) {
		RenderSystem* renderSystem = ctx->engine->GetSystem<RenderSystem>();
		if (renderSystem) {
			// Asset-style prefab editing is an isolated authoring mode, not a
			// gameplay preview. Suppressing the next Game View render avoids a
			// hidden/blank offscreen pass while Scene View remains responsive.
			renderSystem->SetGameViewSuppressed(IsAssetPrefabEditingMode());
			VulkanContext* vulkan = dynamic_cast<VulkanContext*>(renderSystem->GetContext());

			if (vulkan) {
				mainDrawStages.Measure("Editor.MainDraw.ViewportTextures", [&]() {
					RefreshViewportTextures(*vulkan);
				});
			}
		}
	}

	// Setup Dockspace
	static ImGuiDockNodeFlags dockspace_flags = ImGuiDockNodeFlags_None;
	ImGuiWindowFlags window_flags = ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;
	
	ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->Pos);
	ImGui::SetNextWindowSize(viewport->Size);
	ImGui::SetNextWindowViewport(viewport->ID);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
	window_flags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::Begin("TerraEngine DockSpace", nullptr, window_flags);
	ImGui::PopStyleVar();
	ImGui::PopStyleVar(2);

	DrawMainMenuBar();

	// Show shader rejections even when the Inspector has a different asset open.
	mainDrawStages.Measure("Editor.MainDraw.ShaderInterfaceAlerts", [&]() {
		DrawShaderInterfaceAlerts();
	});

	// Toolbar
	{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 2));
		ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing, ImVec2(0, 0));

		const float availWidth = ImGui::GetContentRegionAvail().x;
		const float buttonSize = 20.0f;
		const float buttonSpacing = ImGui::GetStyle().ItemSpacing.x;
		const float totalWidth = (buttonSize * 3.0f) + (buttonSpacing * 2.0f);
		ImGui::SetCursorPosX(std::max(0.0f, (availWidth - totalWidth) * 0.5f));

		const bool isRunning = ScriptingSystem::Instance().IsRunning();
		const bool isPaused = ScriptingSystem::Instance().IsPaused();


		if (DrawPlayModeToolbarIconButton(
			"play_mode_play_stop",
			(isRunning || m_PlayModeEntryPending) ? PlayModeToolbarIcon::Stop : PlayModeToolbarIcon::Play,
			isRunning || m_PlayModeEntryPending,
			m_PlayModeEntryPending ? "Cancel Play preparation" : (isRunning ? "Stop" : "Play"),
			buttonSize)) {
			if (!isRunning && !m_PlayModeEntryPending) {
				if (!StartPlayMode()) {
					TERRAENGINE_LOG(LogLevel::Error, "Play Mode did not start because the Jolt 5.6 physics world could not be created.");
				}
			} else {
				StopPlayMode();
			}
		}
		ImGui::SameLine();

		if (DrawPlayModeToolbarIconButton(
			"play_mode_pause",
			PlayModeToolbarIcon::Pause,
			isPaused,
			isPaused ? "Resume" : "Pause",
			buttonSize)) {
			(void)SetPlayModePaused(!isPaused);
		}
		ImGui::SameLine();


		if (DrawPlayModeToolbarIconButton("play_mode_next", PlayModeToolbarIcon::Next, false, "Next", buttonSize)) {
			(void)StepPlayMode();
		}

		ImGui::PopStyleVar(2);
	}

	ImGuiID dockspace_id = ImGui::GetID("MyDockSpace");
	ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), dockspace_flags);

	if (m_IsPrefabEditingMode && !m_PrefabObjectsLoadedForEditor)
	{
		// Runtime rendering keeps the scene snapshot loaded after each frame in
		// scene-context prefab mode. Reload the isolated prefab snapshot before
		// editor UI windows read hierarchy/inspector state so those windows do
		// not flicker between scene objects and prefab objects.
		EnsurePrefabObjectsLoadedForEditor();
	}


	for (auto& win : m_Windows) {
		const bool drawSceneViewInSceneContext = ShouldSceneViewUseSceneContextForPrefabEdit()
			&& std::dynamic_pointer_cast<SceneViewWindow>(win) != nullptr
			&& m_PrefabObjectsLoadedForEditor;
		if (drawSceneViewInSceneContext)
		{
			// Scene-context prefab editing should look like Unity's in-context
			// mode: Scene View uses the real scene snapshot, while the hierarchy
			// and inspector keep editing the isolated prefab data.
			CaptureCurrentPrefabEditingState();
			LoadPrefabReturnSceneSnapshotIntoObjectManager(true);
			m_PrefabObjectsLoadedForEditor = false;
			{
				TERRAENGINE_PROFILE_TASK_SCOPE("EditorWindow::Draw", TerraEngine::Profiling::ProfilerModuleId::CpuEngine, win->GetTitle().c_str());
				mainDrawStages.Measure(EditorWindowDrawStageName(win->GetTitle()), [&]() {
					win->Draw();
				});
			}
			EnsurePrefabObjectsLoadedForEditor();
		}
		else
		{
			if (m_IsPrefabEditingMode && !m_PrefabObjectsLoadedForEditor)
			{
				EnsurePrefabObjectsLoadedForEditor();
			}
			TERRAENGINE_PROFILE_TASK_SCOPE("EditorWindow::Draw", TerraEngine::Profiling::ProfilerModuleId::CpuEngine, win->GetTitle().c_str());
			mainDrawStages.Measure(EditorWindowDrawStageName(win->GetTitle()), [&]() {
				win->Draw();
			});
		}
	}
	DrawSaveConfirmationModal();
	DrawImportCloseConfirmationModal();
	DrawScriptCompilationModal();


	if (showDemoWindow) ImGui::ShowDemoWindow(&showDemoWindow);

	ImGui::End();
	RestoreSceneObjectsForRuntimeDuringPrefabEdit();
}


void MainEditorSubsystem::DrawShaderInterfaceAlerts()
{
	std::string message;
	std::size_t count = 0;
	{
		std::lock_guard lock(m_ShaderInterfaceAlertMutex);
		if (m_ShaderInterfaceAlerts.empty()) return;
		message = m_ShaderInterfaceAlerts.front();
		count = m_ShaderInterfaceAlerts.size();
	}

	// Draw on the UI thread without holding the worker queue lock. Keep the
	// message visible until acknowledged, even when a last valid shader renders.
	ImGui::Indent();
	ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.43f, 1.0f), "Shader update rejected");
	ImGui::SameLine();
	if (ImGui::SmallButton("Dismiss##ShaderInterfaceAlert")) {
		std::lock_guard lock(m_ShaderInterfaceAlertMutex);
		m_ShaderInterfaceAlerts.pop_front();
	}
	if (count > 1) {
		ImGui::SameLine();
		ImGui::TextDisabled("%zu more", count - 1);
	}
	ImGui::PushTextWrapPos(0.0f);
	ImGui::TextUnformatted(message.c_str());
	ImGui::PopTextWrapPos();
	ImGui::Unindent();
	ImGui::Separator();
}

void MainEditorSubsystem::DrawMainMenuBar() {
	if (ImGui::BeginMenuBar()) {
		if (ImGui::BeginMenu("File")) {

			if (ImGui::MenuItem("Save Scene", "Ctrl+S")) {
				const bool saved = m_IsPrefabEditingMode ? SaveOpenPrefab() : SceneManager::Instance().SaveScene(m_CurrentScenePath);
				if (saved && !m_IsPrefabEditingMode) {
					UndoRedoSystem::Instance().SetSavePoint();
				}
			}
			ImGui::Separator();

			if (ImGui::MenuItem("Build Profiles...", "Ctrl+Shift+B")) {

				if (auto win = GetWindow<BuildProfilesWindow>()) {
					win->SetVisible(true);
				}
			}

			if (ImGui::MenuItem("Build and Run", "Ctrl+B")) {

				if (auto win = GetWindow<BuildProfilesWindow>()) {
					win->SetVisible(true);
					win->StartExportAndRun();
				}
			}
			ImGui::Separator();

			if (ImGui::MenuItem("Close Project")) {
				RequestCloseProject();
			}

			if (ImGui::MenuItem("Exit")) {
				RequestExit();
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Edit")) {
			// Context-aware menu enabling ensures users know when history is 
			// available or exhausted.

			if (ImGui::MenuItem("Undo", "Ctrl+Z", false, UndoRedoSystem::Instance().CanUndo())) {
				UndoRedoSystem::Instance().Undo();
			}

			if (ImGui::MenuItem("Redo", "Ctrl+Y", false, UndoRedoSystem::Instance().CanRedo())) {
				UndoRedoSystem::Instance().Redo();
			}
			ImGui::Separator();
			// Project Settings lives under Edit because it changes persistent
			// project configuration rather than opening another transient tool.
			if (ImGui::MenuItem(TerraEngine::Editor::ProjectSettings::kProjectSettingsMenuLabel.data())) {
				OpenProjectSettings();
			}
			// Preferences also lives under Edit, but it changes editor-wide user
			// defaults rather than project/runtime configuration.
			if (ImGui::MenuItem(TerraEngine::Editor::Preferences::kPreferencesMenuLabel.data())) {
				OpenPreferences();
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("View")) {
			ImGui::MenuItem("ImGui Demo", nullptr, &showDemoWindow);
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Scripting")) {
			// Keep script actions reachable from the menu, but leave build status
			// text out of the chrome so attaching scripts stays drag-and-drop only.

			if (ImGui::MenuItem("Open Workspace")) {
				ScriptCompilationSubsystem::Instance().OpenWorkspace();
			}

			if (ImGui::MenuItem("Regenerate Workspace")) {
				ScriptCompilationSubsystem::Instance().RegenerateWorkspace();
			}

			if (ImGui::MenuItem("Rebuild Scripts")) {
				ScriptCompilationSubsystem::Instance().RequestBuild(ScriptBuildReason::ManualRefresh);
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu("Windows")) {
			// Categories and nesting come entirely from each window's declared
			// menu path. This renderer contains no list of category names.
			const std::vector<WindowMenuNode> nativeMenuTree = BuildWindowMenuTree(m_Windows);
			DrawWindowMenuNodes(nativeMenuTree);
			
			if (!nativeMenuTree.empty()) {
				ImGui::Separator();
			}

			EditorSystem* editorSystem = nullptr;

			if (ctx && ctx->engine) {
				editorSystem = dynamic_cast<EditorSystem*>(ctx->engine->GetEditorSystem());
			}
			

			if (editorSystem) {
				editorSystem->DrawWindowMenu();
			}
			
			ImGui::EndMenu();
		}
		ImGui::EndMenuBar();
	}
}


void MainEditorSubsystem::RequestOpenScene(const std::filesystem::path& path) {
	const bool terrainDirty = [&]() { if(auto terrainTools = GetWindow<TerrainWindow>()) return terrainTools->IsTerrainDirty(); return false; }();
	if (SceneManager::Instance().IsActiveSceneDirty() || terrainDirty || (m_IsPrefabEditingMode && m_PrefabEditingDirty)) {
		m_PendingAction = PendingAction::OpenScene;
		m_PendingScenePath = path;
		m_ShowSaveConfirmation = true;
	} else {
		OpenScene(path);
	}
}


void MainEditorSubsystem::RequestCloseProject() {
	if (AssetDatabase::Instance().IsCompiling()) {
		m_PendingAction = PendingAction::CloseProject;
		m_ShowImportCloseConfirmation = true;
		return;
	}
	const bool terrainDirty = [&]() { if(auto terrainTools = GetWindow<TerrainWindow>()) return terrainTools->IsTerrainDirty(); return false; }();
	if (SceneManager::Instance().IsActiveSceneDirty() || terrainDirty || (m_IsPrefabEditingMode && m_PrefabEditingDirty)) {
		m_PendingAction = PendingAction::CloseProject;
		m_ShowSaveConfirmation = true;
	} else {
		CloseCurrentProject();
	}
}


void MainEditorSubsystem::RequestExit() {
	if (AssetDatabase::Instance().IsCompiling()) {
		m_PendingAction = PendingAction::Exit;
		m_ShowImportCloseConfirmation = true;
		return;
	}
	const bool terrainDirty = [&]() { if(auto terrainTools = GetWindow<TerrainWindow>()) return terrainTools->IsTerrainDirty(); return false; }();
	if (SceneManager::Instance().IsActiveSceneDirty() || terrainDirty || (m_IsPrefabEditingMode && m_PrefabEditingDirty)) {
		m_PendingAction = PendingAction::Exit;
		m_ShowSaveConfirmation = true;
	} else {
		ExitEditor();
	}
}

void MainEditorSubsystem::ExitEditor() {
	// Settle recoverable terrain ownership before leaving the event loop.
	// Shutdown saves the live workspace and drains its owners without opening the hub.
	if (ctx && ctx->engine && RetireTerrainCopies()) ctx->engine->SignalShutdown();
}


void MainEditorSubsystem::ExecutePendingAction() {
	switch (m_PendingAction) {
		case PendingAction::OpenScene:
			OpenScene(m_PendingScenePath);
			break;
		case PendingAction::CloseProject:
			CloseCurrentProject();
			break;
		case PendingAction::Exit:
			ExitEditor();
			break;
		default:
			break;
	}
	m_PendingAction = PendingAction::None;
	m_PendingScenePath.clear();
}


void MainEditorSubsystem::DrawSaveConfirmationModal() {
	if (m_ShowSaveConfirmation) {
		ImGui::OpenPopup("Save Changes?");
		m_ShowSaveConfirmation = false;
	}


	if (ImGui::BeginPopupModal("Save Changes?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		ImGui::Text("There are unsaved changes to the current scene, terrain, or prefab.\nDo you want to save them?");
		ImGui::Separator();


		if (ImGui::Button("Yes", ImVec2(120, 0))) {
			// A failed save must keep this modal and the live document available.
			// Closing unconditionally here would discard the edits we failed to save.
			bool authoringSaved = true;
			if (m_IsPrefabEditingMode) {
				authoringSaved = SaveOpenPrefab();
				if (authoringSaved) ClosePrefabMode();
				// Closing prefab mode restores the document whose current dirty
				// state must be checked; the prefab's dirty state describes another owner.
				if (authoringSaved && SceneManager::Instance().IsActiveSceneDirty())
					authoringSaved = SceneManager::Instance().SaveScene(m_CurrentScenePath);
			} else {
				authoringSaved = SceneManager::Instance().SaveScene();
			}
			if (authoringSaved) {
				authoringSaved = !SceneManager::Instance().IsActiveSceneDirty();
				// Terrain has its own dirty owner and must save even when the
				// restored scene needed no write. Failure keeps the action paused.
				std::string terrainSaveError;
				if(auto terrainTools = GetWindow<TerrainWindow>(); terrainTools && !terrainTools->SaveTerrain(terrainSaveError)) {
					authoringSaved = false;
					TERRAENGINE_LOG(LogLevel::Error, "Terrain save failed while closing project: " << terrainSaveError);
				}
				if(authoringSaved) UndoRedoSystem::Instance().SetSavePoint();
			}
			if(authoringSaved) {
				ExecutePendingAction();
				ImGui::CloseCurrentPopup();
			} else {
				TERRAENGINE_LOG(LogLevel::Error, "Save did not complete for the current authored state; the pending close/open action remains paused.");
			}
		}
		ImGui::SetItemDefaultFocus();
		ImGui::SameLine();

		if (ImGui::Button("No", ImVec2(120, 0))) {
			if (m_IsPrefabEditingMode) {
				m_PrefabEditingDirty = false;
			}
			ExecutePendingAction();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();

		if (ImGui::Button("Cancel", ImVec2(120, 0))) {
			m_PendingAction = PendingAction::None;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}

void MainEditorSubsystem::DrawImportCloseConfirmationModal() {
	if (m_ShowImportCloseConfirmation) {
		ImGui::OpenPopup("Import In Progress");
		m_ShowImportCloseConfirmation = false;
	}

	if (ImGui::BeginPopupModal("Import In Progress", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		const size_t jobCount = AssetDatabase::Instance().GetCompileJobsCount();
		ImGui::TextWrapped("Asset import is still running (%zu job%s). Closing now will cancel active imports and remove partial imported assets from the project.",
			jobCount,
			jobCount == 1u ? "" : "s");
		ImGui::Separator();

		if (ImGui::Button("Continue Closing", ImVec2(150, 0))) {
			AssetDatabase::Instance().RequestCancelAllImports(true);
			ImGui::CloseCurrentPopup();
			// Capture every owner here; the shared production policy decides which
			// existing branch runs before any pending close or exit is executed.
			const bool terrainDirty = [&]() { if(auto terrainTools = GetWindow<TerrainWindow>()) return terrainTools->IsTerrainDirty(); return false; }();
			if (TerraEngine::Editor::EvaluateImportClosePolicy(SceneManager::Instance().IsActiveSceneDirty(),
				terrainDirty, m_IsPrefabEditingMode, m_PrefabEditingDirty) == TerraEngine::Editor::EditorCloseDecision::SaveConfirmation) {
				m_ShowSaveConfirmation = true;
			} else {
				ExecutePendingAction();
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel", ImVec2(120, 0))) {
			m_PendingAction = PendingAction::None;
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}


void MainEditorSubsystem::DrawScriptCompilationModal() {
	const ScriptCompilationSubsystem& scriptCompilation = ScriptCompilationSubsystem::Instance();
	const ScriptCompilationStatus& scriptStatus = scriptCompilation.GetStatus();
	const bool isCompilingScripts = scriptCompilation.IsBusy();


	if (isCompilingScripts) {
		ImGui::OpenPopup("Compiling C# Scripts");
	}

	ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

	if (ImGui::BeginPopupModal("Compiling C# Scripts", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove)) {

		if (!isCompilingScripts) {
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			return;
		}

		ImGui::TextWrapped("TerraEngine paused gameplay script execution while Assembly-CSharp recompiles.");
		ImGui::Spacing();
		ImGui::TextUnformatted(scriptStatus.lastSummary.c_str());
		ImGui::Spacing();
		ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.2f, 0.6f, 0.8f, 1.0f));
		const char* progressLabel = scriptStatus.state == ScriptCoordinatorState::Reloading ? "Reloading..." : "Compiling...";
		// Use a negative fraction animated by ImGui time to render an
		// indeterminate progress bar while the build runs in the background.
		ImGui::ProgressBar(-1.0f * static_cast<float>(ImGui::GetTime()), ImVec2(360.0f, 0.0f), progressLabel);
		ImGui::PopStyleColor();
		ImGui::EndPopup();
	}
}


bool MainEditorSubsystem::CloseCurrentProject() {
	m_PlayModeEntryPending = false;
	m_PrefabResetRequest.reset();
	if(!RetireTerrainCopies()) return false;
	++m_TerrainCopyProjectEpoch;
	m_TerrainCopyAdmissionCount = m_TerrainCopyAdmissionNext = 0U;
	RetireGraphicsPlaySession();
	if (ctx && ctx->exportController) ctx->exportController->StopAndDrain();
	if (ctx && ctx->editorMcpBridge) ctx->editorMcpBridge->PumpExportJobsAtProtectedFrame();
	ScriptCompilationSubsystem::Instance().StopAdmissionsAndDrain();
	// Scene loaders may still read project resources. Settle their physical work
	// before resource admission closes or outgoing caches are released.
	SceneManager::Instance().PrepareShutdown();
	ResourceManager::Instance().StopAdmissionsAndDrain();
	// History commands are project-scoped and may retain references to stores and
	// queues owned by editor windows. Destroy every command while those owners are
	// still alive so command destructors can safely release retained resources.
	UndoRedoSystem::Instance().Clear();

	if(auto terrainTools = GetWindow<TerrainWindow>())
	{
		terrainTools->CancelDetachedPreview("Terrain preview cancelled while closing the project.");
		// TerrainWindow caches generated mesh/material UUIDs independently of the
		// component. Discard them before ResourceManager clears those resources so
		// reopening this asset cannot publish a stale, non-resident binding.
		terrainTools->ReleaseProjectTerrainState();
	}
	terrainProxyRestorePending = false;
	observedTerrainComponentAssets.clear();
	// Invalidate profiler worker results before resource teardown starts. A slow
	// capture read/write may finish later, but its old project epoch is already
	// unable to restore document or window state into the next project.
	if (ctx && ctx->editorProfiler) {
		ctx->editorProfiler->BeginProjectClose();
	}
	// Tear down provider state before scene unload and ObjectManager clearing.
	// A project switch can preserve the process-wide AnimationSystem singleton.
	// Advance the scene identity first so old authority and presentation roots are
	// not available while the outgoing scene is being released.
	TerraEngine::Locomotion::LocomotionSystem::Instance().RevokeAll();
	(void)TerraEngine::Animation::AnimationSystem::Instance()
		.NotifyLifecycleInvalidation(TerraEngine::Animation::AnimationLifecycleBoundary::Scene);
	TerraEngine::Physics::PhysicsSystem::Instance().StopWorld();
	ScriptingSystem::Instance().SetRunning(false);
	TerraEngine::Animation::AnimationSystem::Instance()
		.SetAuthoredComponentPlaybackEnabled(false);
	ScriptingSystem::SetScriptingDiagnosticsRequested(false);
	TerraEngine::Scheduling::SetEcsGraphFrameDiagnosticsRequested(false);
	ClearPlayModeSceneState();
	ScriptCompilationSubsystem::Instance().OnProjectClosed();
	m_IsPrefabEditingMode = false;
	m_PrefabEditingDirty = false;
	m_HasPrefabReturnSceneSnapshot = false;
	m_PrefabReturnSceneSnapshotJson.clear();
	m_PrefabReturnSelectedEntityUuid.reset();
	m_PrefabReturnGameViewCameras.clear();
	m_PrefabEditingPath.clear();
	m_PrefabObjectsLoadedForEditor = false;
	m_PrefabEditOpenedFromSceneObject = false;
	m_PrefabEditingObjectSnapshotJson.clear();
	m_PrefabEditingSelectedEntityUuid.reset();

	// Clear Scene
	SceneManager::Instance().UnloadAll();
	
	// Clear Objects
	ObjectManager::instance().clear();

	// Clear Resources
	ResourceManager::Instance().ClearCaches();
	{
		// Clear notices after the outgoing project's resource workers retire.
		std::lock_guard lock(m_ShaderInterfaceAlertMutex);
		m_ShaderInterfaceAlerts.clear();
	}
	// The outgoing project no longer owns physical work. Reopen a fresh hub
	// request session for editor defaults without reviving its old tokens.
	ResourceManager::Instance().BeginRequestSession();
	SceneManager::Instance().BeginLoadSession();
	ResourceManager::Instance().LoadDefaultResources();
	
	// Clear Renderer Resources
	// This ensures GPU resources are flushed and binding indices are reset.
	if (ctx && ctx->engine) {
		RenderSystem* renderSystem = ctx->engine->GetSystem<RenderSystem>();
		if (renderSystem) {
			renderSystem->Clear();
		}
	}

	// Clear Selection
	selectedEntity = std::nullopt;
	selectedEntityUuids.clear();
	selectedAsset = std::nullopt;
	if (ctx != nullptr)
	{
		ctx->scripting.selectionVersion++;
		ctx->scripting.hasWatchedObject = false;
		ctx->scripting.watchedObjectId = 0;
		ScriptingSystem::Instance().UpdateInspectorWatch(std::nullopt, ctx->scripting.selectionVersion);
	}
	

	if (onProjectClosed) onProjectClosed();

	// Close Project

	if (ctx && ctx->projectManager) {
		ctx->projectManager->CloseProject();
	}
	return true;
}
