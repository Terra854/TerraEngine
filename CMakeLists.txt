cmake_minimum_required(VERSION 3.24)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
project(TerraEngine LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Linux links several vendored static libraries into the TerraEngine shared
# object. Position-independent code is required for that link step, so enable it
# before any third-party targets are declared.
if(UNIX AND NOT APPLE)
	set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

include(CTest)
include(cmake/TerraEngineCorrectnessTools.cmake)
terraengine_validate_correctness_tools()

# Configure-time guard: centralize platform names so native, managed, and
# install rules all agree about the host layout they are producing.
if(WIN32)
	set(TERRAENGINE_HOST_OS "Windows")
	set(TERRAENGINE_DOTNET_RID "win-x64")
	set(TERRAENGINE_DOTNET_FALLBACK_OS "win")
	set(TERRAENGINE_DOTNET_TARGET_OS "win")
	set(TERRAENGINE_EXECUTABLE_SUFFIX ".exe")
	set(TERRAENGINE_SHARED_LIBRARY_SUFFIX ".dll")
elseif(UNIX AND NOT APPLE)
	set(TERRAENGINE_HOST_OS "Linux")
	set(TERRAENGINE_DOTNET_RID "linux-x64")
	set(TERRAENGINE_DOTNET_FALLBACK_OS "linux")
	set(TERRAENGINE_DOTNET_TARGET_OS "linux")
	set(TERRAENGINE_EXECUTABLE_SUFFIX "")
	set(TERRAENGINE_SHARED_LIBRARY_SUFFIX ".so")
else()
	message(FATAL_ERROR "TerraEngine currently supports Windows and Linux hosts only.")
endif()

set(TERRAENGINE_MANAGED_RUNTIME_LIBRARY "Assembly-CSharp${TERRAENGINE_SHARED_LIBRARY_SUFFIX}")
set(TERRAENGINE_ENGINE_RUNTIME_LIBRARY "$<TARGET_FILE_NAME:TerraEngine-Engine>")
set(TERRAENGINE_LOCAL_RPATH "\$ORIGIN")

string(REPLACE "\\" "/" TERRAENGINE_NORMALIZED_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")
# Configure-time guard: select platform or option behavior before generating build files.
if(TERRAENGINE_NORMALIZED_INSTALL_PREFIX MATCHES [[/External/[^/]+/install/?$]])
	# Older build trees inherited a dependency-specific install prefix. Reset it
	# so regenerated caches no longer carry obsolete third-party paths forward.
	set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/install" CACHE PATH "Install prefix" FORCE)
endif()

# Animation sources live beneath dedicated domain folders. CONFIGURE_DEPENDS
# keeps those reviewed repository paths registered without requiring every
# capability addition to modify this central build file. The additional
# name-based patterns cover integration files such as AnimatorComponent while
# leaving unrelated engine and editor sources explicitly listed below.
file(GLOB_RECURSE TERRAENGINE_ANIMATION_ENGINE_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Animation/*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/*Animation*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/*Animator*.cpp"
)
file(GLOB_RECURSE TERRAENGINE_ANIMATION_ENGINE_HEADERS CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Animation/*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Animation/*.hpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/*Animation*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/*Animation*.hpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/*Animator*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/*Animator*.hpp"
)
list(REMOVE_DUPLICATES TERRAENGINE_ANIMATION_ENGINE_SOURCES)
# Locomotion's animation adapter is already linked once through its private
# runtime library; the broad integration glob must not compile it a second time.
list(FILTER TERRAENGINE_ANIMATION_ENGINE_SOURCES EXCLUDE REGEX "/Locomotion/")
list(REMOVE_DUPLICATES TERRAENGINE_ANIMATION_ENGINE_HEADERS)

file(GLOB_RECURSE TERRAENGINE_ANIMATION_SHADER_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Animation/*"
)
file(GLOB_RECURSE TERRAENGINE_VIRTUAL_GEOMETRY_SHADER_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/*"
)
file(GLOB_RECURSE TERRAENGINE_ANIMATION_EDITOR_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/*.hpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/*Animation*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/*Animation*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/*Animation*.hpp"
)
# Several animation-domain windows and their motion-database compiler use the
# asset type in their filename rather than the word "Animation". Keep this
# explicit list beside the animation glob so production editor registration and
# the linked implementations cannot drift.
list(APPEND TERRAENGINE_ANIMATION_EDITOR_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/MotionDatabaseCompiler.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/MotionDatabaseCompiler.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SkeletonEditorWindow.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SkeletonEditorWindow.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RetargetEditorWindow.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RetargetEditorWindow.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/MotionDatabaseWindow.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/MotionDatabaseWindow.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/MotionDatabaseAuthoringHost.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/MotionDatabaseAuthoringHost.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RagdollEditorWindow.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RagdollEditorWindow.h"
)
file(GLOB_RECURSE TERRAENGINE_ANIMATION_ASSET_COMPILER_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/*Animation*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/*Animation*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/*Animation*.hpp"
)
# MotionDatabaseCompiler follows the asset's domain name instead of the older
# *Animation* filename convention, so list it explicitly for compiler targets.
list(APPEND TERRAENGINE_ANIMATION_ASSET_COMPILER_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/MotionDatabaseCompiler.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/MotionDatabaseCompiler.h"
)
list(REMOVE_DUPLICATES TERRAENGINE_ANIMATION_EDITOR_SOURCES)
list(REMOVE_DUPLICATES TERRAENGINE_ANIMATION_ASSET_COMPILER_SOURCES)

# Virtual-geometry asset-cooking modules are shared by the standalone mesh compiler,
# model-package compiler, editor, and editor tests. A configure-dependent glob
# keeps those four targets on the same deterministic codec/DAG implementation
# as later phases add narrowly named VirtualGeometry modules.
file(GLOB TERRAENGINE_VIRTUAL_GEOMETRY_ASSET_COMPILER_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometry*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometry*.h"
)

file(GLOB_RECURSE TERRAENGINE_ANIMATION_MANAGED_CORE_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Managed/Source/Animation/*.cs"
)
# Navigation's gameplay facade is engine supplied. Keep its managed files in
# the CMake source dependency graph so a clean publish cannot silently omit a
# new ABI mirror while native navigation continues to build.
file(GLOB_RECURSE TERRAENGINE_NAVIGATION_MANAGED_CORE_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Managed/Source/Navigation/*.cs"
)
file(GLOB_RECURSE TERRAENGINE_ANIMATION_MANAGED_EDITOR_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Editor/Managed/TerraEngine.Editor/Source/Animation/*.cs"
)
if(BUILD_TESTING)
	# Validation runners belong to the test surface and must not leak into a
	# production-only project configuration.
	file(GLOB_RECURSE TERRAENGINE_ANIMATION_TOOL_SOURCES CONFIGURE_DEPENDS
		"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Animation/*"
	)
endif()

# Virtual geometry owns a dedicated backend-neutral renderer module plus typed
# streaming/publication files. CONFIGURE_DEPENDS keeps later milestone files in
# the reviewed feature directories visible to the engine target automatically.
file(GLOB_RECURSE TERRAENGINE_VIRTUAL_GEOMETRY_ENGINE_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer/VirtualGeometry/*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Resource/VirtualGeometry*.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer/RHI/Vulkan/VulkanVirtualGeometry*.cpp"
)
file(GLOB_RECURSE TERRAENGINE_VIRTUAL_GEOMETRY_ENGINE_HEADERS CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer/VirtualGeometry/*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer/VirtualGeometry/*.hpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Resource/VirtualGeometry*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Resource/VirtualGeometry*.hpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer/RHI/Vulkan/VulkanVirtualGeometry*.h"
)

# Terrain foundation sources are explicit and existence-guarded so the build
# remains valid while the staged implementation tasks add their files.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/TerraEngineTerrain.cmake)

# Navigation files stay in their provider-neutral engine domain. This
# configure-dependent discovery starts empty during dependency setup and picks
# up reviewed navigation sources as their paired implementation tasks land.
file(GLOB_RECURSE TERRAENGINE_NAVIGATION_ENGINE_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/*.cpp"
)
file(GLOB_RECURSE TERRAENGINE_NAVIGATION_ENGINE_HEADERS CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/*.h"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/*.hpp"
)
# Keep the production scene bridge explicit even though the broader navigation
# glob discovers it as well. A missing bridge source must fail configuration
# instead of silently leaving ordinary scene navigation unlinked.
set(TERRAENGINE_NAVIGATION_INTEGRATION_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/Integration/NavigationProfileResolver.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/Integration/NavigationSceneBootstrap.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/Integration/NavigationRuntimeSceneCapture.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/Dynamic/NavigationRebuildPipeline.cpp"
)
foreach(TERRAENGINE_NAVIGATION_INTEGRATION_SOURCE IN LISTS TERRAENGINE_NAVIGATION_INTEGRATION_SOURCES)
	if(NOT EXISTS "${TERRAENGINE_NAVIGATION_INTEGRATION_SOURCE}")
		message(FATAL_ERROR "Required navigation integration source is missing: ${TERRAENGINE_NAVIGATION_INTEGRATION_SOURCE}")
	endif()
endforeach()
list(APPEND TERRAENGINE_NAVIGATION_ENGINE_SOURCES ${TERRAENGINE_NAVIGATION_INTEGRATION_SOURCES})
list(REMOVE_DUPLICATES TERRAENGINE_NAVIGATION_ENGINE_SOURCES)

# These integration-heavy translation units instantiate large EnTT/STL helper
# surfaces. Keep them behind the same private static-runtime boundary used by
# Physics so Windows auto-export sees only their deliberate TERRAENGINE_API
# contract instead of exceeding LINK's 65,535 import-library member limit.
set(TERRAENGINE_NAVIGATION_RUNTIME_SOURCES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/NavigationSystem.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/Agents/NavigationAgentSystem.cpp"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Navigation/Integration/NavigationSceneBootstrap.cpp"
)
list(REMOVE_ITEM TERRAENGINE_NAVIGATION_ENGINE_SOURCES ${TERRAENGINE_NAVIGATION_RUNTIME_SOURCES})

set(ENGINE_SOURCES
	Engine/Core/MainEngine.cpp
	Engine/Core/FatalErrorReport.cpp
	Engine/Core/Timer.cpp
	Engine/Core/Memory/MemoryStrategy.cpp
	Engine/Core/Memory/ReusableArenaResource.cpp
	Engine/Core/Scheduling/ComponentAccess.cpp
	Engine/Core/Scheduling/EcsQueryTaskGraph.cpp
	Engine/Core/Scheduling/FrameWorkload.cpp
	Engine/Core/Scheduling/JobGraph.cpp
	Engine/Core/Scheduling/SystemScheduler.cpp
	Engine/Core/Scheduling/WorkerSafety.cpp
	Engine/Core/Logger/Logger.cpp
	Engine/Core/Object/Component.cpp
	Engine/Core/Object/ActiveMembership.cpp
	Engine/Core/Object/Object.cpp
	Engine/Core/Object/ObjectManager.cpp
	Engine/Core/Object/ComponentRegistry.cpp
	Engine/Components/Physics/RigidBodyComponent.cpp
	Engine/Components/Physics/ColliderSetComponent.cpp
	Engine/Components/Physics/ConstraintSetComponent.cpp
	Engine/Components/Physics/CharacterControllerComponent.cpp
	Engine/Resource/ResourceManager.cpp
	Engine/Resource/PostProcessProfile.cpp
	Engine/Resource/PostProcessEffectAsset.cpp
	Engine/Resource/ResourceManagerNavigation.cpp
	Engine/Resource/MaterialRuntimeContract.cpp
	Engine/Resource/ResourceResidency.cpp
	Engine/Resource/ResourceStreaming.cpp
	Engine/Resource/ResourceManagerMaterial.cpp
	Engine/Resource/ResourceManagerMesh.cpp
	Engine/Resource/ResourceManagerShader.cpp
	Engine/Resource/ResourceManagerShaderCollection.cpp
	Engine/Resource/ResourceManagerTexture.cpp
	Engine/Runtime/BootSummary.cpp
	# Shared bounded artifact inspection agrees across editor and runtime gates.
	Engine/Runtime/ArtifactValidation.cpp
	Engine/Runtime/ExportStartupCoordinator.cpp
	Engine/Scene/SceneGraphRuntime.cpp
	Engine/Scene/WorldCoordinate.cpp
	Engine/Scene/WorldRegion.cpp
	Engine/Scene/WorldSpatialSystem.cpp
	Engine/Scene/WorldStreamingSystem.cpp
	Engine/Scene/SceneChangePacket.cpp
	Engine/Scene/HierarchySnapshot.cpp
	Engine/Scene/RuntimeLayout.cpp
	Engine/Scene/PrefabComposition.cpp
	Engine/Scene/SceneMutationQueue.cpp
	Engine/Scene/TransactionalMutation.cpp
	Engine/Scene/DerivedSceneCache.cpp
	Engine/Scene/BulkScenePublication.cpp
	Engine/Physics/PhysicsTypes.cpp
	Engine/Physics/PhysicsSettings.cpp
	Engine/Physics/PhysicsCommands.cpp
	Engine/Physics/PhysicsQueries.cpp
	Engine/Physics/PhysicsEvents.cpp
	Engine/Physics/PhysicsTransactions.cpp
	Engine/Physics/PhysicsWorld.cpp
	Engine/Physics/PhysicsAuthoringSnapshot.cpp
	Engine/Physics/PhysicsAuthoringGeneration.cpp
	Engine/Physics/PhysicsPreparationPlan.cpp
	Engine/Physics/IncrementalBodyStateStore.cpp
	Engine/Physics/TransformPublicationPacket.cpp
	Engine/Physics/PhysicsDiagnostics.cpp
	Engine/Audio/AudioAuthoringSnapshot.cpp
	Engine/Audio/AudioPreparationPlan.cpp
	Engine/Audio/AudioSpatialRenderer.cpp
	Engine/Audio/AudioDiagnostics.cpp
	Engine/Audio/AudioSystem.cpp
	Engine/Audio/AudioCommands.cpp
	Engine/Audio/AudioMixConfiguration.cpp
	Engine/Audio/Backend/AudioBackendRegistry.cpp
	Engine/Audio/Assets/AudioClipAsset.cpp
	Engine/Audio/AudioComponentCapture.cpp
	Engine/Physics/Assets/PhysicsAssetChangeJournal.cpp
	Engine/Physics/Assets/PhysicsMaterial.cpp
	Engine/Physics/Assets/ColliderRecipe.cpp
	Engine/Physics/Assets/CookedColliderAsset.cpp
	Engine/Scene/SceneManager.cpp
	Engine/Scene/Serializer.cpp
	Engine/Scene/PostProcessVolumeComponent.cpp
	Engine/Components/WaterBodyComponent.cpp
	Engine/Components/WaterInteractionComponent.cpp
	Engine/Components/WaterSourceComponent.cpp
	Engine/Water/WaterBoundary.cpp
	Engine/Water/WaterDisturbance.cpp
	Engine/Water/WaterDisturbanceMeshTopology.cpp
	Engine/Water/WaterPoolBoundary.cpp
	Engine/Water/WaterPoolResourcePreparation.cpp
	Engine/Water/WaterPresets.cpp
	Engine/Water/WaterOutdoorBoundary.cpp
	Engine/Water/WaterOutdoorPreparation.cpp
	Engine/Water/WaterOceanBoundary.cpp
	Engine/Water/WaterShoreDepth.cpp
	Engine/Water/WaterWavePreparation.cpp
	Engine/Water/WaterWaveSampling.cpp
	Engine/Water/WaterWaveAuthoring.cpp
	Engine/Water/WaterWaveField.cpp
	Engine/Water/WaterWaveMesh.cpp
	Engine/Water/WaterShoreDepthAsset.cpp
	Engine/Renderer/Frame/WaterOceanViewPreparation.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterOceanShape.cpp
	Engine/Water/WaterFoam.cpp
	Engine/Water/WaterSurfaceSampling.cpp
	Engine/Water/WaterSystem.cpp
	Engine/Water/WaterRuntimeOwner.cpp
	Engine/Water/WaterActorInput.cpp
	Engine/Water/WaterStillPoolSweep.cpp
	Engine/Water/WaterKinematicContact.cpp
	Engine/Water/WaterDynamicContact.cpp
	Engine/Water/WaterPiecewiseContact.cpp
	Engine/Water/WaterNativeContactPublication.cpp
	Engine/Water/WaterInteraction.cpp
	Engine/Water/WaterInteractionFoam.cpp
	Engine/Water/WaterContactImpulse.cpp
	Engine/Water/WaterContactSubcellIngress.cpp
	Engine/Water/WaterFrozenPoolContact.cpp
	Engine/Water/WaterActorForceFactory.cpp
	Engine/Water/WaterRigidActorObserver.cpp
	Engine/Water/WaterSource.cpp
	Engine/Water/WaterSourceRuntime.cpp
	Engine/Water/WaterSourceProviderQuery.cpp
	Engine/Water/WaterSourceFrozenPool.cpp
	Engine/Water/WaterSourceSubcellIngress.cpp
	Engine/Water/WaterCrestFoam.cpp
	Engine/Water/WaterBreakers.cpp
	Engine/Water/WaterFoamLogical.cpp
	Engine/Water/WaterWaveEffectsPublication.cpp
	Engine/Water/WaterPhysicsStep.cpp
	Engine/Water/WaterQuality.cpp
	Engine/Renderer/Frame/WaterViewPreparation.cpp
	Engine/Scene/SpatialIndex.cpp
	Engine/Input/InputSystem.cpp
	Engine/Input/GLFW/GlfwInputBackend.cpp
	Engine/Utilities/PlatformUtils.cpp
	Engine/Utilities/OwnedProcess.cpp
	Engine/Utilities/AtomicFileWrite.cpp
	Engine/Window/WindowSystem.cpp
	Engine/Window/GLFW/GlfwWindowBackend.cpp
	Engine/ThreadPool/ThreadPool.cpp
	Engine/Profiling/Profiler.cpp
	Engine/Profiling/ProfilerCapture.cpp
	Engine/Profiling/ProfilerJournalV1.cpp
	Engine/Profiling/PerformanceBaseline.cpp
	Engine/Profiling/PerformanceTelemetry.cpp
	Engine/Renderer/RenderCaptureEncoding.cpp
	Engine/Renderer/SyntheticCapture.cpp
	Engine/Renderer/RendererRecovery.cpp
	Engine/Renderer/RendererRecoveryPolicy.cpp
	Engine/Renderer/Deformation/GpuDeformationPlan.cpp
	Engine/Renderer/Deformation/AnimatedVirtualGeometryRuntime.cpp
	Engine/Renderer/RenderSystem.cpp
	Engine/Renderer/Frame/RenderAnimatedGeometryPreparation.cpp
	Engine/Renderer/Frame/RenderBackendCommit.cpp
	Engine/Renderer/Frame/RenderDiagnosticsPublication.cpp
	Engine/Renderer/Frame/RenderDynamicPublication.cpp
	Engine/Renderer/Frame/RenderFrameCapture.cpp
	Engine/Renderer/Frame/RenderFrameSealing.cpp
	Engine/Renderer/Frame/RenderLightingPreparation.cpp
	Engine/Renderer/Frame/RenderShadowPreparation.cpp
	Engine/Renderer/Frame/RenderSnapshotPreparation.cpp
	Engine/Renderer/Frame/RenderSpatialPreparation.cpp
	Engine/Renderer/Frame/RenderStreamingFeedback.cpp
	Engine/Renderer/Frame/RenderTopologyPreparation.cpp
	Engine/Renderer/Frame/RenderViewBuilders.cpp
	Engine/Renderer/Frame/RenderViewGrouping.cpp
	Engine/Renderer/Frame/RenderViewPreparation.cpp
	Engine/Renderer/Frame/RenderVirtualGeometryPackets.cpp
	Engine/Renderer/Frame/RenderVirtualGeometrySelection.cpp
	Engine/Renderer/RenderSystemCapture.cpp
	Engine/Renderer/RenderSystemDiagnostics.cpp
	Engine/Renderer/RenderSystemResources.cpp
	Engine/Renderer/RenderSystemSettings.cpp
	Engine/Renderer/GraphicsSettings/GraphicsSettingsController.cpp
	Engine/Renderer/GraphicsSettings/GraphicsSettingsCatalog.cpp
	Engine/Renderer/GraphicsSettings/PostProcessColorSettings.cpp
	Engine/Renderer/GraphicsSettings/PostProcessEffectSettings.cpp
	Engine/Renderer/GraphicsSettings/PostProcessProfileResolver.cpp
	Engine/Renderer/GraphicsSettings/PostProcessVolumeCapture.cpp
	Engine/Renderer/GraphicsSettings/PostProcessViewAuthoring.cpp
	Engine/Renderer/GraphicsSettings/PostProcessAuthoringController.cpp
	Engine/Renderer/GraphicsSettings/GraphicsStartupStore.cpp
	Engine/Renderer/GraphicsSettings/GraphicsSettingsPersistence.cpp
	Engine/Renderer/RenderSystemGraphicsStartup.cpp
	Engine/Renderer/RenderSystemPostProcessAuthoring.cpp
	Engine/Renderer/RenderSystemSceneGraphicsSettings.cpp
	Engine/Renderer/RenderSystemGameViewGraphicsSettings.cpp
	Engine/Scripting/GraphicsPreferenceStore.cpp
	Engine/Scripting/PostProcessAuthoringWire.cpp
	Engine/Renderer/Graph/RenderDiagnostics.cpp
	# The renderer owns reusable scratch; an episode lease bounds its borrowers.
	Engine/Renderer/Graph/RenderFrameScratch.cpp
	Engine/Renderer/Graph/RenderFrameBreakdown.cpp
	Engine/Renderer/Graph/RenderFramePublication.cpp
	Engine/Renderer/Graph/RenderFrameSnapshot.cpp
	# Typed shadow policies consume copied semantic inputs outside GPU ownership.
	Engine/Renderer/ShadowWorkPlan.cpp
	Engine/Renderer/Graph/RenderGraph.cpp
	Engine/Renderer/Graph/PostProcessCustomPass.cpp
	Engine/Renderer/Graph/RenderWorkerTaskGroup.cpp
	Engine/Renderer/Backend/RenderBackendWork.cpp
	Engine/Renderer/Graph/RenderWorkPacket.cpp
	Engine/Renderer/RHI/Vulkan/VulkanContext.cpp
	Engine/Renderer/RHI/Vulkan/VulkanAnimationResources.cpp
	Engine/Renderer/RHI/Vulkan/VulkanBuiltinPasses.cpp
	Engine/Renderer/RHI/Vulkan/VulkanEditorRendering.cpp
	Engine/Renderer/RHI/Vulkan/VulkanFrameRendering.cpp
	Engine/Renderer/RHI/Vulkan/VulkanFrameSubmission.cpp
	Engine/Renderer/RHI/Vulkan/VulkanGlobalResources.cpp
	Engine/Renderer/RHI/Vulkan/VulkanGpuDiagnostics.cpp
	Engine/Renderer/RHI/Vulkan/VulkanLightingResources.cpp
	# Pure canonical payload and ownership policy is shared with headless tests.
	Engine/Renderer/RHI/Vulkan/VulkanLightingUploadPlan.cpp
	Engine/Renderer/RHI/Vulkan/VulkanStaticShadowPolicy.cpp
	Engine/Renderer/RHI/Vulkan/VulkanStaticShadowResources.cpp
	Engine/Renderer/RHI/Vulkan/VulkanStaticShadowLifecycle.cpp
	# Headless depth and query policies support the installed native oracle.
	Engine/Renderer/LightingDepthReduction.cpp
	Engine/Renderer/RHI/Vulkan/VulkanLightingDepthTiming.cpp
	Engine/Renderer/RHI/Vulkan/VulkanLightingDepthEvidence.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPipelineResources.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessing.cpp
	Engine/Renderer/RHI/Vulkan/VulkanViewShadingRate.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessTargets.cpp
	Engine/Renderer/RHI/Vulkan/VulkanIndexedGeometry.cpp
	Engine/Renderer/RHI/Vulkan/VulkanIndexedRasterPreparation.cpp
	Engine/Renderer/RHI/Vulkan/VulkanIndexedMsaaView.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessMsaa.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessHistory.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessTemporal.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessMotionPreparation.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessScreenSpaceInputs.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessLensPresentation.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessMotionBuffers.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessMotionPipeline.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessMotionTargets.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessScaledCamera.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessTemporalFrameState.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessTemporalView.cpp
	Engine/Renderer/RHI/Vulkan/VulkanIndexedTemporalView.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessLensHdr.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessDepthOfField.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessMotionBlur.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessScreenSpaceRaster.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessScreenSpaceLighting.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessScreenSpaceHiZ.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessCustom.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessCustomChain.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessCustomImages.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessCustomView.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessPasses.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterPass.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterUpload.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterEffectPreparation.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterEffectPass.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterContactFrame.cpp
	Engine/Renderer/RHI/Vulkan/WaterContactRenderPreparation.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterSpillPipeline.cpp
	Engine/Renderer/RHI/Vulkan/WaterSpillGeometry.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterStaging.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterHistory.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterHistoryPlan.cpp
	Engine/Renderer/RHI/Vulkan/VulkanWaterHistoryIntegration.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPhysicalDeviceFacts.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessExposure.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessBloom.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessTone.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessFxaa.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessSmaa.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessCmaa2.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPostProcessLookups.cpp
	Engine/Renderer/RHI/Vulkan/VulkanReadback.cpp
	Engine/Renderer/RHI/Vulkan/VulkanReadbackLifecycle.cpp
	Engine/Renderer/RHI/Vulkan/VulkanVirtualGeometryResources.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPresentationLifecycle.cpp
	Engine/Renderer/RHI/Vulkan/VulkanCommandRecording.cpp
	Engine/Renderer/RHI/Vulkan/VulkanDescriptorPlanning.cpp
	Engine/Renderer/RHI/Vulkan/VulkanFrameDiagnostics.cpp
	Engine/Renderer/RHI/Vulkan/VulkanVirtualGeometryExecutor.cpp
	Engine/Renderer/RHI/Vulkan/VulkanPipelineStateKeys.cpp
	Engine/Renderer/RHI/Vulkan/VulkanReadbackConversion.cpp
	Engine/Renderer/RHI/Vulkan/VulkanShadowValidationReadback.cpp
	Engine/Renderer/RHI/Vulkan/VulkanShadowPagePreparation.cpp
	Engine/Renderer/RHI/Vulkan/VulkanRecordingContext.cpp
	Engine/Renderer/RHI/Vulkan/VulkanRendererWorkCache.cpp
	Engine/Renderer/RHI/Vulkan/VulkanTransitionPlanning.cpp
	Engine/Renderer/RHI/Vulkan/VulkanUploadPlanning.cpp
	Engine/Renderer/RHI/Vulkan/VulkanContextInit.cpp
	Engine/Renderer/RHI/Vulkan/VulkanContextResources.cpp
	Engine/Renderer/RHI/Vulkan/VulkanSamplerPolicy.cpp
	Engine/Renderer/Terrain/TerrainLodSelection.cpp
	Engine/Renderer/RHI/Vulkan/VulkanHiZ.cpp
	Engine/Renderer/RHI/Vulkan/VulkanVRS.cpp
	Engine/DotNet/DotNetHost.cpp
	Engine/Scripting/ScriptingSystem.cpp
	Engine/Scripting/ScriptGlue.cpp
	Engine/Scripting/WaterSourceManagedHost.cpp
	Engine/Scripting/WaterSourceManagedDecode.cpp
	Engine/Scripting/WaterSourceManagedRequests.cpp
	Engine/Scripting/WaterSourceManagedSnapshots.cpp
	Engine/Scripting/WaterSourceManagedStore.cpp
	Engine/Scripting/WaterBodyImpulseShape.cpp
	Engine/Scripting/WaterBodyManagedEdits.cpp
	Engine/Scripting/WaterBodyManagedHost.cpp
	Engine/Scripting/WaterBodyManagedImpulse.cpp
	Engine/Scripting/WaterBodyManagedRuntime.cpp
	Engine/Scripting/WaterBodyManagedSnapshots.cpp
	Engine/Scripting/WaterBodyManagedStore.cpp
	Engine/UI/UIStyle.cpp
	Engine/UI/UIElement.cpp
	Engine/UI/UIParser.cpp
	Engine/UI/UILayoutEngine.cpp
	Engine/UI/UIRenderer.cpp
	Engine/UI/UISystem.cpp
	# --- ContentMount (TEPAK reader integration for export builds) ---
	Engine/Runtime/ContentMount/ContentMount.cpp
	Engine/Runtime/ContentMount/archive/PackReader.cpp
	Engine/Runtime/ContentMount/archive/ExtentReader.cpp
	Engine/Runtime/ContentMount/archive/ArchiveSerialization.cpp
	Engine/Runtime/ContentMount/codec/CodecProvider.cpp
	Engine/Runtime/ContentMount/io/PathNormalizer.cpp
	Engine/Runtime/ContentMount/io/ExtractionDestination.cpp
	Engine/Utilities/Tepak/WorkerPool.cpp
	${TERRAENGINE_ANIMATION_ENGINE_SOURCES}
	${TERRAENGINE_VIRTUAL_GEOMETRY_ENGINE_SOURCES}
	${TERRAENGINE_TERRAIN_ENGINE_SOURCES}
	${TERRAENGINE_TERRAIN_PHYSICS_SOURCES}
	${TERRAENGINE_NAVIGATION_ENGINE_SOURCES}
)

set(ENGINE_HEADERS
	Engine/Core/MainEngine.h
	Engine/Core/FatalErrorReport.h
	Engine/Core/Logger/Logger.h
	Engine/Core/SystemBase.h
	Engine/Core/Timer.h
	Engine/Core/Memory/FixedBlockPool.h
	Engine/Core/Memory/MemoryStrategy.h
	Engine/Core/Memory/ReusableArenaResource.h
	Engine/Core/Memory/TrackingMemoryResource.h
	Engine/Core/Scheduling/ComponentAccess.h
	Engine/Core/Scheduling/EcsQueryTaskGraph.h
	Engine/Core/Scheduling/FrameWorkload.h
	Engine/Core/Scheduling/JobGraph.h
	Engine/Core/Scheduling/SystemScheduler.h
	Engine/Core/Scheduling/WorkerSafety.h
	Engine/Core/Object/Component.h
	Engine/Core/Object/ActiveMembership.h
	Engine/Core/Object/Object.h
	Engine/Core/Object/ObjectManager.h
	Engine/Components/Transform.h
	Engine/Components/PrefabLinkComponent.h
	Engine/Components/SkyComponent.h
	Engine/Input/InputBackend.h
	Engine/Input/InputCodes.h
	Engine/Input/InputSystem.h
	Engine/Resource/ResourceManager.h
	Engine/Resource/MaterialRuntimeContract.h
	Engine/Resource/ResourceResidency.h
	Engine/Resource/ResourceStreaming.h
	Engine/Resource/ShaderCollection.h
	Engine/Scene/SceneGraphRuntime.h
	Engine/Scene/WorldCoordinate.h
	Engine/Scene/WorldRegion.h
	Engine/Scene/WorldSpatialSystem.h
	Engine/Scene/WorldStreamingSystem.h
	Engine/Scene/SceneChangePacket.h
	Engine/Scene/HierarchySnapshot.h
	Engine/Scene/RuntimeLayout.h
	Engine/Scene/PrefabComposition.h
	Engine/Scene/SceneMutationQueue.h
	Engine/Scene/TransactionalMutation.h
	Engine/Scene/DerivedSceneCache.h
	Engine/Scene/BulkScenePublication.h
	Engine/Physics/PhysicsTypes.h
	Engine/Physics/PhysicsSettings.h
	Engine/Physics/PhysicsCommands.h
	Engine/Physics/PhysicsQueries.h
	Engine/Physics/PhysicsEvents.h
	Engine/Physics/PhysicsTransactions.h
	Engine/Physics/PhysicsWorld.h
	Engine/Physics/PhysicsAuthoringSnapshot.h
	Engine/Physics/PhysicsAuthoringGeneration.h
	Engine/Physics/PhysicsPreparationPlan.h
	Engine/Physics/IncrementalBodyStateStore.h
	Engine/Physics/TransformPublicationPacket.h
	Engine/Physics/PhysicsDiagnostics.h
	Engine/Physics/PhysicsSystem.h
	Engine/Physics/Assets/PhysicsAssetChangeJournal.h
	Engine/Physics/Assets/PhysicsMaterial.h
	Engine/Physics/Assets/ColliderRecipe.h
	Engine/Physics/Assets/CookedColliderAsset.h
	Engine/Physics/Backend/IPhysicsBackend.h
	Engine/Physics/Backend/PhysicsAllocatorAdapter.h
	Engine/Physics/Backend/PhysicsJobAdapter.h
	Engine/Physics/Backend/JoltPhysicsBackend.h
	Engine/Audio/AudioTypes.h
	Engine/Audio/AudioAuthoringSnapshot.h
	Engine/Audio/AudioPreparationPlan.h
	Engine/Audio/AudioDiagnostics.h
	Engine/Audio/AudioSystem.h
	Engine/Audio/AudioCommands.h
	Engine/Audio/AudioMixConfiguration.h
	Engine/Audio/Backend/IAudioBackend.h
	Engine/Audio/Backend/AudioBackendRegistry.h
	Engine/Audio/Assets/AudioClipAsset.h
	Engine/Audio/AudioComponentCapture.h
	Engine/Components/AudioSourceComponent.h
	Engine/Components/AudioListenerComponent.h
	"Engine/File Formats/TerraEngineAudioFile.h"
	Engine/Scene/SceneManager.h
	Engine/Components/LightComponent.h
	Engine/Components/UIComponent.h
	Engine/Scene/Serializer.h
	Engine/Scene/SpatialBounds.h
	Engine/Scene/SpatialDiagnostics.h
	Engine/Scene/SpatialIndex.h
	Engine/Scene/SpatialQuery.h
	Engine/Input/GLFW/GlfwInputBackend.h
	Engine/Utilities/PlatformUtils.h
	Engine/Utilities/OwnedProcess.h
	Engine/Utilities/UUID.h
	Engine/Utilities/Containers/BoundedRingBuffer.h
	Engine/Utilities/Tepak/BinaryIO.h
	Engine/Utilities/Tepak/WorkerPool.h
	Engine/Window/WindowBackend.h
	Engine/Window/WindowConfig.h
	Engine/Window/WindowSystem.h
	Engine/Window/GLFW/GlfwWindowBackend.h
	Engine/ThreadPool/ScopedTaskSettlement.h
	Engine/ThreadPool/ThreadPool.h
	Engine/Profiling/Profiler.h
	Engine/Profiling/ProfilerCapture.h
	Engine/Profiling/ProfilerScope.h
	Engine/Profiling/PerformanceBaseline.h
	Engine/Profiling/PerformanceTelemetry.h
	Engine/Renderer/RenderCaptureEncoding.h
	Engine/Renderer/SyntheticCapture.h
	Engine/Renderer/RendererRecovery.h
	Engine/Renderer/RendererRecoveryPolicy.h
	Engine/Renderer/Deformation/GpuDeformationPlan.h
	Engine/Renderer/Deformation/AnimatedVirtualGeometryRuntime.h
	Engine/Renderer/RenderSystem.h
	Engine/Renderer/Frame/RenderCaptureOperationState.h
	Engine/Renderer/Frame/RenderFrameAlgorithms.h
	Engine/Renderer/Frame/RenderFrameCaches.h
	Engine/Renderer/Frame/RenderFrameCapture.h
	Engine/Renderer/Frame/RenderFrameSealing.h
	Engine/Renderer/Frame/RenderFrameState.h
	Engine/Renderer/Frame/RenderPreparationTasks.h
	Engine/Renderer/Frame/RenderScratchEpisode.h
	Engine/Renderer/Frame/RenderSnapshotPreparation.h
	Engine/Renderer/Frame/RenderViewPreparation.h
	Engine/Renderer/Frame/RenderVirtualGeometrySelection.h
	Engine/Renderer/RenderTypes.h
	Engine/Renderer/Graph/RenderDiagnostics.h
	Engine/Renderer/Graph/RenderFrameBreakdown.h
	Engine/Renderer/Graph/RenderFramePublication.h
	Engine/Renderer/Graph/RenderFrameSnapshot.h
	Engine/Renderer/Graph/RenderGraph.h
	Engine/Renderer/Backend/RenderBackendWork.h
	Engine/Renderer/Graph/RenderWorkerTaskGroup.h
	Engine/Renderer/Graph/RenderWorkPacket.h
	Engine/Renderer/RHI/RHIDefinitions.h
	Engine/Renderer/RHI/RHIContext.h
	Engine/Renderer/RHI/CaptureReadbackLifetime.h
	Engine/Renderer/RHI/Vulkan/VulkanReadbackLifecycle.h
	Engine/Renderer/RHI/Vulkan/VulkanReadbackValidation.h
	Engine/Renderer/RHI/Vulkan/VulkanContext.h
	Engine/Renderer/RHI/Vulkan/VulkanCommandRecording.h
	Engine/Renderer/RHI/Vulkan/VulkanDescriptorPlanning.h
	Engine/Renderer/RHI/Vulkan/VulkanFrameDiagnostics.h
	Engine/Renderer/RHI/Vulkan/VulkanPipelineStateKeys.h
	Engine/Renderer/RHI/Vulkan/VulkanRecordingContext.h
	Engine/Renderer/RHI/Vulkan/VulkanRendererWorkCache.h
	Engine/Renderer/RHI/Vulkan/VulkanTransitionPlanning.h
	Engine/Renderer/RHI/Vulkan/VulkanUploadPlanning.h
	Engine/Renderer/RHI/Vulkan/VulkanCommonIncludes.h
	Engine/Renderer/RHI/Vulkan/VulkanContextImpl.h
	Engine/Renderer/RHI/Vulkan/VulkanContextSource.h
	Engine/Renderer/RHI/Vulkan/VulkanResourceSource.h
	Engine/Renderer/RHI/Vulkan/VulkanHiZ.h
	Engine/Renderer/RHI/Vulkan/VulkanVRS.h
	Engine/DotNet/DotNetHost.h
	Engine/Scripting/ScriptingSystem.h
	Engine/Components/ScriptComponent.h
	Engine/Scripting/ExportVTable.h
	Engine/UI/UIStyle.h
	Engine/UI/UIElement.h
	Engine/UI/UIParser.h
	Engine/UI/UILayoutEngine.h
	Engine/UI/UIRenderer.h
	Engine/UI/UISystem.h
	Engine/Runtime/ContentMount/ContentMount.h
	Engine/Runtime/BootSummary.h
	Engine/Runtime/ArtifactValidation.h
	Engine/Runtime/ExportStartupCoordinator.h
	Engine/Debug.h
	${TERRAENGINE_ANIMATION_ENGINE_HEADERS}
	${TERRAENGINE_VIRTUAL_GEOMETRY_ENGINE_HEADERS}
	${TERRAENGINE_TERRAIN_ENGINE_HEADERS}
	${TERRAENGINE_TERRAIN_PHYSICS_HEADERS}
	${TERRAENGINE_NAVIGATION_ENGINE_HEADERS}
)

set(BASISU_SOURCES
	External/basisu/encoder/basisu_astc_hdr_6x6_enc.cpp
	External/basisu/encoder/basisu_astc_hdr_common.cpp
	External/basisu/encoder/basisu_astc_ldr_common.cpp
	External/basisu/encoder/basisu_astc_ldr_encode.cpp
	# The current encoder splits its floating-point ASTC and xBC7 routines into
	# dedicated translation units. Keep them in TerraEngine's static provider so
	# every symbol referenced by basisu_comp is available to asset compiler jobs.
	External/basisu/encoder/basisu_astc_ldr_fencode.cpp
	External/basisu/encoder/basisu_xbc7_encode.cpp
	External/basisu/encoder/basisu_backend.cpp
	External/basisu/encoder/basisu_basis_file.cpp
	External/basisu/encoder/basisu_bc7enc.cpp
	External/basisu/encoder/basisu_comp.cpp
	External/basisu/encoder/basisu_enc.cpp
	External/basisu/encoder/basisu_etc.cpp
	External/basisu/encoder/basisu_frontend.cpp
	External/basisu/encoder/basisu_gpu_texture.cpp
	External/basisu/encoder/basisu_kernels_sse.cpp
	External/basisu/encoder/basisu_opencl.cpp
	External/basisu/encoder/basisu_pvrtc1_4.cpp
	External/basisu/encoder/basisu_resampler.cpp
	External/basisu/encoder/basisu_resample_filters.cpp
	External/basisu/encoder/basisu_ssim.cpp
	External/basisu/encoder/basisu_uastc_enc.cpp
	External/basisu/encoder/basisu_uastc_hdr_4x4_enc.cpp
	External/basisu/encoder/jpgd.cpp
	External/basisu/encoder/pvpngreader.cpp
	External/basisu/encoder/3rdparty/android_astc_decomp.cpp
	# basis_universal 2.10 moved its TinyEXR implementation beside the encoder
	# sources while retaining the third-party header directory below.
	External/basisu/encoder/basisu_tinyexr.cpp
	External/basisu/transcoder/basisu_transcoder.cpp
	External/basisu/zstd/zstd.c
)

# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_library(basisu STATIC ${BASISU_SOURCES})
target_include_directories(basisu PUBLIC
	External/basisu/encoder
	External/basisu/transcoder
	External/basisu/zstd
	External/basisu/encoder/3rdparty
)
# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_compile_definitions(basisu PUBLIC BASISU_SUPPORT_ENCODING=1 BASISD_SUPPORT_KTX2=1 BASISD_SUPPORT_KTX2_ZSTD=0)
# The refreshed encoder defaults to Wuffs. Keep the existing image decoder
# path so this dependency update preserves texture compiler input behavior.
set_property(SOURCE External/basisu/encoder/basisu_enc.cpp APPEND
	PROPERTY COMPILE_DEFINITIONS BASISU_USE_WUFFS_LDR_LOADER=0)
# Configure-time guard: select platform or option behavior before generating build files.
if(MSVC)
	# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
	target_compile_options(basisu PRIVATE /W0 /FS)
endif()

set(LAUNCHER_SOURCES
	Launcher/Launch.cpp
)

# --- TEPAK Dependencies (xxhash and zstd) ------------------------------------
# These are used by the TEPAK reader/writer source copies in Engine/Runtime/
# ContentMount/ and Editor/Export/. They now live alongside the other vendored
# engine dependencies under External/ instead of inside the standalone TEPAK/
# project folder.
set(TEPAK_EXTERNAL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/External")
# xxHash keeps its supported bundled CMake entry point under build/cmake.
# Using that provider-owned entry point keeps TerraEngine on the updated
# vendored checkout without depending on a globally installed xxHash package.
add_subdirectory("${TEPAK_EXTERNAL_DIR}/xxhash/build/cmake" "${CMAKE_BINARY_DIR}/xxhash")
# TerraEngine's CTest surface should stay limited to project-owned engine and
# editor suites. zstd defaults its upstream tests on when BUILD_TESTING is
# enabled, so turn those off before adding the vendored dependency.
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "Disable vendored zstd tests" FORCE)
add_subdirectory("${TEPAK_EXTERNAL_DIR}/zstd/build/cmake" "${CMAKE_BINARY_DIR}/zstd")

# Configure production third-party targets before declaring the engine target
# that consumes them. Provider headers and usage requirements remain private to
# TerraEngine-Engine through the private link boundary below.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/TerraEngineDependencies.cmake")
terraengine_configure_dependencies()

# Keep the provider-heavy implementation in a private static archive. CMake's
# Windows auto-export scanner otherwise turns tens of thousands of Jolt inline
# symbols into import-library members and exceeds LINK's 65,535-member limit.
# `JoltPhysicsBackend` itself is explicitly TERRAENGINE_API-exported, so engine
# tests and installed diagnostic tools retain the intended public boundary.
add_library(TerraEnginePhysicsJoltRuntime STATIC
	Engine/Physics/Backend/PhysicsAllocatorAdapter.cpp
	Engine/Physics/Backend/PhysicsJobAdapter.cpp
	Engine/Physics/Backend/JoltPhysicsBackend.cpp
)
target_include_directories(TerraEnginePhysicsJoltRuntime
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Engine/Core/Object
		${CMAKE_CURRENT_SOURCE_DIR}/External/glm
)
target_compile_definitions(TerraEnginePhysicsJoltRuntime
	PRIVATE
		TERRAENGINE_SHARED
		TERRAENGINE_ENGINE_BUILD
)
# The optional dynamic Water observer depends on the vendored Jolt job graph.
# If the provider changes, keep normal physics running and withhold trajectory
# observations until its phase ordering has been checked again.
set(terraengine_jolt_step_source "${CMAKE_CURRENT_SOURCE_DIR}/External/JoltPhysics/Jolt/Physics/PhysicsSystem.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${terraengine_jolt_step_source}")
file(READ "${terraengine_jolt_step_source}" terraengine_jolt_step_layout)
string(REPLACE "\r\n" "\n" terraengine_jolt_step_layout "${terraengine_jolt_step_layout}")
string(SHA256 terraengine_jolt_step_digest "${terraengine_jolt_step_layout}")
if(terraengine_jolt_step_digest STREQUAL "92e02351c2fa33296a00adf19216882ade439a767788badfae5afd5d20bf8b15")
	target_compile_definitions(TerraEnginePhysicsJoltRuntime PRIVATE TERRAENGINE_JOLT_OBSERVED_STEP_JOBS)
endif()
unset(terraengine_jolt_step_layout)
target_link_libraries(TerraEnginePhysicsJoltRuntime PRIVATE Jolt)
if(MSVC)
	target_compile_options(TerraEnginePhysicsJoltRuntime PRIVATE /FS /bigobj)
endif()

# PhysicsSystem is explicitly exported through TERRAENGINE_API. Keeping its
# implementation in a private archive prevents Windows auto-export from turning
# its internal transaction lambdas and STL types into thousands of accidental
# import-library members while retaining the exact public DLL ABI.
add_library(TerraEnginePhysicsRuntime STATIC
	Engine/Physics/PhysicsSystem.cpp
)
target_include_directories(TerraEnginePhysicsRuntime
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Engine/Core/Object
		${CMAKE_CURRENT_SOURCE_DIR}/External/entt/src
		${CMAKE_CURRENT_SOURCE_DIR}/External/glm
		${CMAKE_CURRENT_SOURCE_DIR}/External/json/single_include
)
target_compile_definitions(TerraEnginePhysicsRuntime
	PRIVATE
		TERRAENGINE_SHARED
		TERRAENGINE_ENGINE_BUILD
)
if(MSVC)
	target_compile_options(TerraEnginePhysicsRuntime PRIVATE /FS /bigobj)
endif()

# The concrete miniaudio bridge is deliberately a private archive. Its only
# consumer is the engine DLL; public headers remain provider-neutral.
add_library(TerraEngineAudioRuntime STATIC
	Engine/Audio/Backend/MiniaudioBackend.cpp
)
target_include_directories(TerraEngineAudioRuntime PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/Engine
	${TERRAENGINE_MINIAUDIO_ROOT}
)
target_compile_definitions(TerraEngineAudioRuntime PRIVATE TERRAENGINE_SHARED TERRAENGINE_ENGINE_BUILD)
target_link_libraries(TerraEngineAudioRuntime PRIVATE TerraEngineAudioMiniaudioRuntime)
if(MSVC)
	target_compile_options(TerraEngineAudioRuntime PRIVATE /FS)
endif()

# Navigation's public classes and capture entry point are explicitly exported.
# Whole-archiving this small private library retains those entry points even
# when a particular host does not reference every one during its own link.
add_library(TerraEngineNavigationRuntime STATIC
	${TERRAENGINE_NAVIGATION_RUNTIME_SOURCES}
)
target_include_directories(TerraEngineNavigationRuntime
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Engine/Core/Object
		${CMAKE_CURRENT_SOURCE_DIR}/External/entt/src
		${CMAKE_CURRENT_SOURCE_DIR}/External/glm
		${CMAKE_CURRENT_SOURCE_DIR}/External/json/single_include
)
target_compile_definitions(TerraEngineNavigationRuntime
	PRIVATE
		TERRAENGINE_SHARED
		TERRAENGINE_ENGINE_BUILD
)
if(MSVC)
	target_compile_options(TerraEngineNavigationRuntime PRIVATE /FS /bigobj)
endif()

# Locomotion's protected ECS coordinator is private static code with deliberate
# exported entry points, matching Navigation's Windows symbol-count boundary.
add_library(TerraEngineLocomotionRuntime STATIC
	Engine/Locomotion/LocomotionTypes.cpp
	Engine/Locomotion/LocomotionCommands.cpp
	Engine/Locomotion/LocomotionPreparation.cpp
	Engine/Locomotion/LocomotionNavigationCompatibility.cpp
	Engine/Locomotion/LocomotionNavigationBindings.cpp
	Engine/Locomotion/LocomotionAnimationBindings.cpp
	Engine/Locomotion/LocomotionSystem.cpp
)
target_include_directories(TerraEngineLocomotionRuntime PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/Engine
	${CMAKE_CURRENT_SOURCE_DIR}/Engine/Core/Object
	${CMAKE_CURRENT_SOURCE_DIR}/External/entt/src
	${CMAKE_CURRENT_SOURCE_DIR}/External/glm
	${CMAKE_CURRENT_SOURCE_DIR}/External/json/single_include
)
target_compile_definitions(TerraEngineLocomotionRuntime PRIVATE TERRAENGINE_SHARED TERRAENGINE_ENGINE_BUILD)
if(MSVC)
	target_compile_options(TerraEngineLocomotionRuntime PRIVATE /FS /bigobj)
endif()

# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_library(TerraEngine-Engine SHARED
	${ENGINE_SOURCES}
	${ENGINE_HEADERS}
)
if(BUILD_TESTING)
	# Installed acceptance runs against the real scheduler in the test-enabled
	# host. Production builds leave the workload and replay systems out.
	target_sources(TerraEngine-Engine PRIVATE
		Tests/Tools/Navigation/NavigationApplicationValidation.cpp
		Tests/Tools/Locomotion/LocomotionValidationHarness.cpp
		Tests/Tools/Locomotion/LocomotionReplaySystem.cpp)
	set_property(SOURCE Engine/Core/MainEngine.cpp APPEND PROPERTY
		COMPILE_DEFINITIONS TERRAENGINE_APPLICATION_VALIDATION=1)
endif()

# Header-only dependencies stay bundled so texture decoding and OBJ parsing never
# rely on external package managers.
target_include_directories(TerraEngine-Engine
	PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Engine/Core/Object
		${CMAKE_CURRENT_SOURCE_DIR}/External/entt/src
		${CMAKE_CURRENT_SOURCE_DIR}/External/glm
		${CMAKE_CURRENT_SOURCE_DIR}/External/json/single_include
		${CMAKE_CURRENT_SOURCE_DIR}/External/stb
		${CMAKE_CURRENT_SOURCE_DIR}/External/tinyobjloader
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/transcoder
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/zstd
	PRIVATE
		# Copied TEPAK reader sources use internal relative includes that
		# expect the source root as an include path.
		${CMAKE_CURRENT_SOURCE_DIR}/Engine/Runtime/ContentMount
		# Validation support is owned by Tests; only implementation files use
		# these helpers, so consumers do not inherit this include directory.
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Navigation
		${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Locomotion
)

set(BUILD_SHARED_LIBS ON CACHE BOOL "Prefer shared libraries for external dependencies" FORCE)

# --- Yoga --------------------------------------------------------------------
# Build the static core target directly so the engine gets the layout library
# without pulling Yoga's test targets into the main solution.
add_subdirectory(External/yoga/yoga ${CMAKE_BINARY_DIR}/yoga)
set_target_properties(yogacore PROPERTIES CXX_SCAN_FOR_MODULES OFF)

# --- pugixml -----------------------------------------------------------------
# Keep pugixml self-contained and static so UI parsing never depends on an
# external DLL at runtime.
set(TERRAENGINE_BUILD_SHARED_LIBS_SAVED_PUGI ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build pugixml as a static library" FORCE)
set(PUGIXML_BUILD_TESTS OFF CACHE BOOL "Disable pugixml tests" FORCE)
set(PUGIXML_INSTALL OFF CACHE BOOL "Disable pugixml install target" FORCE)
add_subdirectory(External/pugixml)
set(BUILD_SHARED_LIBS ${TERRAENGINE_BUILD_SHARED_LIBS_SAVED_PUGI} CACHE BOOL "Prefer shared libraries for external dependencies" FORCE)
# Configure-time guard: select platform or option behavior before generating build files.
if(TARGET pugixml-static)
	set_target_properties(pugixml-static PROPERTIES CXX_SCAN_FOR_MODULES OFF)
endif()

# --- volk --------------------------------------------------------------------
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT DEFINED VULKAN_HEADERS_INSTALL_DIR)
	set(VULKAN_HEADERS_INSTALL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/External/Vulkan-Headers)
endif()
set(VOLK_INSTALL OFF CACHE BOOL "Disable volk install" FORCE)
set(VOLK_STATIC_DEFINES "VK_NO_PROTOTYPES" CACHE STRING "Defines for volk" FORCE)
add_subdirectory(External/volk)

# --- VMA ---------------------------------------------------------------------
set(VMA_STATIC_VULKAN_FUNCTIONS OFF CACHE BOOL "VMA: Use dynamic function pointers" FORCE)
set(VMA_DYNAMIC_VULKAN_FUNCTIONS ON CACHE BOOL "VMA: Fetch function pointers" FORCE)
add_subdirectory(External/VMA)

# --- GLFW --------------------------------------------------------------------
set(GLFW_BUILD_DOCS OFF CACHE BOOL "Disable GLFW docs" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "Disable GLFW examples" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "Disable GLFW tests" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "Disable GLFW install target" FORCE)
if(UNIX AND NOT APPLE)
	# Linux needs one native window backend for editor and launcher smoke runs.
	# X11 is the broad default; Wayland can be enabled explicitly by users with
	# the required compositor and development headers.
	option(TERRAENGINE_LINUX_ENABLE_WAYLAND "Enable GLFW Wayland backend on Linux" OFF)
	set(GLFW_BUILD_X11 ON CACHE BOOL "Enable GLFW X11 backend on Linux" FORCE)
	set(GLFW_BUILD_WAYLAND ${TERRAENGINE_LINUX_ENABLE_WAYLAND} CACHE BOOL "Enable GLFW Wayland backend on Linux" FORCE)
else()
	set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "Disable GLFW Wayland backend" FORCE)
	set(GLFW_BUILD_X11 OFF CACHE BOOL "Disable GLFW X11 backend" FORCE)
endif()
set(GLFW_BUILD_SHARED_LIBS ON CACHE BOOL "Build GLFW as a shared library" FORCE)
set(GLFW_BUILD_DLL ON CACHE BOOL "Enable GLFW DLL export" FORCE)

add_subdirectory(External/glfw)

# --- Vulkan Headers ----------------------------------------------------------
set(VULKAN_HEADERS_ENABLE_TESTS OFF CACHE BOOL "Disable Vulkan-Headers tests" FORCE)
set(VULKAN_HEADERS_ENABLE_INSTALL OFF CACHE BOOL "Disable Vulkan-Headers install target" FORCE)
set(VULKAN_HEADERS_ENABLE_MODULE OFF CACHE BOOL "Disable Vulkan C++20 module" FORCE)

add_subdirectory(External/Vulkan-Headers)

# --- meshoptimizer -----------------------------------------------------------
set(MESHOPT_BUILD_DEMO OFF CACHE BOOL "Disable meshoptimizer demo" FORCE)
set(MESHOPT_BUILD_GLTFPACK OFF CACHE BOOL "Disable meshoptimizer gltfpack tool" FORCE)
set(MESHOPT_INSTALL OFF CACHE BOOL "Disable meshoptimizer install target" FORCE)
add_subdirectory(External/meshoptimizer)
set_target_properties(meshoptimizer PROPERTIES CXX_SCAN_FOR_MODULES OFF)

# --- assimp ------------------------------------------------------------------
# Build Assimp as a static, import-only dependency so the mesh compiler gains
# broad format support without adding a system dependency or extra runtime DLLs.
set(TERRAENGINE_BUILD_SHARED_LIBS_SAVED ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Prefer shared libraries for external dependencies" FORCE)
set(ASSIMP_NO_EXPORT ON CACHE BOOL "Disable Assimp exporters" FORCE)
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "Disable Assimp tests" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "Disable Assimp tools" FORCE)
set(ASSIMP_BUILD_SAMPLES OFF CACHE BOOL "Disable Assimp samples" FORCE)
set(ASSIMP_BUILD_DOCS OFF CACHE BOOL "Disable Assimp docs" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "Allow upstream Assimp warnings" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "Disable Assimp install target" FORCE)
set(ASSIMP_BUILD_ZLIB ON CACHE BOOL "Build Assimp's bundled zlib" FORCE)
set(ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT OFF CACHE BOOL "Build only the importers TerraEngine uses" FORCE)
set(ASSIMP_BUILD_OBJ_IMPORTER ON CACHE BOOL "Enable Assimp OBJ importer" FORCE)
# FBX package import reuses the existing bundled Assimp importer; no External/
# dependency change is required for this feature.
set(ASSIMP_BUILD_FBX_IMPORTER ON CACHE BOOL "Enable Assimp FBX importer" FORCE)
set(ASSIMP_BUILD_GLTF_IMPORTER ON CACHE BOOL "Enable Assimp glTF importer" FORCE)
set(ASSIMP_BUILD_COLLADA_IMPORTER ON CACHE BOOL "Enable Assimp COLLADA importer" FORCE)
set(ASSIMP_BUILD_PLY_IMPORTER ON CACHE BOOL "Enable Assimp PLY importer" FORCE)
set(ASSIMP_BUILD_STL_IMPORTER ON CACHE BOOL "Enable Assimp STL importer" FORCE)
add_subdirectory(External/assimp)
set(BUILD_SHARED_LIBS ${TERRAENGINE_BUILD_SHARED_LIBS_SAVED} CACHE BOOL "Prefer shared libraries for external dependencies" FORCE)
set_target_properties(assimp PROPERTIES CXX_SCAN_FOR_MODULES OFF)

# --- fastgltf ---------------------------------------------------------------
# Terra routes glTF/GLB package imports through fastgltf so the editor can read
# package-level mesh, material, texture, and embedded-data relationships instead
# of flattening glTF through the legacy Assimp mesh-only path.
# fastgltf 0.9 exports its target unconditionally and declares simdjson as a
# public dependency. Export simdjson too so CMake can generate a valid install
# graph for the fully vendored pair.
set(SIMDJSON_INSTALL ON CACHE BOOL "Export the vendored fastgltf dependency" FORCE)
set(SIMDJSON_DEVELOPER_MODE OFF CACHE BOOL "Disable simdjson developer targets" FORCE)
set(SIMDJSON_SINGLEHEADER ON CACHE BOOL "Use vendored simdjson single header output mode" FORCE)
# Current simdjson names the reflection policy explicitly. Remove the legacy
# cache key so existing build trees do not trigger the provider's deprecation
# path, and keep C++26 reflection disabled for TerraEngine's C++20 baseline.
unset(SIMDJSON_STATIC_REFLECTION CACHE)
set(SIMDJSON_STATIC_REFLECTION_MODE OFF CACHE STRING "Disable simdjson C++26 static reflection" FORCE)
add_subdirectory(External/simdjson)
set_target_properties(simdjson PROPERTIES CXX_SCAN_FOR_MODULES OFF)

# The stage-cache maintenance executable is a genuine engine asset tool, so it
# remains available independently of the validation and benchmark targets.
add_subdirectory(Tools/VirtualGeometryAsset)

if(BUILD_TESTING)
	# Benchmark and contract utilities are test infrastructure. Keeping their
	# targets behind BUILD_TESTING prevents production-only builds from compiling
	# or installing QA executables and evidence scripts.
	# Register cleanup BEFORE the subdirectory's install rules. Otherwise the
	# later root rule erases the freshly installed executables and their DLLs.
	# Resolve the exact owned directory first; a redirected directory must never
	# turn validation-tool cleanup into removal of another install or workspace.
	install(CODE "
file(REAL_PATH \"${CMAKE_BINARY_DIR}\" _terra_vg_cleanup_build)
set(_terra_vg_cleanup_expected \"\${_terra_vg_cleanup_build}/Build/Tests/Tools/VirtualGeometry\")
cmake_path(NORMAL_PATH _terra_vg_cleanup_expected)
file(REAL_PATH \"\${_terra_vg_cleanup_expected}\" _terra_vg_cleanup_resolved)
if(NOT _terra_vg_cleanup_expected STREQUAL _terra_vg_cleanup_resolved)
	message(FATAL_ERROR \"Virtual-geometry tool cleanup refused a redirected install directory\")
endif()
file(REMOVE_RECURSE \"\${_terra_vg_cleanup_resolved}\")
")
	add_subdirectory(Tests/Tools/VirtualGeometry)
	add_subdirectory(Tests/Tools/FramePublication)
	add_subdirectory(Tests/Tools/UnboundedScenes)
	add_subdirectory(Tests/Tools/Navigation)
endif()

set(FASTGLTF_ENABLE_TESTS OFF CACHE BOOL "Disable fastgltf tests" FORCE)
set(FASTGLTF_ENABLE_EXAMPLES OFF CACHE BOOL "Disable fastgltf examples" FORCE)
set(FASTGLTF_ENABLE_DOCS OFF CACHE BOOL "Disable fastgltf docs" FORCE)
set(FASTGLTF_COMPILE_AS_CPP20 ON CACHE BOOL "Compile fastgltf as C++20" FORCE)
set(FASTGLTF_DOWNLOAD_SIMDJSON OFF CACHE BOOL "Use TerraEngine's bundled simdjson" FORCE)
set(FASTGLTF_DOWNLOAD_SIMDUTF OFF CACHE BOOL "Use TerraEngine's bundled simdutf" FORCE)
# Link fastgltf to the pinned simdutf amalgamation. This keeps the importer
# self-contained and avoids adding a runtime DLL to the editor or export.
add_library(TerraEngineSimdutf STATIC External/simdutf/simdutf.cpp)
target_include_directories(TerraEngineSimdutf SYSTEM PUBLIC
	"$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/External/simdutf>")
target_compile_features(TerraEngineSimdutf PUBLIC cxx_std_20)
set_target_properties(TerraEngineSimdutf PROPERTIES
	POSITION_INDEPENDENT_CODE ON CXX_SCAN_FOR_MODULES OFF)
add_library(simdutf::simdutf ALIAS TerraEngineSimdutf)
add_subdirectory(External/fastgltf)
set_target_properties(fastgltf PROPERTIES CXX_SCAN_FOR_MODULES OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	# The installed importer and its bundled JSON decoder live together. Their
	# direct dependencies must resolve there without build-tree loader paths.
	set_target_properties(fastgltf simdjson PROPERTIES
		INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}")
endif()

# --- mikktspace --------------------------------------------------------------
# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_library(mikktspace STATIC External/mikktspace/mikktspace.c External/mikktspace/mikktspace.h)
target_include_directories(mikktspace PUBLIC External/mikktspace)
if(MSVC)
	# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
	target_compile_options(mikktspace PRIVATE /W0) # Disable warnings for external C code
else()
	target_compile_options(mikktspace PRIVATE -w)
endif()

find_package(Threads REQUIRED)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_link_libraries(TerraEngine-Engine
	PUBLIC
		Threads::Threads
		glfw
		Vulkan::Headers
		volk
		GPUOpen::VulkanMemoryAllocator
		nethost
		meshoptimizer
		basisu
		yogacore
		pugixml::pugixml
	PRIVATE
		TerraEnginePhysicsRuntime
		TerraEnginePhysicsJoltRuntime
		TerraEngineAudioRuntime
		$<LINK_LIBRARY:WHOLE_ARCHIVE,TerraEngineNavigationRuntime>
		$<LINK_LIBRARY:WHOLE_ARCHIVE,TerraEngineLocomotionRuntime>
		# Recast/Detour remain private implementation dependencies. The later
		# Navigation backend is the only engine domain permitted to include their
		# headers; no provider include directory reaches installed consumers.
		TerraEngineRecastCore
		TerraEngineDetourCore
		# TEPAK reader dependencies (zstd for decompression, xxhash for hashing)
		libzstd_static
		xxhash
)

# Configure-time guard: select platform or option behavior before generating build files.
if(WIN32)
	# PlatformUtils uses ShellExecuteW/SHGetKnownFolderPath/MiniDumpWriteDump so the engine must
	# link the corresponding Windows SDK libraries explicitly.
	# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
	target_link_libraries(TerraEngine-Engine PRIVATE shell32 ole32 dbghelp)
endif()

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_compile_definitions(TerraEngine-Engine
	PUBLIC
		TERRAENGINE_SHARED
	PRIVATE
		GLFW_DLL
		TERRAENGINE_ENGINE_BUILD
		BASISD_SUPPORT_KTX2=0
		BASISD_SUPPORT_KTX2_ZSTD=0
		# Required by copied TEPAK sources to access xxhash/zstd internal APIs
		XXH_STATIC_LINKING_ONLY
		ZSTD_STATIC_LINKING_ONLY
)

if(BUILD_TESTING)
	# Restrict fault controls to installed correctness-enabled engine builds.
	# Linked Testing binaries share WaterPublication's layout. The observer
	# code and its fault controls remain private to the Testing engine target.
	target_compile_definitions(TerraEngine-Engine PUBLIC TERRAENGINE_TEST_WATER_PUBLICATION_LAYOUT=1)
	# These static libraries compile into the engine and include the same Water
	# types. They do not inherit compile definitions from their final consumer.
	target_compile_definitions(TerraEnginePhysicsRuntime PRIVATE TERRAENGINE_TEST_WATER_PUBLICATION_LAYOUT=1)
	target_compile_definitions(TerraEngineLocomotionRuntime PRIVATE TERRAENGINE_TEST_WATER_PUBLICATION_LAYOUT=1)
	target_compile_definitions(TerraEngine-Engine PRIVATE
		TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION=1
		TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION=1)
	target_sources(TerraEngine-Engine PRIVATE
		Tests/Support/PostProcessing/FrameColorReadback.cpp
		Tests/Support/PostProcessing/GameViewRateWitnessGpu.cpp
		Tests/Support/PostProcessing/GameViewHudRateWitness.cpp
		Tests/Support/PostProcessing/GameViewGraphicsReplayAdmission.cpp
		Tests/Support/PostProcessing/GameViewTemporalReplayPose.cpp
		Tests/Support/PostProcessing/GameViewTemporalReplayCoordinator.cpp
		Tests/Support/PostProcessing/GameViewTemporalReplayProtocol.cpp
		Tests/Support/PostProcessing/GameViewGraphicsNativeEvidence.cpp
		Tests/Support/PostProcessing/GameViewPerformanceTelemetry.cpp
		Tests/Support/PostProcessing/GameViewGraphicsCapture.cpp
		Tests/Support/PostProcessing/RuntimePrecedenceEvidence.cpp
		Tests/Support/Water/WaterEdgeWitness.cpp
		Tests/Support/Water/WaterFineRateMask.cpp
		Tests/Support/Water/WaterFineRateScope.cpp
		Tests/Support/Water/WaterTemporalEventAnchor.cpp
		Tests/Support/Water/WaterPerformanceReadiness.cpp
		Tests/Support/Water/WaterVisibleDepthNormalWitness.cpp
		Tests/Support/Water/WaterVisibleDepthNormalNativeStage.cpp
		Tests/Support/Water/WaterVisibleDepthNormalScope.cpp
		Tests/Support/Water/WaterVisibleDepthNormalResult.cpp
		Tests/Support/Water/WaterCoastMeasurements.cpp
		Tests/Support/Water/WaterWaveEnvelopeMeasurements.cpp
		Tests/Support/Water/WaterEventCoverage.cpp
		Tests/Support/Water/WaterVisibleDepthNormalProbe.cpp
		Tests/Support/Water/WaterPoolPreviewProbe.cpp)
	if(WIN32)
		target_link_libraries(TerraEngine-Engine PRIVATE bcrypt)
	endif()
endif()

set_target_properties(TerraEngine-Engine PROPERTIES
	OUTPUT_NAME "TerraEngine"
	DEBUG_POSTFIX ""
	BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}"
	INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}"
)

# Configure-time guard: select platform or option behavior before generating build files.
if(WIN32)
	# Ensure Windows generates an import library even if individual symbols are
	# not manually decorated; this pairs with the TERRAENGINE_API macro so the
	# launcher can link against the DLL reliably.
	set_target_properties(TerraEngine-Engine PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
	target_compile_options(TerraEngine-Engine PRIVATE
		/FS
		/bigobj
		# Command-line MSVC builds leave /Zc:inline disabled by default. Enabling it
		# for optimized builds prevents unused standard-library COMDAT helpers from
		# being added to the automatic DLL export list and exceeding its 65,535-entry
		# import-library limit without removing any referenced engine API.
		$<$<CONFIG:RelWithDebInfo>:/Zc:inline>
	)
endif()

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Engine PREFIX "TerraEngine-Engine" FILES ${ENGINE_SOURCES} ${ENGINE_HEADERS})
source_group("External/basisu" FILES ${BASISU_SOURCES})

# These no-op catalog targets make shader and tool ownership visible in IDEs
# from the first setup phase. Later tasks add real compiler/install commands,
# while source files remain reviewable in their dedicated repository folders.
add_custom_target(TerraEngine.Animation.Shaders)
if(TERRAENGINE_ANIMATION_SHADER_SOURCES)
	target_sources(TerraEngine.Animation.Shaders PRIVATE ${TERRAENGINE_ANIMATION_SHADER_SOURCES})
	source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Animation PREFIX "Animation Shaders" FILES ${TERRAENGINE_ANIMATION_SHADER_SOURCES})
endif()

if(BUILD_TESTING)
	add_custom_target(TerraEngine.Animation.Tools)
	if(TERRAENGINE_ANIMATION_TOOL_SOURCES)
		target_sources(TerraEngine.Animation.Tools PRIVATE ${TERRAENGINE_ANIMATION_TOOL_SOURCES})
		source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Animation PREFIX "Animation Test Tools" FILES ${TERRAENGINE_ANIMATION_TOOL_SOURCES})
	endif()
endif()

add_custom_target(TerraEngine.VirtualGeometry.Shaders)
if(TERRAENGINE_VIRTUAL_GEOMETRY_SHADER_SOURCES)
	target_sources(TerraEngine.VirtualGeometry.Shaders PRIVATE ${TERRAENGINE_VIRTUAL_GEOMETRY_SHADER_SOURCES})
	source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry PREFIX "Virtual Geometry Shaders" FILES ${TERRAENGINE_VIRTUAL_GEOMETRY_SHADER_SOURCES})
endif()

# Terrain packages are runtime artifacts, not optional IDE organization files.
# Keeping the target in ALL makes both a normal build and `--target install`
# compile every declared stage before CMake tries to copy the packages.
add_custom_target(TerraEngine.Terrain.Shaders ALL)
if(TERRAENGINE_TERRAIN_RUNTIME_SHADER_SOURCES)
	# Visual Studio otherwise assigns its legacy FXCompile rule to HLSL files
	# listed on a target. The bundled DXC/TSPF command below is the authoritative
	# compiler, so keep these entries visible in the IDE without compiling them a
	# second time as shader model 2.0.
	set_source_files_properties(${TERRAENGINE_TERRAIN_RUNTIME_SHADER_SOURCES}
		PROPERTIES HEADER_FILE_ONLY TRUE VS_TOOL_OVERRIDE "None")
	target_sources(TerraEngine.Terrain.Shaders PRIVATE ${TERRAENGINE_TERRAIN_RUNTIME_SHADER_SOURCES})
	source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Terrain PREFIX "Terrain Shaders" FILES ${TERRAENGINE_TERRAIN_RUNTIME_SHADER_SOURCES})
endif()
if(TERRAENGINE_TERRAIN_EDITOR_SHADER_SOURCES)
	set_source_files_properties(${TERRAENGINE_TERRAIN_EDITOR_SHADER_SOURCES}
		PROPERTIES HEADER_FILE_ONLY TRUE VS_TOOL_OVERRIDE "None")
	target_sources(TerraEngine.Terrain.Shaders PRIVATE ${TERRAENGINE_TERRAIN_EDITOR_SHADER_SOURCES})
	source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Editor/Shaders/Terrain PREFIX "Terrain Editor Shaders" FILES ${TERRAENGINE_TERRAIN_EDITOR_SHADER_SOURCES})
endif()

# --- Managed Source ----------------------------------------------------------
# The following files are managed C# source files. CMake will generate the
# .sln and .csproj files for these during the build process if configured.

set(DOTNET_RUNTIME_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/External/dotnet/runtime/src/native/corehost)

# Configure configure.h required by nethost/pal.h
set(CLI_CMAKE_COMMIT_HASH "unknown")
set(CLI_CMAKE_FALLBACK_OS "${TERRAENGINE_DOTNET_FALLBACK_OS}")
set(CLI_CMAKE_PKG_RID "${TERRAENGINE_DOTNET_RID}")
set(CLR_CMAKE_TARGET_OS "${TERRAENGINE_DOTNET_TARGET_OS}")
set(CLR_CMAKE_TARGET_ARCH "x64")
configure_file(
    ${DOTNET_RUNTIME_ROOT}/configure.h.in
    ${CMAKE_BINARY_DIR}/External/dotnet/runtime/src/native/corehost/configure.h
)

# The Unix PAL source includes hostmisc/config.h for small libc feature
# switches. Linux dirent entries expose d_type on supported filesystems, and
# getauxval is available from glibc, so nethost can use the same fast paths as
# the upstream runtime build.
set(HAVE_DIRENT_D_TYPE 1)
set(HAVE_GETAUXVAL 1)
configure_file(
	${DOTNET_RUNTIME_ROOT}/hostmisc/config.h.in
	${CMAKE_BINARY_DIR}/External/dotnet/runtime/src/native/corehost/config.h
)

# Preserve timestamps when the generated version bytes are unchanged. Otherwise
# every configure recompiles nethost and relinks all dependent runtime tools.
# These files remain build-local copies; vendored runtime sources stay intact.
# Generate runtime_version.h required by nethost/utils.h
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/External/dotnet/runtime/src/native/corehost/runtime_version.h CONTENT
"#define RuntimeProductVersion \"10.0.1\"
#define RuntimeBuildVersion \"10.0.1\"
" @ONLY NEWLINE_STYLE LF)

# Generate _version.h required by nethost/utils.cpp (on Windows)
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/External/dotnet/runtime/src/native/corehost/_version.h CONTENT
"#define VER_PRODUCTVERSION_STR \"10.0.1\"
#define VER_FILEVERSION_STR \"10.0.1.0\"
#define VER_PRODUCTVERSION 10,0,1,0
#define VER_FILEVERSION 10,0,1,0
" @ONLY NEWLINE_STYLE LF)

# Generate _version.c required by nethost/utils.cpp on Unix. The upstream
# source embeds this static version string directly, so keep the local file in
# the generated nethost include directory instead of editing vendored sources.
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/External/dotnet/runtime/src/native/corehost/_version.c CONTENT
"static char sccsid[] __attribute__((used)) = \"@(#)Version 10.0.1\";
" @ONLY NEWLINE_STYLE LF)

set(NETHOST_SOURCES
    ${DOTNET_RUNTIME_ROOT}/nethost/nethost.cpp
    ${DOTNET_RUNTIME_ROOT}/hostmisc/trace.cpp
    ${DOTNET_RUNTIME_ROOT}/hostmisc/utils.cpp
    ${DOTNET_RUNTIME_ROOT}/fxr_resolver.cpp
    ${DOTNET_RUNTIME_ROOT}/fxr/fx_ver.cpp
)

# Configure-time guard: select platform or option behavior before generating build files.
if(WIN32)
    list(APPEND NETHOST_SOURCES ${DOTNET_RUNTIME_ROOT}/hostmisc/pal.windows.cpp)
    list(APPEND NETHOST_SOURCES ${DOTNET_RUNTIME_ROOT}/hostmisc/longfile.windows.cpp)
else()
    list(APPEND NETHOST_SOURCES ${DOTNET_RUNTIME_ROOT}/hostmisc/pal.unix.cpp)
endif()

# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_library(nethost STATIC ${NETHOST_SOURCES})
set_target_properties(nethost PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(nethost PUBLIC
    ${DOTNET_RUNTIME_ROOT}
    ${DOTNET_RUNTIME_ROOT}/hostmisc
    ${DOTNET_RUNTIME_ROOT}/nethost
    ${DOTNET_RUNTIME_ROOT}/fxr
    ${DOTNET_RUNTIME_ROOT}/..
    ${CMAKE_BINARY_DIR}/External/dotnet/runtime/src/native/corehost
)
# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_compile_definitions(nethost PUBLIC
    NETHOST_USE_AS_STATIC
)
# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_compile_definitions(nethost PRIVATE
    FEATURE_LIBHOST
)

# Configure-time guard: select platform or option behavior before generating build files.
if(WIN32)
    target_compile_definitions(nethost PRIVATE TARGET_WINDOWS TARGET_AMD64)
elseif(UNIX AND NOT APPLE)
    target_compile_definitions(nethost PRIVATE TARGET_LINUX TARGET_AMD64)
    target_link_libraries(nethost PUBLIC ${CMAKE_DL_LIBS})
endif()

set(MANAGED_CORE_SOURCES
	Engine/Managed/Source/Application.cs
	Engine/Managed/Source/InternalCalls.cs
	Engine/Managed/Source/Log.cs
	Engine/Managed/Source/Object.cs
	Engine/Managed/Source/Component.cs
	Engine/Managed/Source/Transform.cs
	Engine/Managed/Source/WorldCoordinate.cs
	Engine/Managed/Source/Camera.cs
	Engine/Managed/Source/Light.cs
	Engine/Managed/Source/MeshRenderer.cs
	Engine/Managed/Source/Math.cs
	Engine/Managed/Source/Scene.cs
	Engine/Managed/Source/Script.cs
	Engine/Managed/Source/Time.cs
	Engine/Managed/Source/Graphics.cs
	Engine/Managed/Source/UI.cs
	Engine/Managed/Source/SerializationAttributes.cs
	Engine/Managed/Source/Audio/AudioTypes.cs
	Engine/Managed/Source/Audio/Audio.cs
	Engine/Managed/Source/Audio/AudioSource.cs
	Engine/Managed/Source/ScriptReflection.cs
	Engine/Managed/Source/Export/ExportVTable.cs
	${TERRAENGINE_ANIMATION_MANAGED_CORE_SOURCES}
	${TERRAENGINE_NAVIGATION_MANAGED_CORE_SOURCES}
)

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Engine/Managed PREFIX "Engine/Managed" FILES ${MANAGED_CORE_SOURCES})

# Verify and restore every managed dependency through one serialized,
# repository-contained boundary. Individual targets use --no-restore below so
# none of them can consult an ambient user or network NuGet source.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/TerraEngineDotNetSdk.cmake")
terraengine_resolve_bundled_dotnet(
	"${TERRAENGINE_DOTNET_RID}"
	TERRAENGINE_DOTNET_EXECUTABLE
	TERRAENGINE_DOTNET_SDK_ROOT
)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/TerraEngineOfflineNuGet.cmake")
terraengine_add_offline_nuget_restore_target(
	TerraEngine.Managed.Restore
	"${TERRAENGINE_DOTNET_RID}"
)

# Custom target to build the C# project.
# We use 'dotnet build' directly to avoid CMake C# generator limitations (VS only).
set(MANAGED_OUTPUT_DIR "${CMAKE_BINARY_DIR}/Build/Binaries/Managed/$<CONFIG>")
set(EXPORT_GENERATOR_OUTPUT_DIR "${CMAKE_BINARY_DIR}/Build/Intermediate/Managed/TerraEngine.Export.Generator/$<CONFIG>")
add_custom_target(TerraEngine.Managed.Output
	COMMAND ${CMAKE_COMMAND} -E rm -rf "${MANAGED_OUTPUT_DIR}"
	COMMAND ${CMAKE_COMMAND} -E make_directory "${MANAGED_OUTPUT_DIR}"
	COMMENT "Preparing managed publish output directory"
)
add_dependencies(TerraEngine.Managed.Output TerraEngine.Managed.Restore)
add_custom_target(TerraEngine ALL
	COMMAND ${TERRAENGINE_DOTNET_COMMAND} publish
		"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Managed/TerraEngine.csproj"
		${TERRAENGINE_DOTNET_ISOLATION_ARGUMENTS}
		-c $<CONFIG> -r ${TERRAENGINE_DOTNET_RID}
		--self-contained true --no-restore -o "${MANAGED_OUTPUT_DIR}"
	COMMENT "Publishing Managed Assembly: TerraEngine (Self-Contained)"
	SOURCES ${MANAGED_CORE_SOURCES}
)
add_dependencies(TerraEngine TerraEngine.Managed.Output)

# Build the editor-owned Roslyn source generator that gameplay projects compile with.
# The runtime never loads this DLL directly. Instead, the editor stages it into each
# script workspace so Roslyn can emit the export bootstrap code during project builds.
add_custom_target(TerraEngine.Export.Generator ALL
	COMMAND ${CMAKE_COMMAND} -E make_directory "${MANAGED_OUTPUT_DIR}/Analyzers"
	# Send the analyzer output to a CMake-owned directory so Debug, Release, and
	# platform-qualified MSBuild layouts all stage the same DLL path.
	COMMAND ${TERRAENGINE_DOTNET_COMMAND} build
		"${CMAKE_CURRENT_SOURCE_DIR}/Editor/Managed/TerraEngine.Export.Generator/TerraEngine.Export.Generator.csproj"
		${TERRAENGINE_DOTNET_ISOLATION_ARGUMENTS}
		-c $<CONFIG> --no-restore -nologo
		-p:OutDir="${EXPORT_GENERATOR_OUTPUT_DIR}/"
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		"${EXPORT_GENERATOR_OUTPUT_DIR}/TerraEngine.Export.Generator.dll"
		"${MANAGED_OUTPUT_DIR}/Analyzers/TerraEngine.Export.Generator.dll"
	COMMENT "Building Managed Analyzer: TerraEngine.Export.Generator"
	SOURCES
		"${CMAKE_CURRENT_SOURCE_DIR}/Editor/Managed/TerraEngine.Export.Generator/ScriptRegistryGenerator.cs"
		"${CMAKE_CURRENT_SOURCE_DIR}/Editor/Managed/TerraEngine.Export.Generator/TerraEngine.Export.Generator.csproj"
)
add_dependencies(TerraEngine.Export.Generator TerraEngine.Managed.Output)

set(MANAGED_EDITOR_SOURCES
	Editor/Managed/TerraEngine.Editor/Source/EditorApplication.cs
	${TERRAENGINE_ANIMATION_MANAGED_EDITOR_SOURCES}
)

add_custom_target(TerraEngine.Editor.Managed ALL
	# Match the restore boundary's Hexa compatibility properties so publishing
	# the editor cannot re-enable unrelated trim/AOT analyzer work. Serializing
	# MSBuild also keeps the project-reference build deterministic.
	COMMAND ${TERRAENGINE_DOTNET_COMMAND} publish
		"${CMAKE_CURRENT_SOURCE_DIR}/Editor/Managed/TerraEngine.Editor/TerraEngine.Editor.csproj"
		${TERRAENGINE_DOTNET_ISOLATION_ARGUMENTS}
		-c $<CONFIG> -r ${TERRAENGINE_DOTNET_RID}
		--self-contained true --no-restore
		${TERRAENGINE_DOTNET_HEXA_COMPATIBILITY_ARGUMENTS}
		-o "${MANAGED_OUTPUT_DIR}" -m:1
	COMMENT "Publishing Managed Assembly: TerraEngine.Editor (Self-Contained)"
	SOURCES ${MANAGED_EDITOR_SOURCES}
)
add_dependencies(TerraEngine.Editor.Managed TerraEngine.Managed.Output)
add_dependencies(TerraEngine.Editor.Managed TerraEngine)
add_dependencies(TerraEngine.Editor.Managed TerraEngine.Export.Generator)

# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_executable(TerraEngine-Launcher
    ${LAUNCHER_SOURCES}
)
target_include_directories(TerraEngine-Launcher PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Navigation ${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Locomotion)
if(BUILD_TESTING)
	target_compile_definitions(TerraEngine-Launcher PRIVATE TERRAENGINE_APPLICATION_VALIDATION=1)
endif()
set_target_properties(TerraEngine-Launcher PROPERTIES
	BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}"
	INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}"
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_link_libraries(TerraEngine-Launcher
    PRIVATE
        TerraEngine-Engine
)

# The launcher resolves the exported NativeAOT gameplay ABI relative to its
# own executable. Keep that platform-specific filename in CMake beside the
# export build-profile convention so installed Windows and Linux launchers do
# not depend on source, editor, or build-tree paths at runtime.
target_compile_definitions(TerraEngine-Launcher
	PRIVATE
		TERRAENGINE_MANAGED_RUNTIME_LIBRARY="${TERRAENGINE_MANAGED_RUNTIME_LIBRARY}"
)

if(BUILD_TESTING)
	# Only the test-built launcher exposes the bounded installed capture fixtures.
	target_sources(TerraEngine-Launcher PRIVATE
		Tests/Tools/PostProcessing/PostProcessColorRuntimeFixture.cpp
		Tests/Tools/PostProcessing/PostProcessAuthoringRuntimeFixture.cpp
		Tests/Tools/PostProcessing/PostProcessTemporalRuntimeFixture.cpp)
	target_include_directories(TerraEngine-Launcher PRIVATE
		"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/PostProcessing"
		"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Support")
	target_compile_definitions(TerraEngine-Launcher PRIVATE TERRAENGINE_POST_PROCESS_COLOR_FIXTURE=1)
	target_link_libraries(TerraEngine-Launcher PRIVATE TerraEngineCaptureDecodeAssertions)
	if(WIN32)
		target_link_libraries(TerraEngine-Launcher PRIVATE bcrypt)
	endif()
endif()

add_dependencies(TerraEngine-Launcher
	TerraEngineMeshCompiler
	TerraEngineTextureCompiler
	TerraEngineModelPackageCompiler
	TerraEngineShaderCompiler
)

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR}/Launcher PREFIX "TerraEngine-Launcher" FILES ${LAUNCHER_SOURCES})

# --- Editor Tools ------------------------------------------------------------
# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_executable(TerraEngineMeshCompiler
	Editor/TerraEngineMeshCompiler.cpp
	Editor/AssetCompilers/MeshCompiler.cpp
	# The skinned canonical rewriter validates and decodes staged TEMFPRD1
	# blocks before rebuilding their directory, so this tool owns the shared
	# bounded production codec implementation.
	Engine/Resource/VirtualGeometryCodec.cpp
	${TERRAENGINE_VIRTUAL_GEOMETRY_ASSET_COMPILER_SOURCES}
)

# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_executable(TerraEngineTextureCompiler
	Editor/TerraEngineTextureCompiler.cpp
	Editor/AssetCompilers/TextureCompiler.cpp
)

# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_executable(TerraEngineModelPackageCompiler
	Editor/TerraEngineModelPackageCompiler.cpp
	Editor/AssetCompilers/ModelPackageImportTypes.cpp
	Editor/AssetCompilers/ModelPackageImporter.cpp
	Editor/AssetCompilers/FbxPackageImporter.cpp
	Editor/AssetCompilers/GltfImportTypes.cpp
	Editor/AssetCompilers/GltfPackageImporter.cpp
	Editor/AssetCompilers/MaterialAssetWriter.cpp
	Editor/AssetCompilers/MeshCompiler.cpp
	Editor/AssetCompilers/TextureCompiler.cpp
	Editor/TerraEngine-Editor/Assets/AssetImportResult.cpp
	${TERRAENGINE_ANIMATION_ASSET_COMPILER_SOURCES}
	${TERRAENGINE_VIRTUAL_GEOMETRY_ASSET_COMPILER_SOURCES}
)

# Target boundary: this declaration defines one buildable unit and its install/runtime behavior.
add_executable(TerraEngineShaderCompiler
	Editor/TerraEngineShaderCompiler.cpp
	Editor/AssetCompilers/ShaderCompiler.cpp
)

# Terrain shaders are engine-owned artifacts, so compile them during the normal
# build with the same self-contained DXC and TSPF compiler used by installation.
# Keeping one output per source gives Ninja precise incremental dependencies and
# lets shader compilation run concurrently with unrelated C++ translation units.
set(TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR
	"${CMAKE_CURRENT_BINARY_DIR}/Build/Intermediate/TerrainShaders/$<CONFIG>")
set(TERRAENGINE_TERRAIN_COMPILED_SHADERS)
if(WIN32)
	set(TERRAENGINE_DXC_PATH "${CMAKE_SOURCE_DIR}/External/dxc/windows/bin/x64/dxc.exe")
else()
	set(TERRAENGINE_DXC_PATH "${CMAKE_SOURCE_DIR}/External/dxc/linux/bin/dxc")
endif()

function(terraengine_add_terrain_shader source_file output_name stage)
	set(_terrain_shader_output "${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}/${output_name}")
	add_custom_command(
		OUTPUT "${_terrain_shader_output}"
		COMMAND ${CMAKE_COMMAND} -E make_directory "${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}"
		COMMAND $<TARGET_FILE:TerraEngineShaderCompiler>
			-i "${CMAKE_CURRENT_SOURCE_DIR}/${source_file}"
			-o "${_terrain_shader_output}"
			-s "${stage}"
			--dxc "${TERRAENGINE_DXC_PATH}"
		DEPENDS
			TerraEngineShaderCompiler
			"${CMAKE_CURRENT_SOURCE_DIR}/${source_file}"
			"${TERRAENGINE_DXC_PATH}"
		COMMENT "Compiling terrain shader ${source_file}"
		VERBATIM
	)
	list(APPEND TERRAENGINE_TERRAIN_COMPILED_SHADERS "${_terrain_shader_output}")
	set(TERRAENGINE_TERRAIN_COMPILED_SHADERS
		"${TERRAENGINE_TERRAIN_COMPILED_SHADERS}" PARENT_SCOPE)
endfunction()

terraengine_add_terrain_shader(
	Engine/Shaders/Terrain/TerrainVisibility.task.hlsl TerrainVisibility.task.tspf ts)
terraengine_add_terrain_shader(
	Engine/Shaders/Terrain/TerrainVisibility.mesh.hlsl TerrainVisibility.mesh.tspf ms)
terraengine_add_terrain_shader(
	Engine/Shaders/Terrain/TerrainVisibility.frag.hlsl TerrainVisibility.frag.tspf ps)
terraengine_add_terrain_shader(
	Engine/Shaders/Terrain/TerrainSurface.comp.hlsl TerrainSurface.comp.tspf cs)
terraengine_add_terrain_shader(
	Editor/Shaders/Terrain/TerrainBrushPreview.vert.hlsl TerrainBrushPreview.vert.tspf vs)
terraengine_add_terrain_shader(
	Editor/Shaders/Terrain/TerrainBrushPreview.frag.hlsl TerrainBrushPreview.frag.tspf ps)

set(TERRAENGINE_TERRAIN_COMPILED_RUNTIME_SHADERS
	"${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}/TerrainVisibility.task.tspf"
	"${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}/TerrainVisibility.mesh.tspf"
	"${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}/TerrainVisibility.frag.tspf"
	"${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}/TerrainSurface.comp.tspf")
set(TERRAENGINE_TERRAIN_COMPILED_EDITOR_SHADERS
	"${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}/TerrainBrushPreview.vert.tspf"
	"${TERRAENGINE_TERRAIN_COMPILED_SHADER_DIR}/TerrainBrushPreview.frag.tspf")

add_custom_target(TerraEngine.Terrain.ShaderCompile
	DEPENDS ${TERRAENGINE_TERRAIN_COMPILED_SHADERS})
add_dependencies(TerraEngine.Terrain.Shaders TerraEngine.Terrain.ShaderCompile)

# The collider compiler is deliberately headless. It links the same engine and
# pinned Jolt 5.6 backend used at runtime, so editor and CI cooks cannot drift.
add_executable(TerraEnginePhysicsColliderCompiler
	Editor/TerraEnginePhysicsColliderCompiler.cpp
	Editor/AssetCompilers/PhysicsColliderCompiler.cpp
)
target_include_directories(TerraEnginePhysicsColliderCompiler
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
)
target_link_libraries(TerraEnginePhysicsColliderCompiler PRIVATE TerraEngine-Engine)
if(MSVC)
	target_compile_options(TerraEnginePhysicsColliderCompiler PRIVATE /FS)
endif()

# Audio cooking is a deterministic headless tool. It retains validated WAV/Ogg
# payloads inside provider-neutral TEAF envelopes for editor and export builds.
add_executable(TerraEngineAudioClipCompiler
	Editor/TerraEngineAudioClipCompiler.cpp
	Editor/AssetCompilers/AudioClipCompiler.cpp
)
target_include_directories(TerraEngineAudioClipCompiler PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	${CMAKE_CURRENT_SOURCE_DIR}/Engine
	${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
)
target_link_libraries(TerraEngineAudioClipCompiler PRIVATE TerraEngine-Engine)
if(MSVC)
	target_compile_options(TerraEngineAudioClipCompiler PRIVATE /FS)
endif()

if(BUILD_TESTING)
	# These runners produce test evidence and exercise installed-runtime
	# contracts. Production-only configurations do not need to build them.
	add_executable(TerraEngine-LocomotionFixtureMaterializer
		Tests/Tools/Locomotion/LocomotionFixtureMaterializer.cpp
		Editor/AssetCompilers/AnimationClipCompiler.cpp
	)
	target_include_directories(TerraEngine-LocomotionFixtureMaterializer PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
	)
	target_link_libraries(TerraEngine-LocomotionFixtureMaterializer PRIVATE TerraEngine-Engine)
	if(MSVC)
		target_compile_options(TerraEngine-LocomotionFixtureMaterializer PRIVATE /FS /bigobj)
	endif()
	add_executable(TerraEngineAudioStressRunner
		Tests/Tools/Audio/AudioStressRunner.cpp
	)
	target_include_directories(TerraEngineAudioStressRunner PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
	)
	target_link_libraries(TerraEngineAudioStressRunner PRIVATE TerraEngine-Engine)
	if(MSVC)
		target_compile_options(TerraEngineAudioStressRunner PRIVATE /FS)
	endif()

	# This installed-runtime probe exercises the public physics boundary with the
	# exact 10,000-query batch limit and a dense command workload.
	add_executable(TerraEnginePhysicsGameplayStress
		Tests/Tools/Physics/PhysicsGameplayStress.cpp
	)
	target_include_directories(TerraEnginePhysicsGameplayStress
		PRIVATE
			${CMAKE_CURRENT_SOURCE_DIR}/Engine
	)
	target_link_libraries(TerraEnginePhysicsGameplayStress PRIVATE TerraEngine-Engine)
	if(MSVC)
		target_compile_options(TerraEnginePhysicsGameplayStress PRIVATE /FS)
	endif()

	# This measurement-only executable uses the public backend boundary to produce
	# cross-revision physics evidence without changing production runtime settings.
	add_executable(TerraEnginePhysicsOptimizationBenchmark
		Tests/Tools/Physics/PhysicsOptimizationBenchmark.cpp
	)
	target_include_directories(TerraEnginePhysicsOptimizationBenchmark
		PRIVATE
			${CMAKE_CURRENT_SOURCE_DIR}/Engine
	)
	target_link_libraries(TerraEnginePhysicsOptimizationBenchmark PRIVATE TerraEngine-Engine)
	target_compile_definitions(TerraEnginePhysicsOptimizationBenchmark
		PRIVATE
			TERRAENGINE_PHYSICS_OPTIMIZED_RUNTIME=1
	)
	if(MSVC)
		target_compile_options(TerraEnginePhysicsOptimizationBenchmark PRIVATE /FS)
	endif()

	# This fixture covers constraint and virtual-character contracts through the
	# provider-neutral backend request boundary.
	add_executable(TerraEnginePhysicsConstraintCharacterStress
		Tests/Tools/Physics/PhysicsConstraintCharacterStress.cpp
	)
	target_include_directories(TerraEnginePhysicsConstraintCharacterStress
		PRIVATE
			${CMAKE_CURRENT_SOURCE_DIR}/Engine
	)
	target_link_libraries(TerraEnginePhysicsConstraintCharacterStress PRIVATE TerraEngine-Engine)
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		# These installed tools all live at Tests/Tools/<category>; reach the
		# shared bundled engine without an inherited LD_LIBRARY_PATH.
		set_target_properties(TerraEngine-LocomotionFixtureMaterializer
			TerraEngineAudioStressRunner TerraEnginePhysicsGameplayStress
			TerraEnginePhysicsOptimizationBenchmark TerraEnginePhysicsConstraintCharacterStress
			PROPERTIES INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}/../../../Engine")
	endif()
	if(MSVC)
		target_compile_options(TerraEnginePhysicsConstraintCharacterStress PRIVATE /FS)
	endif()

	# The animation soak driver launches this engine-linked process in bounded
	# slices while exercising production animation storage and publication code.
	add_executable(TerraEngineAnimationSoakRunner
		Tests/Tools/Animation/AnimationSoakRunner.cpp
	)
	target_include_directories(TerraEngineAnimationSoakRunner
		PRIVATE
			${CMAKE_CURRENT_SOURCE_DIR}/Engine
	)
	target_link_libraries(TerraEngineAnimationSoakRunner PRIVATE TerraEngine-Engine)
	if(MSVC)
		target_compile_options(TerraEngineAnimationSoakRunner PRIVATE /FS)
		target_link_libraries(TerraEngineAnimationSoakRunner PRIVATE Psapi)
	else()
		set_target_properties(TerraEngineAnimationSoakRunner PROPERTIES
			BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}"
			INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}/../../../Engine"
		)
	endif()
endif()

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_include_directories(TerraEngineMeshCompiler
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_link_libraries(TerraEngineMeshCompiler
	PRIVATE
		meshoptimizer
		assimp::assimp
		mikktspace
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_include_directories(TerraEngineTextureCompiler
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/encoder
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/transcoder
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/zstd
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_link_libraries(TerraEngineTextureCompiler
	PRIVATE
		basisu
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_include_directories(TerraEngineModelPackageCompiler
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Assets
		${CMAKE_CURRENT_SOURCE_DIR}/External/json/single_include
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/encoder
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/transcoder
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/zstd
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_link_libraries(TerraEngineModelPackageCompiler
	PRIVATE
		# Animation package cooking serializes the same validated skeleton/clip
		# contracts and codec views used at runtime. Linking the engine keeps one
		# implementation of those binary rules instead of duplicating them here.
		TerraEngine-Engine
		assimp::assimp
		fastgltf::fastgltf
		meshoptimizer
		mikktspace
		basisu
)

if(WIN32)
	# The build-tree compiler and fixture baker share this directory. Refresh
	# both importer DLLs so Windows cannot load an older copy beside them.
	add_custom_command(TARGET TerraEngineModelPackageCompiler POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"$<TARGET_FILE:fastgltf>"
			"$<TARGET_FILE:simdjson>"
			"$<TARGET_FILE_DIR:TerraEngineModelPackageCompiler>"
		VERBATIM)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	# This compiler is installed beside the editor and again under Tests/Editor.
	# Local owners serve the editor copy; the deeper test copy reaches that same
	# complete editor dependency bundle without duplicating large native owners.
	set_target_properties(TerraEngineModelPackageCompiler PROPERTIES
		INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH};${TERRAENGINE_LOCAL_RPATH}/../../Editor")
endif()

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_include_directories(TerraEngineShaderCompiler
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
)

# --- ImGui -------------------------------------------------------------------
set(IMGUI_STATIC "no" CACHE STRING "Build cimgui shared" FORCE)
set(IMGUI_WCHAR32 OFF CACHE BOOL "Use 32-bit WCHAR" FORCE)
set(CIMGUI_VARGS0 1 CACHE STRING "CIMGUI VARGS0" FORCE)

add_subdirectory(External/cimgui)

# Ensure cimgui exports C++ ImGui symbols so TerraEngine-Editor can use them.
# Also clear postfixes so managed wrappers can find the runtime library by its expected name.
set_target_properties(cimgui PROPERTIES
	DEBUG_POSTFIX ""
	PREFIX ""
	BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}"
	INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}"
)

# Resolve 'inconsistent dll linkage' properly by compiling backends and ImGuizmo
# into the cimgui.dll itself instead of the Editor.
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/External/cimgui/imgui)

target_sources(cimgui PRIVATE
	# ImGuizmo 1.10 groups the library sources under src/.
	External/ImGuizmo/src/ImGuizmo.cpp
	${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
	${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_include_directories(cimgui PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}
	External/ImGuizmo/src
	${IMGUI_DIR}/backends
)

if(WIN32)
	# Windows keeps explicit import/export declarations so the editor and
	# managed wrapper consume the same DLL ABI as before.
	target_compile_definitions(cimgui
		PRIVATE
			"IMGUI_API=__declspec(dllexport)"
			"IMGUI_IMPL_API=extern \"C\" __declspec(dllexport)"
			IMGUI_IMPL_VULKAN_NO_PROTOTYPES
	)
	target_compile_definitions(cimgui INTERFACE
			"IMGUI_API=__declspec(dllimport)"
			"IMGUI_IMPL_API=extern \"C\" __declspec(dllimport)"
	)
else()
	# GCC/Clang do not understand __declspec; default visibility is enough for
	# the Linux shared object built from the vendored cimgui sources.
	target_compile_definitions(cimgui
		PRIVATE
			"IMGUI_API="
			"IMGUI_IMPL_API=extern \"C\""
			IMGUI_IMPL_VULKAN_NO_PROTOTYPES
	)
	target_compile_definitions(cimgui INTERFACE
			"IMGUI_API="
			"IMGUI_IMPL_API=extern \"C\""
	)
endif()

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_link_libraries(cimgui glfw Vulkan::Headers)
if(UNIX AND NOT APPLE)
	# The vendored ImGui GLFW backend calls X11 functions through GLFW native
	# access on Linux, so cimgui must link libX11 explicitly for editor links.
	find_package(X11 REQUIRED)
	target_link_libraries(cimgui X11::X11)
endif()

set_target_properties(glfw PROPERTIES DEBUG_POSTFIX "")

# --- Editor ------------------------------------------------------------------
set(IMGUI_FILE_DIALOG_DIR ${CMAKE_CURRENT_SOURCE_DIR}/External/ImGuiFileDialog)

# The editor, headless command, and editor tests share exactly one export
# implementation. Keeping filesystem publication and validation in this
# UI-independent library prevents entry-point drift.
add_library(TerraEngine-ExportSupport STATIC
	Editor/AssetCompilers/ModelPackageImportTypes.cpp
	Editor/TerraEngine-Editor/Assets/AssetImportResult.cpp
	Editor/Export/BuildProfile.cpp
	Editor/Export/AnimationExportDependencies.cpp
	Editor/Export/NavigationExportDependencies.cpp
	Editor/Export/ExportEvidence.cpp
	Editor/Export/ExportOutputTransaction.cpp
	Editor/Export/ExportPackageValidator.cpp
	Editor/Export/ExportPipeline.cpp
	Editor/Export/EditorExportOperationController.cpp
	Editor/Export/ExportRuntimeLayout.cpp
	Editor/Export/ExportScriptBindingRewriter.cpp
	Editor/Export/ExportTypes.cpp
	Editor/Export/ExportValidator.cpp
	Editor/Export/NativeAotProjectWorkspace.cpp
	Editor/Export/TepakPackager.cpp
	Editor/Export/archive/ArchiveSerialization.cpp
	Editor/Export/archive/ExtentReader.cpp
	Editor/Export/archive/PackagingRequest.cpp
	Editor/Export/archive/PackPlanner.cpp
	Editor/Export/archive/PackReader.cpp
	Editor/Export/archive/PackWriter.cpp
	Editor/Export/codec/CodecProvider.cpp
	Editor/Export/io/PathNormalizer.cpp
	Editor/Export/io/ExtractionDestination.cpp
	Editor/Export/validation/PackValidator.cpp
	Editor/Export/validation/AnimationPackValidator.cpp
)
target_include_directories(TerraEngine-ExportSupport
	PUBLIC
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/Export
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Assets
)
target_compile_features(TerraEngine-ExportSupport PUBLIC cxx_std_20)
target_compile_definitions(TerraEngine-ExportSupport
	PRIVATE
		$<$<BOOL:${BUILD_TESTING}>:TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION=1>
		XXH_STATIC_LINKING_ONLY
		ZSTD_STATIC_LINKING_ONLY
)
if(MSVC)
	target_compile_options(TerraEngine-ExportSupport PRIVATE /FS)
endif()
target_link_libraries(TerraEngine-ExportSupport
	PUBLIC
		TerraEngine-Engine
	PRIVATE
		libzstd_static
		xxhash
)

add_executable(TerraEngine-Export
	Tools/HeadlessExport/HeadlessExportCommandLine.cpp
	Tools/HeadlessExport/Main.cpp
)
target_include_directories(TerraEngine-Export PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR}/Tools/HeadlessExport
)
target_compile_features(TerraEngine-Export PRIVATE cxx_std_20)
target_link_libraries(TerraEngine-Export PRIVATE TerraEngine-ExportSupport)
set_target_properties(TerraEngine-Export PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
	BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}"
	INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}"
)
if(MSVC)
	target_compile_options(TerraEngine-Export PRIVATE /FS)
endif()
if(WIN32)
	add_custom_command(TARGET TerraEngine-Export POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			$<TARGET_RUNTIME_DLLS:TerraEngine-Export>
			$<TARGET_FILE_DIR:TerraEngine-Export>
		COMMAND_EXPAND_LISTS
	)
endif()
add_dependencies(TerraEngine-Export TerraEngineModelPackageCompiler TerraEngine-Launcher)

add_executable(TerraEngine-Editor
	Editor/TerraEngine-Editor/Core/EditorMain.cpp
	Editor/TerraEngine-Editor/Core/EditorCommandLine.cpp
	Editor/TerraEngine-Editor/Core/EditorRuntimeLayout.cpp
	Editor/TerraEngine-Editor/Core/EditorSystem.cpp
	Editor/TerraEngine-Editor/Core/EditorStartupRendererConfiguration.cpp
	Editor/TerraEngine-Editor/Core/CheckedImGuiVulkanBridge.cpp
	Editor/TerraEngine-Editor/Core/ViewportTextureRegistry.cpp
	Editor/TerraEngine-Editor/Automation/EditorAutomationService.cpp
	Editor/TerraEngine-Editor/Automation/RendererScratchDiagnostics.cpp
	Editor/TerraEngine-Editor/Automation/EditorAutomationRegistry.cpp
	Editor/TerraEngine-Editor/Automation/EditorAutomationTransaction.cpp
	Editor/TerraEngine-Editor/Automation/EditorAutomationJobService.cpp
	Editor/TerraEngine-Editor/Automation/EditorAutomationLogStore.cpp
	Editor/TerraEngine-Editor/Automation/EditorAutomationIdempotencyStore.cpp
	Editor/TerraEngine-Editor/Automation/EditorMcpBridge.cpp
	Editor/TerraEngine-Editor/Automation/EditorMcpTransport.cpp
	Editor/TerraEngine-Editor/Automation/Providers/AutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/ProjectSceneAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/AssetPrefabAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/ScriptBuildAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/EditorDiagnosticsAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/HistoryPlayModeAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/AuthoringAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/PhysicsAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/AudioAutomationProvider.cpp
	Editor/TerraEngine-Editor/Automation/Providers/NavigationAutomationProvider.cpp
	Editor/TerraEngine-Editor/Subsystems/ProjectHubSubsystem.cpp
	Editor/TerraEngine-Editor/Subsystems/MainEditorSubsystem.cpp
	# These production authoring paths are also linked by the real-editor review harness.
	Editor/TerraEngine-Editor/Subsystems/PrefabInstanceReset.cpp
	Editor/TerraEngine-Editor/Subsystems/EditorClosePolicy.cpp
	Editor/TerraEngine-Editor/Subsystems/PrefabAuthoringSubsystem.cpp
	Editor/TerraEngine-Editor/Subsystems/ScriptCompilationSubsystem.cpp
	Editor/TerraEngine-Editor/Subsystems/UndoRedoSystem.cpp
	Editor/TerraEngine-Editor/Project/EditorPreferencesStorage.cpp
	Editor/TerraEngine-Editor/Project/ProjectManager.cpp
	Editor/TerraEngine-Editor/Project/ManagedReadinessManifest.cpp
	Editor/TerraEngine-Editor/Project/ScriptWorkspaceService.cpp
	Editor/TerraEngine-Editor/Assets/AssetDatabase.cpp
	Editor/TerraEngine-Editor/Assets/FileWatcher.cpp
	Editor/TerraEngine-Editor/Profiling/EditorProfilerService.cpp
	Editor/TerraEngine-Editor/Profiling/ProfilerCaptureStore.cpp
	Editor/TerraEngine-Editor/Framework/EditorWindow.cpp
	Editor/TerraEngine-Editor/Windows/HierarchyWindow.cpp
	Editor/TerraEngine-Editor/Windows/InspectorWindow.cpp
	Editor/TerraEngine-Editor/Windows/WaterAuthoringHandles.cpp
	Editor/TerraEngine-Editor/Windows/WaterAuthoringControls.cpp
	Editor/TerraEngine-Editor/Windows/WaterOutdoorAuthoringControls.cpp
	Editor/TerraEngine-Editor/Windows/WaterWaveAuthoringControls.cpp
	Editor/TerraEngine-Editor/Windows/WaterQualityControls.cpp
	Editor/TerraEngine-Editor/Windows/WaterInteractionSourceControls.cpp
	Editor/TerraEngine-Editor/Windows/WaterOutdoorAuthoringHandles.cpp
	Editor/TerraEngine-Editor/Windows/ProjectBrowserWindow.cpp
	Editor/TerraEngine-Editor/Windows/GameViewWindow.cpp
	Editor/TerraEngine-Editor/Windows/SceneViewOrientationWidget.cpp
	Editor/TerraEngine-Editor/Windows/SceneViewCameraState.cpp
	Editor/TerraEngine-Editor/Windows/SceneViewMarkerPipeline.cpp
	Editor/TerraEngine-Editor/Windows/SceneViewOverlayIcons.cpp
	Editor/TerraEngine-Editor/Windows/SceneViewOverlayMarkers.cpp
	Editor/TerraEngine-Editor/Windows/SceneViewOverlayTypes.cpp
	Editor/TerraEngine-Editor/Windows/SceneViewWindow.cpp
	Editor/TerraEngine-Editor/Windows/NavigationWindow.cpp
	Editor/TerraEngine-Editor/Navigation/NavigationInspectorSupport.cpp
	Editor/TerraEngine-Editor/Locomotion/LocomotionInspectorSupport.cpp
	Editor/TerraEngine-Editor/Automation/Providers/LocomotionAutomationProvider.cpp
	Editor/TerraEngine-Editor/Navigation/NavigationSceneOverlay.cpp
	Editor/TerraEngine-Editor/Navigation/NavigationAuthoringTransactions.cpp
	Editor/TerraEngine-Editor/Windows/BuildProfilesWindow.cpp
	Editor/TerraEngine-Editor/Windows/ProfilerWindow.cpp
	Editor/TerraEngine-Editor/Windows/PhysicsDiagnosticsWindow.cpp
	Editor/TerraEngine-Editor/Windows/AudioMixerWindow.cpp
	Editor/TerraEngine-Editor/Windows/AudioDiagnosticsWindow.cpp
	Editor/TerraEngine-Editor/Windows/SchedulerDiagnosticsWindow.cpp
	Editor/TerraEngine-Editor/Windows/ResourceResidencyWindow.cpp
	Editor/TerraEngine-Editor/Windows/UIBuilderWindow.cpp
	Editor/TerraEngine-Editor/Windows/ProjectSettingsWindow.cpp
	Editor/TerraEngine-Editor/Windows/PreferencesWindow.cpp
	Editor/AssetCompilers/MeshCompiler.cpp
	Editor/AssetCompilers/TextureCompiler.cpp
	Editor/AssetCompilers/ShaderCompiler.cpp
	Editor/AssetCompilers/ModelPackageImporter.cpp
	Editor/AssetCompilers/FbxPackageImporter.cpp
	Editor/AssetCompilers/GltfImportTypes.cpp
	Editor/AssetCompilers/GltfPackageImporter.cpp
	Editor/AssetCompilers/MaterialAssetWriter.cpp
	Editor/AssetCompilers/PhysicsColliderCompiler.cpp
	Editor/AssetCompilers/PhysicsMaterialAssetWriter.cpp
	Editor/AssetCompilers/AudioClipCompiler.cpp
	Editor/AssetCompilers/NavigationGeometryCompiler.cpp
	Editor/AssetCompilers/NavigationGeometryCompiler.h
	${IMGUI_FILE_DIALOG_DIR}/ImGuiFileDialog.cpp
	${TERRAENGINE_ANIMATION_EDITOR_SOURCES}
	${TERRAENGINE_VIRTUAL_GEOMETRY_ASSET_COMPILER_SOURCES}
	${TERRAENGINE_TERRAIN_EDITOR_SOURCES}
)

# The tool compiles the bounded codec directly, so its exported result types
# are local definitions rather than imports from TerraEngine.dll.
target_compile_definitions(TerraEngineMeshCompiler PRIVATE TERRAENGINE_ENGINE_BUILD)
set_target_properties(TerraEngine-Editor PROPERTIES
	BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}"
	INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}"
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_include_directories(TerraEngine-Editor
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Navigation
		${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Locomotion
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Core
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Subsystems
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Project
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Assets
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Profiling
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
		${CMAKE_CURRENT_SOURCE_DIR}/External/ImGuizmo/src
		${IMGUI_FILE_DIALOG_DIR}
		${IMGUI_DIR}/backends
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/encoder
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/transcoder
		${CMAKE_CURRENT_SOURCE_DIR}/External/basisu/zstd
		# Export pipeline and copied TEPAK writer sources
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/Export
)

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_compile_definitions(TerraEngine-Editor PRIVATE
	$<$<BOOL:${BUILD_TESTING}>:TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION=1>
	IMGUI_IMPL_VULKAN_NO_PROTOTYPES
	USE_STD_FILESYSTEM
	GLM_ENABLE_EXPERIMENTAL
	BASISU_SUPPORT_ENCODING=1
	# Required by copied TEPAK sources for export asset packaging
	XXH_STATIC_LINKING_ONLY
	ZSTD_STATIC_LINKING_ONLY
)

if(BUILD_TESTING)
	# The disposable installed C# fixture shares the actual Game View popup.
	target_sources(TerraEngine-Editor PRIVATE Tests/Support/PostProcessing/EditorPrecedenceBridge.cpp)
	target_compile_definitions(TerraEngine-Editor PRIVATE TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION=1)
endif()

# Configure-time guard: select platform or option behavior before generating build files.
if(MSVC)
	# The editor target builds large automation/diagnostic translation units.
	# /bigobj keeps their COFF section count valid, while /FS avoids transient
	# parallel PDB write races on Windows.
	# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
	target_compile_options(TerraEngine-Editor PRIVATE /FS /bigobj)
endif()

# Target setting: keep include paths, compile options, and linked libraries local to the target that needs them.
target_link_libraries(TerraEngine-Editor
	PRIVATE
		TerraEngine-Engine
		TerraEngine-ExportSupport
		cimgui
		glfw
		Vulkan::Headers
		assimp::assimp
		fastgltf::fastgltf
		meshoptimizer
		mikktspace
		basisu
		# TEPAK writer dependencies for export asset packaging
		libzstd_static
		xxhash
)

if(WIN32)
	# Deployment rule: editor-only runtime DLLs, such as fastgltf, must sit beside
	# TerraEngine-Editor.exe in developer builds so launch/test flows do not rely
	# on PATH or globally installed binaries.
	add_custom_command(TARGET TerraEngine-Editor POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			# TerraEngine.dll is already emitted beside the editor. Copying it onto
			# itself fails with newer CMake/MSVC launchers, so only deploy the other
			# runtime dependencies discovered from the target graph.
			$<FILTER:$<TARGET_RUNTIME_DLLS:TerraEngine-Editor>,EXCLUDE,.*[\\/]TerraEngine\\.dll$>
			$<TARGET_FILE_DIR:TerraEngine-Editor>
		COMMAND_EXPAND_LISTS
	)

	# Windows CNG supplies the OS SHA256 API used by owned native evidence seals.
	target_link_libraries(TerraEngine-Editor PRIVATE ws2_32 bcrypt)
endif()

add_dependencies(TerraEngine-Editor TerraEngineModelPackageCompiler TerraEngineMeshCompiler TerraEngineTextureCompiler TerraEngineShaderCompiler TerraEnginePhysicsColliderCompiler)

if(BUILD_TESTING)
	# The integration tests drive owned sessions at the protected editor boundary.
	target_sources(TerraEngine-Editor PRIVATE
		Tests/Support/RendererEfficiency/Editor/EditorRendererEfficiencyValidation.cpp
		Tests/Support/RendererEfficiency/Editor/RendererEfficiencyFixtureBindings.cpp
		Tests/Support/RendererEfficiency/Editor/RendererEfficiencyScenePublication.cpp
		Tests/Support/RendererEfficiency/Editor/RendererEfficiencyEvidenceExport.cpp
		Tests/Support/RendererEfficiency/Editor/RendererEfficiencyInstallIdentity.cpp)
	target_compile_definitions(TerraEngine-Editor PRIVATE TERRAENGINE_APPLICATION_VALIDATION=1)
endif()

if(BUILD_TESTING AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${TERRAENGINE_TERRAIN_STRESS_SOURCE}")
	add_executable(TerraEngineTerrainTransactionStress ${TERRAENGINE_TERRAIN_STRESS_SOURCE})
	target_include_directories(TerraEngineTerrainTransactionStress PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR})
	target_link_libraries(TerraEngineTerrainTransactionStress PRIVATE TerraEngine-Engine)
	set_target_properties(TerraEngineTerrainTransactionStress PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		# Installed terrain transactions share the same central engine owner as
		# the other Tests/Tools executables, three directories above this tool.
		set_target_properties(TerraEngineTerrainTransactionStress PROPERTIES
			INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}/../../../Engine")
	endif()
	if(MSVC)
		target_compile_options(TerraEngineTerrainTransactionStress PRIVATE /FS)
	endif()
endif()
if(BUILD_TESTING)
	add_executable(TerraEngineTerrainFixtureGenerator ${TERRAENGINE_TERRAIN_FIXTURE_SOURCE})
	add_executable(TerraEngineTerrainBenchmark ${TERRAENGINE_TERRAIN_BENCHMARK_SOURCE})
	set_target_properties(TerraEngineTerrainFixtureGenerator TerraEngineTerrainBenchmark PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
	if(MSVC)
		target_compile_options(TerraEngineTerrainFixtureGenerator PRIVATE /FS)
		target_compile_options(TerraEngineTerrainBenchmark PRIVATE /FS)
	endif()
endif()

if(BUILD_TESTING)
	# Test targets live under one repository-level Tests tree while preserving
	# separate engine/editor executables for focused CTest labels.
	include(Tests/Support/NativeTestCoverage.cmake)
	add_subdirectory(Tests/Engine)
	add_subdirectory(Tests/Editor)
endif()

# Windows removes the legacy MAX_PATH limit only when both the operating-system
# policy and the executable manifest opt in. Apply one reviewed manifest to
# every TerraEngine process that can read, cook, stage, export, or validate a
# project so a deep checkout behaves the same as a short checkout.
if(WIN32 AND MSVC)
	set(TERRAENGINE_WINDOWS_LONG_PATH_MANIFEST
		"${CMAKE_CURRENT_SOURCE_DIR}/cmake/TerraEngine.Windows.manifest")
	set(TERRAENGINE_WINDOWS_LONG_PATH_TARGETS
		TerraEngine-Launcher
		TerraEngineMeshCompiler
		TerraEngineTextureCompiler
		TerraEngineModelPackageCompiler
		TerraEngineShaderCompiler
		TerraEnginePhysicsColliderCompiler
		TerraEngine-Export
		TerraEngine-Editor
	)
	if(BUILD_TESTING)
		list(APPEND TERRAENGINE_WINDOWS_LONG_PATH_TARGETS
			TerraEnginePhysicsGameplayStress
			TerraEnginePhysicsConstraintCharacterStress
			TerraEngineAnimationSoakRunner
			TerraEngine-EngineTests
			TerraEngine-EditorTests
		)
	endif()

	foreach(terraengine_long_path_target IN LISTS TERRAENGINE_WINDOWS_LONG_PATH_TARGETS)
		if(NOT TARGET "${terraengine_long_path_target}")
			message(FATAL_ERROR
				"Long-path manifest target is missing: ${terraengine_long_path_target}")
		endif()
		# A .manifest target source is handed to CMake's MSVC link wrapper, which
		# merges it with the generated UAC manifest without creating duplicate
		# RT_MANIFEST resources. It is also a tracked relink dependency.
		target_sources("${terraengine_long_path_target}" PRIVATE
			"${TERRAENGINE_WINDOWS_LONG_PATH_MANIFEST}")
	endforeach()
endif()

# --- Build Configurations & Optimizations ---
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Choose the type of build." FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

# Enable Interprocedural Optimization (IPO/LTCG) for Release builds if supported by the compiler
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo_supported OUTPUT ipo_error)
# Apply the result explicitly after all project targets have been declared below.
# Setting an IPO default here cannot initialize targets created earlier.

set(ENGINE_INSTALL_DESTINATION ${CMAKE_BINARY_DIR}/Build)

# Installs are incremental, so explicitly remove validation artifacts that older
# revisions published as production tools. The allowlist is intentionally
# concrete: genuine tools such as TerraEngineVirtualGeometryAssetTool remain.
install(CODE "file(REMOVE_RECURSE
	\"${ENGINE_INSTALL_DESTINATION}/Tools/Animation\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/Audio\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/ExportRuntimeBaseline\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/FramePublication\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/Physics\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/Profiling\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/RendererStability\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/VirtualGeometry\"
	\"${CMAKE_INSTALL_PREFIX}/Tools/FramePublication\"
)
file(REMOVE
	\"${ENGINE_INSTALL_DESTINATION}/Tools/TerraEngineAnimationSoakRunner${TERRAENGINE_EXECUTABLE_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/TerraEngineRendererTopologyBenchmark${TERRAENGINE_EXECUTABLE_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/TerraEngineVirtualGeometryBenchmark${TERRAENGINE_EXECUTABLE_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/TerraEngineVirtualGeometryCodecExperiment${TERRAENGINE_EXECUTABLE_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/${CMAKE_SHARED_LIBRARY_PREFIX}TerraEngine${TERRAENGINE_SHARED_LIBRARY_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Tools/${CMAKE_SHARED_LIBRARY_PREFIX}glfw3${TERRAENGINE_SHARED_LIBRARY_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Engine/TerraEnginePhysicsConstraintCharacterStress${TERRAENGINE_EXECUTABLE_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Engine/TerraEnginePhysicsGameplayStress${TERRAENGINE_EXECUTABLE_SUFFIX}\"
	\"${ENGINE_INSTALL_DESTINATION}/Engine/TerraEnginePhysicsOptimizationBenchmark${TERRAENGINE_EXECUTABLE_SUFFIX}\"
)")

# Ship the mesh shader templates with the include layout used by the renderer.
# The indexed vertex shader is compiled separately for the built-in path.
set(shader_source_template "${ENGINE_INSTALL_DESTINATION}/Editor/Project/Templates/ShaderSources")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Default/"
	DESTINATION "${shader_source_template}/Default"
	FILES_MATCHING PATTERN "*.hlsl" PATTERN "*.hlsli"
	PATTERN "DefaultIndexed.mesh.hlsl" EXCLUDE)
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Geometry/TerraGeometryContract.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Geometry/TerraWorldReferenceFrame.hlsli"
	DESTINATION "${shader_source_template}/Geometry")
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/AnimatedDeformedGeometry.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/AnimatedVirtualGeometryAbi.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/VirtualGeometryPackedVertex.hlsli"
	DESTINATION "${shader_source_template}/VirtualGeometry")
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/PostProcess/MeshTemporalPositionHistory.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/PostProcess/MotionVectors.hlsli"
	DESTINATION "${shader_source_template}/PostProcess")

# Public geometry/deformation includes are installed beside compiled shaders so
# authored surface shaders and offline validation use the same versioned ABI as
# the runtime. These are source contracts, not embedded shader strings.
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Geometry/TerraGeometryContract.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Geometry/TerraWorldReferenceFrame.hlsli"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Includes/Geometry"
)
# Grouped rendering and animation share these source-level ABI declarations
# with shader contract tests and installed tooling. Install them beside the
# other public shader includes so a clean install never depends on the source
# checkout when validating record offsets or selector semantics.
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Default/RenderInstanceAbi.hlsli"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Includes/Default"
)
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Animation/AnimationGpuAbi.hlsli"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Includes/Animation"
)
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/VirtualGeometryAbi.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/AnimatedVirtualGeometryAbi.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/AnimatedDeformedGeometry.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/DeformableVirtualGeometry.hlsli"
	"${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/VirtualGeometry/VirtualGeometryProductionCodecAbi.hlsli"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Includes/VirtualGeometry"
)
if(TERRAENGINE_TERRAIN_RUNTIME_SHADER_SOURCES)
	# Remove the retired vertex-stage source and package when installing over an
	# older build tree; install(DIRECTORY) intentionally does not prune files.
	install(CODE
		"file(REMOVE \"${ENGINE_INSTALL_DESTINATION}/Engine/Shaders/Terrain/TerrainVisibility.vert.hlsl\" \"${ENGINE_INSTALL_DESTINATION}/Engine/Shaders/Terrain/TerrainVisibility.vert.tspf\" \"${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Terrain/TerrainVisibility.vert.hlsl\" \"${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Terrain/TerrainVisibility.vert.tspf\")")
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Shaders/Terrain/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Engine/Shaders/Terrain"
	)
endif()

if(TERRAENGINE_TERRAIN_COMPILER_SOURCES)
	add_executable(TerraEngineTerrainCompiler ${TERRAENGINE_TERRAIN_COMPILER_SOURCES})
	target_include_directories(TerraEngineTerrainCompiler PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_CURRENT_SOURCE_DIR}/Engine
		${CMAKE_CURRENT_SOURCE_DIR}/Editor/AssetCompilers
	)
	target_link_libraries(TerraEngineTerrainCompiler PRIVATE TerraEngine-Engine)
	if(MSVC)
		target_compile_options(TerraEngineTerrainCompiler PRIVATE /FS)
	endif()
endif()
if(TERRAENGINE_TERRAIN_EDITOR_SHADER_SOURCES)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Editor/Shaders/Terrain/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Terrain"
	)
endif()
if(TERRAENGINE_TERRAIN_COMPILED_RUNTIME_SHADERS)
	# Install compiled TSPF packages beside their authored runtime sources so a
	# shipped engine never needs a system shader compiler installed.
	install(FILES ${TERRAENGINE_TERRAIN_COMPILED_RUNTIME_SHADERS}
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Engine/Shaders/Terrain"
	)
	# Editor/Shaders is the complete installed shader tree consumed by exports.
	# Mirror runtime terrain packages there so TEPAK staging cannot omit them.
	install(FILES ${TERRAENGINE_TERRAIN_COMPILED_RUNTIME_SHADERS}
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Terrain"
	)
endif()
if(TERRAENGINE_TERRAIN_COMPILED_EDITOR_SHADERS)
	# Preview packages remain editor-only and cannot leak into runtime content.
	install(FILES ${TERRAENGINE_TERRAIN_COMPILED_EDITOR_SHADERS}
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Shaders/Terrain"
	)
	# The dependency is declared once after both output groups are known; the
	# shader target itself owns all runtime and editor package generation.
	if(TARGET install)
		add_dependencies(install TerraEngine.Terrain.Shaders)
	endif()
endif()

# TerrainPageFormat.h is the public, versioned page ABI shared by offline cooks,
# mounted runtime decoding, and validation tooling. Install it explicitly rather
# than exposing every internal terrain header as part of the extension surface.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Renderer/Terrain/TerrainPageFormat.h"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/include/TerraEngine/Renderer/Terrain")

# Install only provider-neutral physics contracts. The Jolt job and allocator
# adapters remain private implementation details of the engine DLL.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/TerraEngineInstall.cmake")
terraengine_install_physics_foundation("${ENGINE_INSTALL_DESTINATION}")
terraengine_install_audio_foundation("${ENGINE_INSTALL_DESTINATION}")
terraengine_install_navigation_foundation("${ENGINE_INSTALL_DESTINATION}")
terraengine_install_offline_nuget_notices("${ENGINE_INSTALL_DESTINATION}")
terraengine_install_nativeaot_nuget_toolchain("${ENGINE_INSTALL_DESTINATION}")
# The installed acceptance runner is an install prerequisite, not an optional
# side target. It writes to the exact Build/Tests path consumed by the wrapper.
if(BUILD_TESTING AND TARGET install AND TARGET TerraEngineNavigationValidation)
	add_dependencies(install TerraEngineNavigationValidation)
endif()
# Script compilation and NativeAOT export are editor features. Install the
# validated SDK beside the editor so shipped tools invoke the same bits as the
# source build and never depend on an SDK registered on the user's machine.
install(DIRECTORY "${TERRAENGINE_DOTNET_SDK_ROOT}/"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/DotNet"
	USE_SOURCE_PERMISSIONS)
if(TERRAENGINE_TERRAIN_PHYSICS_HEADERS)
	install(FILES ${TERRAENGINE_TERRAIN_PHYSICS_HEADERS}
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/include/Physics/Terrain")
endif()

# Jolt is statically linked into TerraEngine-Engine, so its upstream MIT notice
# must accompany every runtime installation even though no standalone Jolt
# library, headers, samples, or tools are installed.
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/External/JoltPhysics/LICENSE"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/ThirdPartyNotices"
	RENAME "JoltPhysics-LICENSE.txt"
)
install(FILES
	"${CMAKE_CURRENT_SOURCE_DIR}/External/simdutf/LICENSE-MIT"
	"${CMAKE_CURRENT_SOURCE_DIR}/External/simdutf/LICENSE-APACHE"
	DESTINATION "${ENGINE_INSTALL_DESTINATION}/ThirdPartyNotices/simdutf"
)

set(DEFAULT_SHADER_SRC_DIR "${CMAKE_SOURCE_DIR}/Engine/Shaders/Default")
set(ANIMATION_SHADER_SRC_DIR "${CMAKE_SOURCE_DIR}/Engine/Shaders/Animation")
	# Configure-time guard: select platform or option behavior before generating build files.
	if(WIN32)
		set(TERRAENGINE_DXC_PATH "${CMAKE_SOURCE_DIR}/External/dxc/windows/bin/x64/dxc.exe")
	else()
		set(TERRAENGINE_DXC_PATH "${CMAKE_SOURCE_DIR}/External/dxc/linux/bin/dxc")
	endif()

set(SHADER_INSTALL_SCRIPT "${CMAKE_BINARY_DIR}/CMakeFiles/install_default_shaders_$<CONFIG>.cmake")
file(GENERATE OUTPUT "${SHADER_INSTALL_SCRIPT}" CONTENT "
set(SHADER_COMPILER \"$<TARGET_FILE:TerraEngineShaderCompiler>\")
set(SHADER_SRC_DIR \"${DEFAULT_SHADER_SRC_DIR}\")
set(ANIMATION_SHADER_SRC_DIR \"${ANIMATION_SHADER_SRC_DIR}\")
set(EDITOR_SHADER_SRC_DIR \"${CMAKE_SOURCE_DIR}/Editor/Shaders\")
set(UI_SHADER_SRC_DIR \"${CMAKE_SOURCE_DIR}/Engine/Shaders/UI\")
set(SKY_SHADER_SRC_DIR \"${CMAKE_SOURCE_DIR}/Engine/Shaders/Sky\")
set(SHADER_INSTALL_ROOT \"${ENGINE_INSTALL_DESTINATION}\")
set(DXC_PATH \"${TERRAENGINE_DXC_PATH}\")

# Compile into a private build-tree snapshot instead of deleting files from the
# live installed tree. An editor export may run while another build installs;
# keeping the previous complete snapshot visible prevents TEPAK from observing
# only the prefix of this sequential shader compilation list.
set(shader_stage_root \"${CMAKE_BINARY_DIR}/Build/Intermediate/InstalledShaders/$<CONFIG>\")
file(REMOVE_RECURSE \"\${shader_stage_root}\")
set(out_dir \"\${shader_stage_root}\")
set(editor_out_dir \"\${shader_stage_root}/Editor\")
set(lighting_out_dir \"\${shader_stage_root}/Lighting\")
set(postprocess_out_dir \"\${shader_stage_root}/PostProcess\")
set(virtualgeometry_out_dir \"\${shader_stage_root}/VirtualGeometry\")
set(animation_out_dir \"\${shader_stage_root}/Animation\")
set(ui_out_dir \"\${shader_stage_root}/UI\")
set(sky_out_dir \"\${shader_stage_root}/Sky\")
set(lighting_src_dir \"${CMAKE_SOURCE_DIR}/Engine/Shaders/Lighting\")
set(postprocess_src_dir \"${CMAKE_SOURCE_DIR}/Engine/Shaders/PostProcess\")
set(virtualgeometry_src_dir \"${CMAKE_SOURCE_DIR}/Engine/Shaders/VirtualGeometry\")
file(MAKE_DIRECTORY \"\${out_dir}\")
file(MAKE_DIRECTORY \"\${editor_out_dir}\")
file(MAKE_DIRECTORY \"\${lighting_out_dir}\")
file(MAKE_DIRECTORY \"\${postprocess_out_dir}\")
file(MAKE_DIRECTORY \"\${virtualgeometry_out_dir}\")
file(MAKE_DIRECTORY \"\${animation_out_dir}\")
file(MAKE_DIRECTORY \"\${ui_out_dir}\")
file(MAKE_DIRECTORY \"\${sky_out_dir}\")
file(REMOVE
	\"\${out_dir}/Default.task.spv\"
	\"\${out_dir}/Default.mesh.spv\"
	\"\${out_dir}/Default.frag.spv\"
	\"\${out_dir}/Default.ConventionalVisibilityIdentity.frag.spv\"
	\"\${lighting_out_dir}/ClusterGrid.comp.tspf\"
	\"\${lighting_out_dir}/ClusterDepthMask.comp.tspf\"
	\"\${lighting_out_dir}/LightCull.comp.tspf\"
	\"\${lighting_out_dir}/ClusterLightCount.comp.tspf\"
	\"\${lighting_out_dir}/ClusterLightPrefix.comp.tspf\"
	\"\${lighting_out_dir}/ClusterLightFill.comp.tspf\"
	\"\${postprocess_out_dir}/HiZGenerate.comp.tspf\"
	\"\${postprocess_out_dir}/VRSGenerate.comp.tspf\"
	\"\${postprocess_out_dir}/GTAO.comp.spv\"
	\"\${postprocess_out_dir}/GTAOBlur.comp.spv\"
	\"\${postprocess_out_dir}/PostProcessFullscreen.mesh.spv\"
	\"\${postprocess_out_dir}/PostProcessFullscreen.vert.spv\"
	\"\${out_dir}/DefaultIndexed.vert.tspf\"
	\"\${postprocess_out_dir}/PostProcessExposure.frag.spv\"
	\"\${postprocess_out_dir}/ExposureHistogram.comp.spv\"
	\"\${postprocess_out_dir}/ExposureResolve.comp.spv\"
	\"\${postprocess_out_dir}/ExposureApply16.comp.spv\"
	\"\${postprocess_out_dir}/ExposureApply32.comp.spv\"
	\"\${postprocess_out_dir}/BloomDownsample.comp.spv\"
	\"\${postprocess_out_dir}/BloomDownsample32.comp.spv\"
	\"\${postprocess_out_dir}/BloomUpsample.comp.spv\"
	\"\${postprocess_out_dir}/BloomUpsample32.comp.spv\"
	\"\${postprocess_out_dir}/BloomComposite.frag.spv\"
	\"\${postprocess_out_dir}/ToneMap.frag.spv\"
	\"\${postprocess_out_dir}/ToneMapLookups.frag.spv\"
	\"\${postprocess_out_dir}/FXAA.frag.spv\"
	\"\${postprocess_out_dir}/MsaaIdentityResolve.comp.spv\"
	\"\${postprocess_out_dir}/HiZMsaa4Seed.comp.spv\"
	\"\${postprocess_out_dir}/TemporalResolve16.comp.spv\"
	\"\${postprocess_out_dir}/TemporalResolve32.comp.spv\"
	\"\${postprocess_out_dir}/TemporalResolveWater16.comp.spv\"
	\"\${postprocess_out_dir}/TemporalResolveWater32.comp.spv\"
	\"\${postprocess_out_dir}/TemporalResolveWaterCurrent16.comp.spv\"
	\"\${postprocess_out_dir}/TemporalResolveWaterCurrent32.comp.spv\"
	\"\${postprocess_out_dir}/LensPresentation.frag.spv\"
	\"\${postprocess_out_dir}/VolumetricFog.frag.spv\"
	\"\${postprocess_out_dir}/OutputDither.frag.spv\"
	\"\${postprocess_out_dir}/IndexedMotionTotal.vert.spv\"
	\"\${postprocess_out_dir}/MeshTemporalMotion.frag.spv\"
	\"\${postprocess_out_dir}/MeshTemporalMotionMsaa4.frag.spv\"
	\"\${postprocess_out_dir}/MotionSampleZero.comp.spv\"
	\"\${postprocess_out_dir}/VRSGenerateView.comp.spv\"
	\"\${postprocess_out_dir}/VRSSeedView.comp.spv\"
	\"\${postprocess_out_dir}/IndexedMotionTotal.frag.spv\"
	\"\${postprocess_out_dir}/IndexedMotionCamera.vert.spv\"
	\"\${postprocess_out_dir}/IndexedMotionCamera.frag.spv\"
	\"\${postprocess_out_dir}/LensDirt.frag.spv\"
	\"\${postprocess_out_dir}/LensFlare.frag.spv\"
	\"\${postprocess_out_dir}/LinearViewDepth.comp.spv\"
	\"\${postprocess_out_dir}/DepthOfField16.comp.spv\"
	\"\${postprocess_out_dir}/DepthOfField32.comp.spv\"
	\"\${postprocess_out_dir}/MotionBlurInputs.comp.spv\"
	\"\${postprocess_out_dir}/MotionBlur16.comp.spv\"
	\"\${postprocess_out_dir}/MotionBlur32.comp.spv\"
	\"\${out_dir}/DefaultScreenSpace.frag.spv\"
	\"\${out_dir}/DefaultScreenSpaceAo.frag.spv\"
	\"\${postprocess_out_dir}/GTAOView.comp.spv\"
	\"\${postprocess_out_dir}/GTAOBlurView.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceReflections16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceReflections32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceIndirect16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceIndirect32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask1-16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask1-32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask2-16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask2-32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask3-16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask3-32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask4-16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask4-32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask5-16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask5-32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask6-16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask6-32.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask7-16.comp.spv\"
	\"\${postprocess_out_dir}/ScreenSpaceComposite-Mask7-32.comp.spv\"
	\"\${postprocess_out_dir}/TemporalSharpen16.comp.spv\"
	\"\${postprocess_out_dir}/TemporalSharpen32.comp.spv\"
	\"\${postprocess_out_dir}/SMAAEdges.frag.spv\"
	\"\${postprocess_out_dir}/SMAAWeights.frag.spv\"
	\"\${postprocess_out_dir}/SMAAResolve.frag.spv\"
	\"\${postprocess_out_dir}/CMAA2DetectEdges16.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2DetectEdges32.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2CountRows16.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2CountRows32.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2PrefixRows16.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2PrefixRows32.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2CompactRows16.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2CompactRows32.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2Classify16.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2Classify32.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2Resolve16.comp.spv\"
	\"\${postprocess_out_dir}/CMAA2Resolve32.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryPacketCompaction.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryAnimatedClusterBounds.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryAnimatedMorphBeforeSkin.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryComputeRaster.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryTriangleSetup.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryComposite.task.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryComposite.mesh.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryComposite.vert.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryComposite.frag.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryGeneratedIndirect.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryIndirectArguments.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryShadingBins.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryTraversal.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryVisibilityReconstruct.comp.spv\"
	\"\${virtualgeometry_out_dir}/VirtualGeometryVisibilityResolve.comp.spv\"
	\"\${animation_out_dir}/AnimationSample.comp.spv\"
	\"\${animation_out_dir}/AnimationBlend.comp.spv\"
	\"\${animation_out_dir}/AnimationHierarchy.comp.spv\"
	\"\${animation_out_dir}/AnimationProcedural.comp.spv\"
	\"\${animation_out_dir}/AnimationMorph.comp.spv\"
	\"\${animation_out_dir}/AnimationBounds.comp.spv\"
	\"\${animation_out_dir}/AnimationPalette.comp.spv\"
	\"\${animation_out_dir}/AnimationRagdoll.comp.spv\"
	\"\${animation_out_dir}/MotionMatchScore.comp.spv\"
	\"\${animation_out_dir}/MotionMatchTopK.comp.spv\"
	\"\${ui_out_dir}/UI_Overlay.mesh.spv\"
	\"\${ui_out_dir}/UI_Static.vert.spv\"
	\"\${ui_out_dir}/UI_Instanced.vert.spv\"
	\"\${ui_out_dir}/UI_SDF_Text.vert.spv\"
	\"\${ui_out_dir}/UI_Textured.vert.spv\"
	\"\${ui_out_dir}/UI_Static.frag.spv\"
	\"\${ui_out_dir}/UI_Instanced.frag.spv\"
	\"\${ui_out_dir}/UI_SDF_Text.frag.spv\"
	\"\${ui_out_dir}/UI_Textured.frag.spv\"
	\"\${sky_out_dir}/SkyBackground.task.tspf\"
	\"\${sky_out_dir}/SkyBackground.mesh.tspf\"
	\"\${sky_out_dir}/SkyBackground.frag.tspf\"
	\"\${editor_out_dir}/SceneViewGrid.vert.tspf\"
	\"\${editor_out_dir}/SceneViewGrid.frag.tspf\")

execute_process(
	COMMAND \"\${SHADER_COMPILER}\" -i \"\${SHADER_SRC_DIR}/Default.task.hlsl\" -o \"\${out_dir}/Default.task.tspf\" -s ts --dxc \"\${DXC_PATH}\"
	RESULT_VARIABLE compile_ts
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_ts EQUAL 0)
	message(FATAL_ERROR \"Failed to compile Default.task.hlsl with TerraEngineShaderCompiler during install\")
endif()

execute_process(
	COMMAND \"\${SHADER_COMPILER}\" -i \"\${SHADER_SRC_DIR}/Default.mesh.hlsl\" -o \"\${out_dir}/Default.mesh.tspf\" -s ms --dxc \"\${DXC_PATH}\"
	RESULT_VARIABLE compile_ms
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_ms EQUAL 0)
	message(FATAL_ERROR \"Failed to compile Default.mesh.hlsl with TerraEngineShaderCompiler during install\")
endif()

# The indexed geometry variant reuses the Default material fragment shader.
execute_process(
	COMMAND \"\${SHADER_COMPILER}\" -i \"\${SHADER_SRC_DIR}/DefaultIndexed.mesh.hlsl\" -o \"\${out_dir}/DefaultIndexed.mesh.tspf\" -s ms -e main --dxc \"\${DXC_PATH}\"
	RESULT_VARIABLE compile_indexed_mesh
)
if(NOT compile_indexed_mesh EQUAL 0)
	message(FATAL_ERROR \"Failed to compile the Default compatibility mesh shader during install\")
endif()

execute_process(
	COMMAND \"\${SHADER_COMPILER}\" -i \"\${SHADER_SRC_DIR}/Default.frag.hlsl\" -o \"\${out_dir}/Default.frag.tspf\" -s ps --dxc \"\${DXC_PATH}\"
	RESULT_VARIABLE compile_ps
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_ps EQUAL 0)
	message(FATAL_ERROR \"Failed to compile Default.frag.hlsl with TerraEngineShaderCompiler during install\")
endif()

# This SPIR-V-only variant is selected solely by the Vulkan two-target
# conventional visibility pass. The installed target0-only artifact remains
# the shadow/default shader and no DXIL artifact is produced.
execute_process(
	COMMAND \"\${DXC_PATH}\" -spirv -fspv-target-env=vulkan1.3 -T ps_6_0 -E main
		-D TERRAENGINE_VULKAN_CONVENTIONAL_VISIBILITY_IDENTITY=1
		-Fo \"\${out_dir}/Default.ConventionalVisibilityIdentity.frag.spv\"
		\"\${SHADER_SRC_DIR}/Default.frag.hlsl\"
	RESULT_VARIABLE compile_conventional_visibility_identity
)
if(NOT compile_conventional_visibility_identity EQUAL 0)
	message(FATAL_ERROR \"Failed to compile the Vulkan conventional visibility identity fragment variant during install\")
endif()

# Keep the ordinary Forward+ shader unchanged. The seven-location variants
# are selected only by a native screen-lighting raster owner.
foreach(screen_surface IN ITEMS DefaultScreenSpace DefaultScreenSpaceAo)
	set(screen_surface_defines -D TERRAENGINE_SCREEN_SPACE_INPUTS=1)
	if(screen_surface STREQUAL \"DefaultScreenSpaceAo\")
		list(APPEND screen_surface_defines -D TERRAENGINE_SCREEN_SPACE_OMIT_LEGACY_AO=1)
	endif()
	execute_process(
		COMMAND \"\${DXC_PATH}\" -spirv -fspv-target-env=vulkan1.3 -T ps_6_0 -E main
			\${screen_surface_defines} -Fo \"\${out_dir}/\${screen_surface}.frag.spv\"
			\"\${SHADER_SRC_DIR}/Default.frag.hlsl\"
		RESULT_VARIABLE compile_screen_surface)
	if(NOT compile_screen_surface EQUAL 0)
		message(FATAL_ERROR \"Failed to compile native screen-space surface \${screen_surface}\")
	endif()
endforeach()

execute_process(
	COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${lighting_out_dir}/ClusterGrid.comp.spv\" -spirv \"\${lighting_src_dir}/ClusterGrid.comp.hlsl\"
	RESULT_VARIABLE compile_cluster_grid
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_cluster_grid EQUAL 0)
	message(FATAL_ERROR \"Failed to compile ClusterGrid.comp.hlsl during install\")
endif()

execute_process(
	COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${lighting_out_dir}/ClusterDepthMask.comp.spv\" -spirv \"\${lighting_src_dir}/ClusterDepthMask.comp.hlsl\"
	RESULT_VARIABLE compile_cluster_depth
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_cluster_depth EQUAL 0)
	message(FATAL_ERROR \"Failed to compile ClusterDepthMask.comp.hlsl during install\")
endif()

# The reference and isolated oracle use the same standalone numerical source.
# Compile all installed variants so validation never depends on source files.
foreach(depth_variant IN ITEMS ClusterDepthMaskReference ClusterDepthMaskOracle ClusterDepthMaskReferenceOracle)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${lighting_out_dir}/\${depth_variant}.comp.spv\" -spirv \"\${lighting_src_dir}/\${depth_variant}.comp.hlsl\"
		RESULT_VARIABLE compile_depth_variant)
	if(NOT compile_depth_variant EQUAL 0)
		message(FATAL_ERROR \"Failed to compile \${depth_variant}.comp.hlsl during install\")
	endif()
endforeach()

execute_process(
	COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${lighting_out_dir}/LightCull.comp.spv\" -spirv \"\${lighting_src_dir}/LightCull.comp.hlsl\"
	RESULT_VARIABLE compile_light_cull
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_light_cull EQUAL 0)
	message(FATAL_ERROR \"Failed to compile LightCull.comp.hlsl during install\")
endif()

execute_process(
	COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${lighting_out_dir}/ClusterLightCount.comp.spv\" -spirv \"\${lighting_src_dir}/ClusterLightCount.comp.hlsl\"
	RESULT_VARIABLE compile_cluster_count
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_cluster_count EQUAL 0)
	message(FATAL_ERROR \"Failed to compile ClusterLightCount.comp.hlsl during install\")
endif()

execute_process(
	COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${lighting_out_dir}/ClusterLightPrefix.comp.spv\" -spirv \"\${lighting_src_dir}/ClusterLightPrefix.comp.hlsl\"
	RESULT_VARIABLE compile_cluster_prefix
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_cluster_prefix EQUAL 0)
	message(FATAL_ERROR \"Failed to compile ClusterLightPrefix.hlsl during install\")
endif()

execute_process(
	COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${lighting_out_dir}/ClusterLightFill.comp.spv\" -spirv \"\${lighting_src_dir}/ClusterLightFill.comp.hlsl\"
	RESULT_VARIABLE compile_cluster_fill
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_cluster_fill EQUAL 0)
	message(FATAL_ERROR \"Failed to compile ClusterLightFill.comp.hlsl during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${postprocess_out_dir}/HiZGenerate.comp.spv\" -spirv \"\${postprocess_src_dir}/HiZGenerate.comp.hlsl\"
    RESULT_VARIABLE compile_hiz
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_hiz EQUAL 0)
    message(FATAL_ERROR \"Failed to compile HiZGenerate.comp.hlsl during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${postprocess_out_dir}/VRSGenerate.comp.spv\" -spirv \"\${postprocess_src_dir}/VRSGenerate.comp.hlsl\"
    RESULT_VARIABLE compile_vrs
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_vrs EQUAL 0)
    message(FATAL_ERROR \"Failed to compile VRSGenerate.comp.hlsl during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${postprocess_out_dir}/GTAO.comp.spv\" -spirv \"\${postprocess_src_dir}/GTAO.comp.hlsl\"
    RESULT_VARIABLE compile_gtao
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_gtao EQUAL 0)
    message(FATAL_ERROR \"Failed to compile GTAO.comp.hlsl during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${postprocess_out_dir}/GTAOBlur.comp.spv\" -spirv \"\${postprocess_src_dir}/GTAOBlur.comp.hlsl\"
    RESULT_VARIABLE compile_gtao_blur
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_gtao_blur EQUAL 0)
    message(FATAL_ERROR \"Failed to compile GTAOBlur.comp.hlsl during install\")
endif()

# Install the shared fullscreen primitive and linear exposure stage together.
execute_process(
    COMMAND \"\${DXC_PATH}\" -T ms_6_5 -E main -Fo \"\${postprocess_out_dir}/PostProcessFullscreen.mesh.spv\" -spirv -fspv-target-env=vulkan1.3 \"\${postprocess_src_dir}/PostProcessFullscreen.mesh.hlsl\"
    RESULT_VARIABLE compile_postprocess_fullscreen
)
if(NOT compile_postprocess_fullscreen EQUAL 0)
    message(FATAL_ERROR \"Failed to compile PostProcessFullscreen.mesh.hlsl during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E PSMain -Fo \"\${postprocess_out_dir}/PostProcessExposure.frag.spv\" -spirv \"\${postprocess_src_dir}/PostProcessExposure.frag.hlsl\"
    RESULT_VARIABLE compile_postprocess_exposure
)
if(NOT compile_postprocess_exposure EQUAL 0)
    message(FATAL_ERROR \"Failed to compile PostProcessExposure.frag.hlsl during install\")
endif()

# Compile color and spatial AA variants with the actual storage image format.
foreach(color_shader IN ITEMS
	\"ExposureHistogram|ExposureHistogram|comp|cs_6_0|BuildHistogram|TERRAENGINE_SHADER_DEFAULT=1\"
	\"ExposureResolve|ExposureResolve|comp|cs_6_0|ResolveExposure|TERRAENGINE_SHADER_DEFAULT=1\"
	\"ExposureApply|ExposureApply16|comp|cs_6_0|ApplyExposure|TERRAENGINE_SHADER_DEFAULT=1\"
	\"ExposureApply|ExposureApply32|comp|cs_6_0|ApplyExposure|EXPOSURE_OUTPUT_RGBA32F=1\"
	\"BloomDownsample|BloomDownsample|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"BloomDownsample|BloomDownsample32|comp|cs_6_0|main|BLOOM_OUTPUT_RGBA32F=1\"
	\"BloomUpsample|BloomUpsample|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"BloomUpsample|BloomUpsample32|comp|cs_6_0|main|BLOOM_OUTPUT_RGBA32F=1\"
	\"BloomComposite|BloomComposite|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"ToneMap|ToneMap|frag|ps_6_0|PSMain|TERRAENGINE_COLOR_LOOKUPS=0\"
	\"ToneMap|ToneMapLookups|frag|ps_6_0|PSMain|TERRAENGINE_COLOR_LOOKUPS=1\"
	\"FXAA|FXAA|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"MsaaIdentityResolve|MsaaIdentityResolve|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"HiZMsaa4Seed|HiZMsaa4Seed|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"TemporalResolve|TemporalResolve16|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"TemporalResolve|TemporalResolve32|comp|cs_6_0|main|TEMPORAL_OUTPUT_RGBA32F=1\"
	\"TemporalResolve|TemporalResolveWater16|comp|cs_6_0|main|TEMPORAL_WATER_COVERAGE=1\"
	\"TemporalResolve|TemporalResolveWater32|comp|cs_6_0|main|TEMPORAL_OUTPUT_RGBA32F=1,TEMPORAL_WATER_COVERAGE=1\"
	\"TemporalResolve|TemporalResolveWaterCurrent16|comp|cs_6_0|main|TEMPORAL_CURRENT_ONLY_FALLBACK=1\"
	\"TemporalResolve|TemporalResolveWaterCurrent32|comp|cs_6_0|main|TEMPORAL_OUTPUT_RGBA32F=1,TEMPORAL_CURRENT_ONLY_FALLBACK=1\"
	\"LensPresentation|LensPresentation|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"VolumetricFog|VolumetricFog|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"OutputDither|OutputDither|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"IndexedMotion|IndexedMotionTotal|mesh|ms_6_5|main|INDEXED_MOTION_CAMERA_ONLY=0\"
	\"MeshTemporalMotion|MeshTemporalMotion|frag|ps_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"MeshTemporalMotion|MeshTemporalMotionMsaa4|frag|ps_6_0|main|TERRAENGINE_MOTION_MSAA4=1\"
	\"MotionSampleZero|MotionSampleZero|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"VRSGenerateView|VRSGenerateView|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"VRSGenerateView|VRSSeedView|comp|cs_6_0|SeedFine|TERRAENGINE_SHADER_DEFAULT=1\"
	\"IndexedMotion|IndexedMotionTotal|frag|ps_6_0|main|INDEXED_MOTION_CAMERA_ONLY=0\"
	\"IndexedMotion|IndexedMotionCamera|mesh|ms_6_5|main|INDEXED_MOTION_CAMERA_ONLY=1\"
	\"IndexedMotion|IndexedMotionCamera|frag|ps_6_0|main|INDEXED_MOTION_CAMERA_ONLY=1\"
	\"LensDirt|LensDirt|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"LensFlare|LensFlare|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"LinearViewDepth|LinearViewDepth|comp|cs_6_0|CSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"DepthOfField|DepthOfField16|comp|cs_6_0|CSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"DepthOfField|DepthOfField32|comp|cs_6_0|CSMain|CAMERA_OUTPUT_RGBA32F=1\"
	\"MotionBlurInputs|MotionBlurInputs|comp|cs_6_0|CSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"MotionBlur|MotionBlur16|comp|cs_6_0|CSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"MotionBlur|MotionBlur32|comp|cs_6_0|CSMain|CAMERA_OUTPUT_RGBA32F=1\"
	\"GTAO|GTAOView|comp|cs_6_0|main|POSTPROCESS_SCREEN_SPACE_VIEW=1\"
	\"GTAOBlur|GTAOBlurView|comp|cs_6_0|main|POSTPROCESS_SCREEN_SPACE_VIEW=1\"
	\"ScreenSpaceReflections|ScreenSpaceReflections16|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"ScreenSpaceReflections|ScreenSpaceReflections32|comp|cs_6_0|main|SCREEN_SPACE_OUTPUT_RGBA32F=1\"
	\"ScreenSpaceIndirect|ScreenSpaceIndirect16|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"ScreenSpaceIndirect|ScreenSpaceIndirect32|comp|cs_6_0|main|SCREEN_SPACE_OUTPUT_RGBA32F=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask1-16|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask1-32|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1,SCREEN_COMPOSITE_RGBA32F=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask2-16|comp|cs_6_0|main|SCREEN_COMPOSITE_SSGI=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask2-32|comp|cs_6_0|main|SCREEN_COMPOSITE_SSGI=1,SCREEN_COMPOSITE_RGBA32F=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask3-16|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1,SCREEN_COMPOSITE_SSGI=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask3-32|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1,SCREEN_COMPOSITE_SSGI=1,SCREEN_COMPOSITE_RGBA32F=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask4-16|comp|cs_6_0|main|SCREEN_COMPOSITE_AO=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask4-32|comp|cs_6_0|main|SCREEN_COMPOSITE_AO=1,SCREEN_COMPOSITE_RGBA32F=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask5-16|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1,SCREEN_COMPOSITE_AO=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask5-32|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1,SCREEN_COMPOSITE_AO=1,SCREEN_COMPOSITE_RGBA32F=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask6-16|comp|cs_6_0|main|SCREEN_COMPOSITE_SSGI=1,SCREEN_COMPOSITE_AO=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask6-32|comp|cs_6_0|main|SCREEN_COMPOSITE_SSGI=1,SCREEN_COMPOSITE_AO=1,SCREEN_COMPOSITE_RGBA32F=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask7-16|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1,SCREEN_COMPOSITE_SSGI=1,SCREEN_COMPOSITE_AO=1\"
	\"ScreenSpaceComposite|ScreenSpaceComposite-Mask7-32|comp|cs_6_0|main|SCREEN_COMPOSITE_SSR=1,SCREEN_COMPOSITE_SSGI=1,SCREEN_COMPOSITE_AO=1,SCREEN_COMPOSITE_RGBA32F=1\"
	\"TemporalSharpen|TemporalSharpen16|comp|cs_6_0|main|TERRAENGINE_SHADER_DEFAULT=1\"
	\"TemporalSharpen|TemporalSharpen32|comp|cs_6_0|main|TEMPORAL_OUTPUT_RGBA32F=1\"
	\"SMAAEdges|SMAAEdges|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"SMAAWeights|SMAAWeights|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"SMAAResolve|SMAAResolve|frag|ps_6_0|PSMain|TERRAENGINE_SHADER_DEFAULT=1\"
	\"CMAA2Edges|CMAA2DetectEdges16|comp|cs_6_0|DetectEdges|TERRAENGINE_SHADER_DEFAULT=1\"
	\"CMAA2Edges|CMAA2DetectEdges32|comp|cs_6_0|DetectEdges|CMAA2_OUTPUT_RGBA32F=1\"
	\"CMAA2Candidates|CMAA2CountRows16|comp|cs_6_0|CountRows|TERRAENGINE_SHADER_DEFAULT=1\"
	\"CMAA2Candidates|CMAA2CountRows32|comp|cs_6_0|CountRows|CMAA2_OUTPUT_RGBA32F=1\"
	\"CMAA2Candidates|CMAA2PrefixRows16|comp|cs_6_0|PrefixRows|TERRAENGINE_SHADER_DEFAULT=1\"
	\"CMAA2Candidates|CMAA2PrefixRows32|comp|cs_6_0|PrefixRows|CMAA2_OUTPUT_RGBA32F=1\"
	\"CMAA2Candidates|CMAA2CompactRows16|comp|cs_6_0|CompactRows|TERRAENGINE_SHADER_DEFAULT=1\"
	\"CMAA2Candidates|CMAA2CompactRows32|comp|cs_6_0|CompactRows|CMAA2_OUTPUT_RGBA32F=1\"
	\"CMAA2Candidates|CMAA2Classify16|comp|cs_6_0|Classify|TERRAENGINE_SHADER_DEFAULT=1\"
	\"CMAA2Candidates|CMAA2Classify32|comp|cs_6_0|Classify|CMAA2_OUTPUT_RGBA32F=1\"
	\"CMAA2Resolve|CMAA2Resolve16|comp|cs_6_0|Resolve|TERRAENGINE_SHADER_DEFAULT=1\"
	\"CMAA2Resolve|CMAA2Resolve32|comp|cs_6_0|Resolve|CMAA2_OUTPUT_RGBA32F=1\")
	string(REPLACE \"|\" \";\" color_fields \"\${color_shader}\")
	list(GET color_fields 0 color_source)
	list(GET color_fields 1 color_output)
	list(GET color_fields 2 color_stage)
	list(GET color_fields 3 color_profile)
	list(GET color_fields 4 color_entry)
	list(GET color_fields 5 color_define)
	string(REPLACE \",\" \";\" color_defines \"\${color_define}\")
	set(color_define_args)
	foreach(color_definition IN LISTS color_defines)
		list(APPEND color_define_args -D \"\${color_definition}\")
	endforeach()
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T \"\${color_profile}\" -E \"\${color_entry}\"
			\${color_define_args} -spirv -fspv-target-env=vulkan1.3 -I \"\${postprocess_src_dir}\"
			-Fo \"\${postprocess_out_dir}/\${color_output}.\${color_stage}.spv\"
			\"\${postprocess_src_dir}/\${color_source}.\${color_stage}.hlsl\"
		RESULT_VARIABLE compile_color_shader)
	if(NOT compile_color_shader EQUAL 0)
		message(FATAL_ERROR \"Failed to compile color shader \${color_output}.\${color_stage}\")
	endif()
endforeach()

if(${BUILD_TESTING})
	# Only the Testing shader install contains the observed-rate fragments.
	execute_process(COMMAND \"\${DXC_PATH}\" -T ps_6_4 -E main -spirv -fspv-target-env=vulkan1.3
		-Fo \"\${postprocess_out_dir}/GameViewRateWitness.frag.spv\"
		\"\${postprocess_src_dir}/Validation/GameViewRateWitness.frag.hlsl\"
		RESULT_VARIABLE compile_game_view_witness)
	if(NOT compile_game_view_witness EQUAL 0)
		message(FATAL_ERROR \"Failed to compile the Game View rate witness\")
	endif()
	execute_process(COMMAND \"\${DXC_PATH}\" -T ps_6_4 -E PSMain -spirv -fspv-target-env=vulkan1.3
		-Fo \"\${postprocess_out_dir}/GameViewHudRateWitness.frag.spv\"
		\"\${postprocess_src_dir}/Validation/GameViewHudRateWitness.frag.hlsl\"
		RESULT_VARIABLE compile_game_view_hud_witness)
	if(NOT compile_game_view_hud_witness EQUAL 0)
		message(FATAL_ERROR \"Failed to compile the Game View HUD rate witness\")
	endif()
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${virtualgeometry_out_dir}/VirtualGeometryPacketCompaction.comp.spv\" -spirv \"\${virtualgeometry_src_dir}/VirtualGeometryPacketCompaction.comp.hlsl\"
    RESULT_VARIABLE compile_vg_packet_compaction
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_vg_packet_compaction EQUAL 0)
    message(FATAL_ERROR \"Failed to compile VirtualGeometryPacketCompaction.comp.hlsl during install\")
endif()

# Every production virtual-geometry compute stage is compiled during install. Keeping this list
# explicit makes a missing source, include, entry point, or DXC regression fail
# the required install gate instead of shipping a partial runtime shader set.
foreach(virtualgeometry_canonical_shader IN ITEMS
	VirtualGeometryAnimatedClusterBounds
	VirtualGeometryAnimatedMorphBeforeSkin
	VirtualGeometryComputeRaster
	VirtualGeometryTriangleSetup
	VirtualGeometryGeneratedIndirect
	VirtualGeometryIndirectArguments
	VirtualGeometryProductionDecode
	VirtualGeometryShadingBins
	VirtualGeometryTraversal
	VirtualGeometryVisibilityReconstruct
	VirtualGeometryVisibilityResolve)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -Fo \"\${virtualgeometry_out_dir}/\${virtualgeometry_canonical_shader}.comp.spv\" -spirv -I \"\${virtualgeometry_src_dir}\" \"\${virtualgeometry_src_dir}/\${virtualgeometry_canonical_shader}.comp.hlsl\"
		RESULT_VARIABLE compile_virtualgeometry_canonical)
	if(NOT compile_virtualgeometry_canonical EQUAL 0)
		message(FATAL_ERROR \"Failed to compile \${virtualgeometry_canonical_shader}.comp.hlsl during install\")
	endif()
endforeach()

# The adaptive microtriangle route shades a fullscreen visibility winner with
# the same default surface function as the hardware fragment path. Its
# procedural triangle uses the engine-wide task/mesh graphics topology.
execute_process(
	COMMAND \"\${DXC_PATH}\" -T as_6_5 -E main -Fo \"\${virtualgeometry_out_dir}/VirtualGeometryComposite.task.spv\" -spirv -fspv-target-env=vulkan1.3 -I \"\${virtualgeometry_src_dir}\" \"\${virtualgeometry_src_dir}/VirtualGeometryComposite.task.hlsl\"
	RESULT_VARIABLE compile_virtualgeometry_composite_task)
if(NOT compile_virtualgeometry_composite_task EQUAL 0)
	message(FATAL_ERROR \"Failed to compile VirtualGeometryComposite.task.hlsl during install\")
endif()
execute_process(
	COMMAND \"\${DXC_PATH}\" -T ms_6_5 -E main -Fo \"\${virtualgeometry_out_dir}/VirtualGeometryComposite.mesh.spv\" -spirv -fspv-target-env=vulkan1.3 -I \"\${virtualgeometry_src_dir}\" \"\${virtualgeometry_src_dir}/VirtualGeometryComposite.mesh.hlsl\"
	RESULT_VARIABLE compile_virtualgeometry_composite_mesh)
if(NOT compile_virtualgeometry_composite_mesh EQUAL 0)
	message(FATAL_ERROR \"Failed to compile VirtualGeometryComposite.mesh.hlsl during install\")
endif()
execute_process(
	COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -Fo \"\${virtualgeometry_out_dir}/VirtualGeometryComposite.frag.spv\" -spirv -I \"\${virtualgeometry_src_dir}\" \"\${virtualgeometry_src_dir}/VirtualGeometryComposite.frag.hlsl\"
	RESULT_VARIABLE compile_virtualgeometry_composite_fragment)
if(NOT compile_virtualgeometry_composite_fragment EQUAL 0)
	message(FATAL_ERROR \"Failed to compile VirtualGeometryComposite.frag.hlsl during install\")
endif()

# Compile every GPU animation stage into the installed editor tree. Keeping the
# list explicit makes a missing stage fail the install instead of silently
# leaving the runtime with a partial compute pipeline set.
set(animation_compute_shader_names
	AnimationSample
	AnimationBlend
	AnimationHierarchy
	AnimationProcedural
	AnimationMorph
	AnimationBounds
	AnimationPalette
	AnimationRagdoll
	MotionMatchScore
	MotionMatchTopK)
foreach(animation_shader_name IN LISTS animation_compute_shader_names)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main
			-Fo \"\${animation_out_dir}/\${animation_shader_name}.comp.spv\"
			-spirv -I \"\${ANIMATION_SHADER_SRC_DIR}\"
			\"\${ANIMATION_SHADER_SRC_DIR}/\${animation_shader_name}.comp.hlsl\"
		RESULT_VARIABLE compile_animation_shader)
	if(NOT compile_animation_shader EQUAL 0)
		message(FATAL_ERROR
			\"Failed to compile \${animation_shader_name}.comp.hlsl during install\")
	endif()
endforeach()

# Compile the engine-owned animated-page deformation stage separately from
# animation evaluation. Its public ABI include lives beside the shader so
# custom surface shaders never need animation-specific resources.
execute_process(
	COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main
		-Fo \"\${virtualgeometry_out_dir}/AnimatedPageDeform.comp.spv\"
		-spirv -I \"\${virtualgeometry_src_dir}\"
		\"\${virtualgeometry_src_dir}/AnimatedPageDeform.comp.hlsl\"
	RESULT_VARIABLE compile_animated_page_deform)
if(NOT compile_animated_page_deform EQUAL 0)
	message(FATAL_ERROR
		\"Failed to compile AnimatedPageDeform.comp.hlsl during install\")
endif()

foreach(animated_virtual_shader_name IN ITEMS AnimatedClusterBounds AnimatedRefinement)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main
			-Fo \"\${virtualgeometry_out_dir}/\${animated_virtual_shader_name}.comp.spv\"
			-spirv -I \"\${virtualgeometry_src_dir}\"
			\"\${virtualgeometry_src_dir}/\${animated_virtual_shader_name}.comp.hlsl\"
		RESULT_VARIABLE compile_animated_virtual_shader)
	if(NOT compile_animated_virtual_shader EQUAL 0)
		message(FATAL_ERROR
			\"Failed to compile \${animated_virtual_shader_name}.comp.hlsl during install\")
	endif()
endforeach()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T ms_6_5 -E main -Fo \"\${ui_out_dir}/UI_Overlay.mesh.spv\" -spirv -fspv-target-env=vulkan1.3 \"\${UI_SHADER_SRC_DIR}/UI_Overlay.mesh.hlsl\"
    RESULT_VARIABLE compile_ui_overlay_ms
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_ui_overlay_ms EQUAL 0)
    message(FATAL_ERROR \"Failed to compile UI_Overlay.mesh.hlsl during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E PSMain -Fo \"\${ui_out_dir}/UI_Static.frag.spv\" -spirv \"\${UI_SHADER_SRC_DIR}/UI_Static.hlsl\"
    RESULT_VARIABLE compile_ui_static_ps
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_ui_static_ps EQUAL 0)
    message(FATAL_ERROR \"Failed to compile UI_Static.hlsl fragment shader during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E PSMain -Fo \"\${ui_out_dir}/UI_Instanced.frag.spv\" -spirv \"\${UI_SHADER_SRC_DIR}/UI_Instanced.hlsl\"
    RESULT_VARIABLE compile_ui_instanced_ps
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_ui_instanced_ps EQUAL 0)
    message(FATAL_ERROR \"Failed to compile UI_Instanced.hlsl fragment shader during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E PSMain -Fo \"\${ui_out_dir}/UI_SDF_Text.frag.spv\" -spirv \"\${UI_SHADER_SRC_DIR}/UI_SDF_Text.hlsl\"
    RESULT_VARIABLE compile_ui_text_ps
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_ui_text_ps EQUAL 0)
    message(FATAL_ERROR \"Failed to compile UI_SDF_Text.hlsl fragment shader during install\")
endif()

execute_process(
	COMMAND \"\${SHADER_COMPILER}\" -i \"\${SKY_SHADER_SRC_DIR}/SkyBackground.task.hlsl\" -o \"\${sky_out_dir}/SkyBackground.task.tspf\" -s ts -e TSMain --dxc \"\${DXC_PATH}\"
	RESULT_VARIABLE compile_sky_ts
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_sky_ts EQUAL 0)
	message(FATAL_ERROR \"Failed to compile SkyBackground.task.hlsl with TerraEngineShaderCompiler during install\")
endif()

execute_process(
	COMMAND \"\${SHADER_COMPILER}\" -i \"\${SKY_SHADER_SRC_DIR}/SkyBackground.mesh.hlsl\" -o \"\${sky_out_dir}/SkyBackground.mesh.tspf\" -s ms -e MSMain --dxc \"\${DXC_PATH}\"
	RESULT_VARIABLE compile_sky_ms
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_sky_ms EQUAL 0)
	message(FATAL_ERROR \"Failed to compile SkyBackground.mesh.hlsl with TerraEngineShaderCompiler during install\")
endif()

execute_process(
	COMMAND \"\${SHADER_COMPILER}\" -i \"\${SKY_SHADER_SRC_DIR}/SkyBackground.frag.hlsl\" -o \"\${sky_out_dir}/SkyBackground.frag.tspf\" -s ps -e PSMain --dxc \"\${DXC_PATH}\"
	RESULT_VARIABLE compile_sky_ps
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_sky_ps EQUAL 0)
	message(FATAL_ERROR \"Failed to compile SkyBackground.frag.hlsl with TerraEngineShaderCompiler during install\")
endif()

# Compile Grid Shaders using raw DXC (bypassing asset compiler for internal usage)
execute_process(
    COMMAND \"\${DXC_PATH}\" -T vs_6_0 -E VSMain -Fo \"\${editor_out_dir}/SceneViewGrid.vert.spv\" -spirv \"\${EDITOR_SHADER_SRC_DIR}/SceneViewGrid.hlsl\"
    RESULT_VARIABLE compile_grid_vs
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_grid_vs EQUAL 0)
    message(FATAL_ERROR \"Failed to compile SceneViewGrid.vert.spv during install\")
endif()

execute_process(
    COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E PSMainWithDepth -Fo \"\${editor_out_dir}/SceneViewGrid.frag.spv\" -spirv \"\${EDITOR_SHADER_SRC_DIR}/SceneViewGrid.hlsl\"
    RESULT_VARIABLE compile_grid_ps
)
# Configure-time guard: select platform or option behavior before generating build files.
if(NOT compile_grid_ps EQUAL 0)
    message(FATAL_ERROR \"Failed to compile SceneViewGrid.frag.spv during install\")
endif()

# Water uses the same native mesh and fragment pipeline in the editor and
# player. Compile both into the normal runtime shader snapshot.
set(water_src_dir \"${CMAKE_SOURCE_DIR}/Engine/Shaders/Water\")
set(water_out_dir \"\${shader_stage_root}/Water\")
file(MAKE_DIRECTORY \"\${water_out_dir}\")
foreach(water_stage IN ITEMS mesh frag)
	if(water_stage STREQUAL \"mesh\")
		set(water_profile ms_6_5)
	else()
		set(water_profile ps_6_0)
	endif()
	foreach(water_shader IN ITEMS WaterSurface WaterStream WaterContact)
		execute_process(
			COMMAND \"\${DXC_PATH}\" -T \"\${water_profile}\" -E main
				-spirv -fspv-target-env=vulkan1.3 -I \"\${postprocess_src_dir}\"
				-Fo \"\${water_out_dir}/\${water_shader}.\${water_stage}.spv\"
				\"\${water_src_dir}/\${water_shader}.\${water_stage}.hlsl\"
			RESULT_VARIABLE compile_water_shader)
		if(NOT compile_water_shader EQUAL 0)
			message(FATAL_ERROR \"Failed to compile \${water_shader}.\${water_stage}\")
		endif()
	endforeach()
endforeach()

# Spilling crests use a separate optional mesh layout. Keep its finite
# color and motion shader variants together in every runtime installation.
foreach(water_spill_variant IN ITEMS \"SurfaceSpill|mesh|ms_6_5\" \"SurfaceSpillOptics|frag|ps_6_0\")
	string(REPLACE \"|\" \";\" spill_fields \"\${water_spill_variant}\")
	list(GET spill_fields 0 spill_name)
	list(GET spill_fields 1 spill_stage)
	list(GET spill_fields 2 spill_profile)
	execute_process(COMMAND \"\${DXC_PATH}\" -T \"\${spill_profile}\" -E main -spirv -fspv-target-env=vulkan1.3
		-I \"\${postprocess_src_dir}\" -Fo \"\${water_out_dir}/Water\${spill_name}.\${spill_stage}.spv\"
		\"\${water_src_dir}/Water\${spill_name}.\${spill_stage}.hlsl\" RESULT_VARIABLE compile_water_spill)
	if(NOT compile_water_spill EQUAL 0)
		message(FATAL_ERROR \"Failed to compile Water\${spill_name}.\${spill_stage}\")
	endif()
endforeach()

# Production transient coverage is compiled independently of Testing; only a
# real current/prior Water obligation selects it in the native camera recorder.
foreach(water_history_samples IN ITEMS 1 4)
	if(water_history_samples EQUAL 4)
		set(water_history_msaa 1)
	else()
		set(water_history_msaa 0)
	endif()
	execute_process(COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
		-I \"\${postprocess_src_dir}\" -D \"WATER_HISTORY_MSAA=\${water_history_msaa}\"
		-Fo \"\${water_out_dir}/WaterHistoryCoverage\${water_history_samples}.frag.spv\"
		\"\${water_src_dir}/WaterHistoryCoverage.frag.hlsl\" RESULT_VARIABLE compile_water_history)
	if(NOT compile_water_history EQUAL 0)
		message(FATAL_ERROR \"Failed to compile native Water history coverage\")
	endif()
	execute_process(COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
		-D \"WATER_HISTORY_MSAA=\${water_history_msaa}\"
		-Fo \"\${water_out_dir}/WaterHistoryEffects\${water_history_samples}.frag.spv\"
		\"\${water_src_dir}/WaterHistoryEffects.frag.hlsl\" RESULT_VARIABLE compile_water_history_effects)
	if(NOT compile_water_history_effects EQUAL 0)
		message(FATAL_ERROR \"Failed to compile native Water effect history coverage\")
	endif()
endforeach()
execute_process(COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -spirv -fspv-target-env=vulkan1.3
	-Fo \"\${water_out_dir}/WaterHistory.comp.spv\" \"\${water_src_dir}/WaterHistory.comp.hlsl\"
	RESULT_VARIABLE compile_water_history)
if(NOT compile_water_history EQUAL 0)
	message(FATAL_ERROR \"Failed to compile native Water history normalization\")
endif()

# Motion keeps the camera's actual coverage. The four-sample variants write
# sample zero so velocity matches the depth and identity resolves.
foreach(water_motion_variant IN ITEMS \"Total|0|0\" \"TotalSampleZero|0|1\" \"Camera|1|0\" \"CameraSampleZero|1|1\")
	string(REPLACE \"|\" \";\" water_motion_fields \"\${water_motion_variant}\")
	list(GET water_motion_fields 0 water_motion_name)
	list(GET water_motion_fields 1 water_camera_only)
	list(GET water_motion_fields 2 water_sample_zero)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\" -D WATER_MOTION_PASS=1
			-D \"WATER_CAMERA_ONLY=\${water_camera_only}\" -D \"WATER_SAMPLE_ZERO=\${water_sample_zero}\"
			-Fo \"\${water_out_dir}/WaterMotion\${water_motion_name}.frag.spv\"
			\"\${water_src_dir}/WaterSurface.frag.hlsl\"
		RESULT_VARIABLE compile_water_motion)
	if(NOT compile_water_motion EQUAL 0)
		message(FATAL_ERROR \"Failed to compile WaterMotion\${water_motion_name}.frag\")
	endif()
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\" -D \"WATER_CAMERA_ONLY=\${water_camera_only}\"
			-D \"WATER_SAMPLE_ZERO=\${water_sample_zero}\"
			-Fo \"\${water_out_dir}/WaterSpillMotion\${water_motion_name}.frag.spv\"
			\"\${water_src_dir}/WaterSurfaceSpillMotion.frag.hlsl\"
		RESULT_VARIABLE compile_water_spill_motion)
	if(NOT compile_water_spill_motion EQUAL 0)
		message(FATAL_ERROR \"Failed to compile WaterSpillMotion\${water_motion_name}.frag\")
	endif()
endforeach()

# Optical color uses immutable opaque inputs. The dedicated normal compute
# leaves the active camera depth and original scene color intact.
foreach(optics_variant IN ITEMS \"SurfaceOptics|frag|ps_6_0\" \"Optics|comp|cs_6_0\")
	string(REPLACE \"|\" \";\" optics_fields \"\${optics_variant}\")
	list(GET optics_fields 0 optics_name)
	list(GET optics_fields 1 optics_stage)
	list(GET optics_fields 2 optics_profile)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T \"\${optics_profile}\" -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\" -Fo \"\${water_out_dir}/Water\${optics_name}.\${optics_stage}.spv\"
			\"\${water_src_dir}/Water\${optics_name}.\${optics_stage}.hlsl\"
		RESULT_VARIABLE compile_water_optics)
	if(NOT compile_water_optics EQUAL 0)
		message(FATAL_ERROR \"Failed to compile Water\${optics_name}.\${optics_stage}\")
	endif()
endforeach()


# The optional Ocean shader families have different native shape arithmetic.
# The original finite family keeps its bytecode and target compatibility.
foreach(ocean_shape IN ITEMS \"Ocean|0\" \"OceanRectangle|1\")
	string(REPLACE \"|\" \";\" ocean_fields \"\${ocean_shape}\")
	list(GET ocean_fields 0 ocean_name)
	list(GET ocean_fields 1 ocean_rectangles)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\"
			-D TERRAENGINE_WATER_OCEAN_SHAPES=1 -D \"TERRAENGINE_WATER_OCEAN_RECTANGLES=\${ocean_rectangles}\"
			-Fo \"\${water_out_dir}/Water\${ocean_name}Surface.frag.spv\"
			\"\${water_src_dir}/WaterSurfaceOptics.frag.hlsl\"
		RESULT_VARIABLE compile_water_ocean)
	if(NOT compile_water_ocean EQUAL 0)
		message(FATAL_ERROR \"Failed to compile Water\${ocean_name}Surface.frag\")
	endif()
	# Spill normals share the mesh ABI, but optics must retain the same Ocean
	# shape marker and exclusion arithmetic as the commissioned base surface.
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\"
			-D TERRAENGINE_WATER_OCEAN_SHAPES=1 -D \"TERRAENGINE_WATER_OCEAN_RECTANGLES=\${ocean_rectangles}\"
			-Fo \"\${water_out_dir}/Water\${ocean_name}SurfaceSpillOptics.frag.spv\"
			\"\${water_src_dir}/WaterSurfaceSpillOptics.frag.hlsl\"
		RESULT_VARIABLE compile_water_ocean_spill)
	if(NOT compile_water_ocean_spill EQUAL 0)
		message(FATAL_ERROR \"Failed to compile Water\${ocean_name}SurfaceSpillOptics.frag\")
	endif()
	foreach(ocean_volume IN ITEMS \"1Multiply|0|0\" \"1Scatter|0|1\" \"4Multiply|1|0\" \"4Scatter|1|1\")
		string(REPLACE \"|\" \";\" ocean_volume_fields \"\${ocean_volume}\")
		list(GET ocean_volume_fields 0 ocean_volume_name)
		list(GET ocean_volume_fields 1 ocean_volume_msaa)
		list(GET ocean_volume_fields 2 ocean_volume_scatter)
		execute_process(
			COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
				-D TERRAENGINE_WATER_OCEAN_SHAPES=1 -D \"TERRAENGINE_WATER_OCEAN_RECTANGLES=\${ocean_rectangles}\"
				-D \"WATER_VOLUME_MSAA=\${ocean_volume_msaa}\" -D \"WATER_VOLUME_ADD_SCATTER=\${ocean_volume_scatter}\"
				-Fo \"\${water_out_dir}/Water\${ocean_name}Volume\${ocean_volume_name}.frag.spv\"
				\"\${water_src_dir}/WaterVolume.frag.hlsl\"
			RESULT_VARIABLE compile_water_ocean_volume)
		if(NOT compile_water_ocean_volume EQUAL 0)
			message(FATAL_ERROR \"Failed to compile Water\${ocean_name}Volume\${ocean_volume_name}.frag\")
		endif()
	endforeach()
endforeach()

# Underwater coverage reuses the native fullscreen mesh. Keep sample-specific
# depth and blend variants in the same runtime closure as the Water surface.
execute_process(
	COMMAND \"\${DXC_PATH}\" -T ms_6_5 -E main -spirv -fspv-target-env=vulkan1.3
		-Fo \"\${water_out_dir}/WaterVolume.mesh.spv\"
		\"\${postprocess_src_dir}/PostProcessFullscreen.mesh.hlsl\"
	RESULT_VARIABLE compile_water_volume_mesh)
if(NOT compile_water_volume_mesh EQUAL 0)
	message(FATAL_ERROR \"Failed to compile WaterVolume.mesh\")
endif()
foreach(volume_variant IN ITEMS \"1Multiply|0|0\" \"1Scatter|0|1\" \"4Multiply|1|0\" \"4Scatter|1|1\")
	string(REPLACE \"|\" \";\" volume_fields \"\${volume_variant}\")
	list(GET volume_fields 0 volume_name)
	list(GET volume_fields 1 volume_msaa)
	list(GET volume_fields 2 volume_scatter)
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
			-D \"WATER_VOLUME_MSAA=\${volume_msaa}\" -D \"WATER_VOLUME_ADD_SCATTER=\${volume_scatter}\"
			-Fo \"\${water_out_dir}/WaterVolume\${volume_name}.frag.spv\"
			\"\${water_src_dir}/WaterVolume.frag.hlsl\"
		RESULT_VARIABLE compile_water_volume)
	if(NOT compile_water_volume EQUAL 0)
		message(FATAL_ERROR \"Failed to compile WaterVolume\${volume_name}.frag\")
	endif()
endforeach()

# A Testing-only compute observer reads the real four-sample integer target.
# The normal AA resolve and the production Water shader set stay independent.
if(${BUILD_TESTING})
	file(MAKE_DIRECTORY \"\${water_out_dir}/Validation\")
	# The observer reads the original single-sample native Water draw.
	foreach(visible_variant IN ITEMS \"WaterVisibleDepthNormal|frag|ps_6_0\" \"WaterVisibleDepthNormalSpill|frag|ps_6_0\" \"WaterVisibleDepthNormalCollect|comp|cs_6_0\")
		string(REPLACE \"|\" \";\" visible_fields \"\${visible_variant}\")
		list(GET visible_fields 0 visible_name)
		list(GET visible_fields 1 visible_stage)
		list(GET visible_fields 2 visible_profile)
		execute_process(COMMAND \"\${DXC_PATH}\" -T \"\${visible_profile}\" -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\" -D WATER_WITNESS_MSAA=0
			-Fo \"\${water_out_dir}/Validation/\${visible_name}1.\${visible_stage}.spv\"
			\"\${water_src_dir}/Validation/\${visible_name}.\${visible_stage}.hlsl\" RESULT_VARIABLE compile_water_visible)
		if(NOT compile_water_visible EQUAL 0)
			message(FATAL_ERROR \"Failed to compile the Water depth and normal observer\")
		endif()
	endforeach()
	# Match the shader family of the retained Ocean pipeline, including its
	# real exclusion coverage. These wrappers are absent from production builds.
	foreach(rectangles IN ITEMS 0 1)
		set(ocean_witness WaterVisibleDepthNormalOcean1)
		if(rectangles)
			set(ocean_witness WaterVisibleDepthNormalOceanRectangles1)
		endif()
		execute_process(COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\" -D WATER_WITNESS_MSAA=0 -D \"TERRAENGINE_WATER_OCEAN_RECTANGLES=\${rectangles}\"
			-Fo \"\${water_out_dir}/Validation/\${ocean_witness}.frag.spv\"
			\"\${water_src_dir}/Validation/WaterVisibleDepthNormalOcean.frag.hlsl\" RESULT_VARIABLE compile_water_visible_ocean)
		if(NOT compile_water_visible_ocean EQUAL 0)
			message(FATAL_ERROR \"Failed to compile the Ocean depth and normal observer\")
		endif()
		# Preserve the actual spill full-normal family without changing a normal draw.
		set(ocean_spill_witness WaterVisibleDepthNormalOceanSpill1)
		if(rectangles)
			set(ocean_spill_witness WaterVisibleDepthNormalOceanRectanglesSpill1)
		endif()
		execute_process(COMMAND \"\${DXC_PATH}\" -T ps_6_0 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\" -D WATER_WITNESS_MSAA=0 -D \"TERRAENGINE_WATER_OCEAN_RECTANGLES=\${rectangles}\"
			-Fo \"\${water_out_dir}/Validation/\${ocean_spill_witness}.frag.spv\"
			\"\${water_src_dir}/Validation/WaterVisibleDepthNormalOceanSpill.frag.hlsl\" RESULT_VARIABLE compile_water_visible_ocean_spill)
		if(NOT compile_water_visible_ocean_spill EQUAL 0)
			message(FATAL_ERROR \"Failed to compile the Ocean spill depth and normal observer\")
		endif()
	endforeach()
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T cs_6_0 -E main -spirv -fspv-target-env=vulkan1.2
			-Fo \"\${water_out_dir}/Validation/WaterIdentitySamples.comp.spv\"
			\"\${water_src_dir}/Validation/WaterIdentitySamples.comp.hlsl\"
		RESULT_VARIABLE compile_water_sample_witness)
	if(NOT compile_water_sample_witness EQUAL 0)
		message(FATAL_ERROR \"Failed to compile the Water sample identity observer\")
	endif()
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T ps_6_4 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\"
			-Fo \"\${water_out_dir}/Validation/WaterSurfaceRateWitness.frag.spv\"
			\"\${water_src_dir}/Validation/WaterSurfaceRateWitness.frag.hlsl\"
		RESULT_VARIABLE compile_water_rate_witness)
	if(NOT compile_water_rate_witness EQUAL 0)
		message(FATAL_ERROR \"Failed to compile the Water fragment-rate observer\")
	endif()
	execute_process(
		COMMAND \"\${DXC_PATH}\" -T ps_6_4 -E main -spirv -fspv-target-env=vulkan1.3
			-I \"\${postprocess_src_dir}\"
			-Fo \"\${water_out_dir}/Validation/WaterSurfaceOpticsRateWitness.frag.spv\"
			\"\${water_src_dir}/Validation/WaterSurfaceOpticsRateWitness.frag.hlsl\"
		RESULT_VARIABLE compile_water_optics_rate_witness)
	if(NOT compile_water_optics_rate_witness EQUAL 0)
		message(FATAL_ERROR \"Failed to compile the Water optics fragment-rate observer\")
	endif()
endif()

# Publish only after every compiler invocation has succeeded. file(COPY) updates
# individual installed files without first removing the previous complete set,
# so concurrent exports always retain every required shader path.
file(COPY \"\${shader_stage_root}/\"
	DESTINATION \"\${SHADER_INSTALL_ROOT}/Editor/Shaders\")
# Only after successful publication, prune reviewed historical names absent from
# the complete new snapshot. Never retire a dynamically produced current output.
set(retired_shader_candidates
	\"Default.task.spv\"
	\"Default.mesh.spv\"
	\"Default.frag.spv\"
	\"Default.ConventionalVisibilityIdentity.frag.spv\"
	\"DefaultScreenSpace.frag.spv\"
	\"DefaultScreenSpaceAo.frag.spv\"
	\"Lighting/ClusterGrid.comp.tspf\"
	\"Lighting/ClusterDepthMask.comp.tspf\"
	\"Lighting/LightCull.comp.tspf\"
	\"Lighting/ClusterLightCount.comp.tspf\"
	\"Lighting/ClusterLightPrefix.comp.tspf\"
	\"Lighting/ClusterLightFill.comp.tspf\"
	\"PostProcess/HiZGenerate.comp.tspf\"
	\"PostProcess/VRSGenerate.comp.tspf\"
	\"PostProcess/GTAO.comp.spv\"
	\"PostProcess/GTAOBlur.comp.spv\"
	\"PostProcess/PostProcessFullscreen.mesh.spv\"
	\"PostProcess/PostProcessFullscreen.vert.spv\"
	\"PostProcess/PostProcessExposure.frag.spv\"
	\"PostProcess/ExposureHistogram.comp.spv\"
	\"PostProcess/ExposureResolve.comp.spv\"
	\"PostProcess/ExposureApply16.comp.spv\"
	\"PostProcess/ExposureApply32.comp.spv\"
	\"PostProcess/BloomDownsample.comp.spv\"
	\"PostProcess/BloomDownsample32.comp.spv\"
	\"PostProcess/BloomUpsample.comp.spv\"
	\"PostProcess/BloomUpsample32.comp.spv\"
	\"PostProcess/BloomComposite.frag.spv\"
	\"PostProcess/ToneMap.frag.spv\"
	\"PostProcess/ToneMapLookups.frag.spv\"
	\"PostProcess/FXAA.frag.spv\"
	\"DefaultIndexed.vert.tspf\"
	\"PostProcess/MsaaIdentityResolve.comp.spv\"
	\"PostProcess/HiZMsaa4Seed.comp.spv\"
	\"PostProcess/TemporalResolve16.comp.spv\"
	\"PostProcess/TemporalResolve32.comp.spv\"
	\"PostProcess/TemporalResolveWater16.comp.spv\"
	\"PostProcess/TemporalResolveWater32.comp.spv\"
	\"PostProcess/TemporalResolveWaterCurrent16.comp.spv\"
	\"PostProcess/TemporalResolveWaterCurrent32.comp.spv\"
	\"Water/WaterHistoryCoverage1.frag.spv\"
	\"Water/WaterHistoryCoverage4.frag.spv\"
	\"Water/WaterHistoryEffects1.frag.spv\"
	\"Water/WaterHistoryEffects4.frag.spv\"
	\"Water/WaterHistory.comp.spv\"
	\"PostProcess/LensPresentation.frag.spv\"
	\"PostProcess/VolumetricFog.frag.spv\"
	\"PostProcess/OutputDither.frag.spv\"
	\"PostProcess/IndexedMotionTotal.vert.spv\"
	\"PostProcess/MeshTemporalMotion.frag.spv\"
	\"PostProcess/MeshTemporalMotionMsaa4.frag.spv\"
	\"PostProcess/MotionSampleZero.comp.spv\"
	\"PostProcess/VRSGenerateView.comp.spv\"
	\"PostProcess/VRSSeedView.comp.spv\"
	\"PostProcess/IndexedMotionTotal.frag.spv\"
	\"PostProcess/IndexedMotionCamera.vert.spv\"
	\"PostProcess/IndexedMotionCamera.frag.spv\"
	\"PostProcess/LensDirt.frag.spv\"
	\"PostProcess/LensFlare.frag.spv\"
	\"PostProcess/LinearViewDepth.comp.spv\"
	\"PostProcess/DepthOfField16.comp.spv\"
	\"PostProcess/DepthOfField32.comp.spv\"
	\"PostProcess/MotionBlurInputs.comp.spv\"
	\"PostProcess/MotionBlur16.comp.spv\"
	\"PostProcess/MotionBlur32.comp.spv\"
	\"PostProcess/GTAOView.comp.spv\"
	\"PostProcess/GTAOBlurView.comp.spv\"
	\"PostProcess/ScreenSpaceReflections16.comp.spv\"
	\"PostProcess/ScreenSpaceReflections32.comp.spv\"
	\"PostProcess/ScreenSpaceIndirect16.comp.spv\"
	\"PostProcess/ScreenSpaceIndirect32.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask1-16.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask1-32.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask2-16.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask2-32.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask3-16.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask3-32.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask4-16.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask4-32.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask5-16.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask5-32.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask6-16.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask6-32.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask7-16.comp.spv\"
	\"PostProcess/ScreenSpaceComposite-Mask7-32.comp.spv\"
	\"PostProcess/TemporalSharpen16.comp.spv\"
	\"PostProcess/TemporalSharpen32.comp.spv\"
	\"PostProcess/SMAAEdges.frag.spv\"
	\"PostProcess/SMAAWeights.frag.spv\"
	\"PostProcess/SMAAResolve.frag.spv\"
	\"PostProcess/CMAA2DetectEdges16.comp.spv\"
	\"PostProcess/CMAA2DetectEdges32.comp.spv\"
	\"PostProcess/CMAA2CountRows16.comp.spv\"
	\"PostProcess/CMAA2CountRows32.comp.spv\"
	\"PostProcess/CMAA2PrefixRows16.comp.spv\"
	\"PostProcess/CMAA2PrefixRows32.comp.spv\"
	\"PostProcess/CMAA2CompactRows16.comp.spv\"
	\"PostProcess/CMAA2CompactRows32.comp.spv\"
	\"PostProcess/CMAA2Classify16.comp.spv\"
	\"PostProcess/CMAA2Classify32.comp.spv\"
	\"PostProcess/CMAA2Resolve16.comp.spv\"
	\"PostProcess/CMAA2Resolve32.comp.spv\"
	\"VirtualGeometry/VirtualGeometryPacketCompaction.comp.spv\"
	\"VirtualGeometry/VirtualGeometryAnimatedClusterBounds.comp.spv\"
	\"VirtualGeometry/VirtualGeometryAnimatedMorphBeforeSkin.comp.spv\"
	\"VirtualGeometry/VirtualGeometryComputeRaster.comp.spv\"
	\"VirtualGeometry/VirtualGeometryTriangleSetup.comp.spv\"
	\"VirtualGeometry/VirtualGeometryComposite.task.spv\"
	\"VirtualGeometry/VirtualGeometryComposite.mesh.spv\"
	\"VirtualGeometry/VirtualGeometryComposite.vert.spv\"
	\"VirtualGeometry/VirtualGeometryComposite.frag.spv\"
	\"VirtualGeometry/VirtualGeometryGeneratedIndirect.comp.spv\"
	\"VirtualGeometry/VirtualGeometryIndirectArguments.comp.spv\"
	\"VirtualGeometry/VirtualGeometryShadingBins.comp.spv\"
	\"VirtualGeometry/VirtualGeometryTraversal.comp.spv\"
	\"VirtualGeometry/VirtualGeometryVisibilityReconstruct.comp.spv\"
	\"VirtualGeometry/VirtualGeometryVisibilityResolve.comp.spv\"
	\"Animation/AnimationSample.comp.spv\"
	\"Animation/AnimationBlend.comp.spv\"
	\"Animation/AnimationHierarchy.comp.spv\"
	\"Animation/AnimationProcedural.comp.spv\"
	\"Animation/AnimationMorph.comp.spv\"
	\"Animation/AnimationBounds.comp.spv\"
	\"Animation/AnimationPalette.comp.spv\"
	\"Animation/AnimationRagdoll.comp.spv\"
	\"Animation/MotionMatchScore.comp.spv\"
	\"Animation/MotionMatchTopK.comp.spv\"
	\"UI/UI_Static.vert.spv\"
	\"UI/UI_Static.frag.spv\"
	\"UI/UI_Instanced.vert.spv\"
	\"UI/UI_Instanced.frag.spv\"
	\"UI/UI_SDF_Text.vert.spv\"
	\"UI/UI_SDF_Text.frag.spv\"
	\"UI/UI_Textured.vert.spv\"
	\"UI/UI_Textured.frag.spv\"
	\"Editor/SceneViewGrid.vert.tspf\"
	\"Editor/SceneViewGrid.frag.tspf\"
)
foreach(retired_name IN LISTS retired_shader_candidates)
	if(NOT EXISTS \"\${shader_stage_root}/\${retired_name}\")
		file(REMOVE \"\${SHADER_INSTALL_ROOT}/Editor/Shaders/\${retired_name}\")
	endif()
endforeach()

")
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(SCRIPT "${SHADER_INSTALL_SCRIPT}")
	# Configure-time guard: select platform or option behavior before generating build files.
	if(TARGET install)
		add_dependencies(install TerraEngineShaderCompiler)
	endif()

	# Configure-time guard: select platform or option behavior before generating build files.
	if(WIN32)
		# Keep the Windows install tree focused on runtime files only; the import library
		# stays in the build tree while the DLL is delivered via the runtime destination.
		# Install rule: every code change must keep the install tree reproducible for downstream users.
		install(TARGETS TerraEngine-Engine
			RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			INCLUDES DESTINATION ${ENGINE_INSTALL_DESTINATION}/include
		)
	else()
		# Install rule: every code change must keep the install tree reproducible for downstream users.
		install(TARGETS TerraEngine-Engine
			RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			ARCHIVE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			INCLUDES DESTINATION ${ENGINE_INSTALL_DESTINATION}/include
		)
	endif()

	if(WIN32)
		# Install rule: every code change must keep the install tree reproducible for downstream users.
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
			OPTIONAL
		)
	endif()

	# --- Launcher Install ---
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(TARGETS TerraEngine-Launcher
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher
	)

	if(WIN32)
		# Install rule: every code change must keep the install tree reproducible for downstream users.
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-Launcher>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher
			OPTIONAL
		)
	endif()

	# Install Engine DLLs to Launcher folder so it can run
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		# Target installation performs the declared ELF RPATH fixup; copying the
		# build file directly would retain a dependency on build-tree libraries.
		install(TARGETS TerraEngine-Engine
			LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher)
	else()
		install(FILES $<TARGET_FILE:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher)
	endif()
	if(WIN32)
		# Install rule: every code change must keep the install tree reproducible for downstream users.
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher
			OPTIONAL
		)
	endif()

	# --- Editor Install ---
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(TARGETS TerraEngine-Editor
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	)
	# TerraEngine-Export is an editor-side command-line tool, not part of the
	# runtime copied into exported games.
	install(TARGETS TerraEngine-Export
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	)
	# Keep only the native files staged into exported games in ExportRuntime.
	install(TARGETS TerraEngine-Launcher
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/ExportRuntime
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/ExportRuntime
	)
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		# Exported runtimes need the same installed loader policy as Engine.
		install(TARGETS TerraEngine-Engine
			LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/ExportRuntime)
	else()
		install(FILES $<TARGET_FILE:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/ExportRuntime)
	endif()
	if(WIN32)
		install(FILES
			$<TARGET_RUNTIME_DLLS:TerraEngine-Launcher>
			$<TARGET_RUNTIME_DLLS:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/ExportRuntime
			OPTIONAL
		)
	endif()

	# Install Engine DLLs to Editor folder so it can run
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		# Keep the editor companion independent of the developer build path too.
		install(TARGETS TerraEngine-Engine
			LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor)
	else()
		install(FILES $<TARGET_FILE:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor)
	endif()
	if(WIN32)
		# Install rule: every code change must keep the install tree reproducible for downstream users.
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-Editor>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
			OPTIONAL
		)

		# Install rule: every code change must keep the install tree reproducible for downstream users.
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
			OPTIONAL
		)
	endif()

	# Install Managed Assemblies to Editor (Self-Contained)
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(DIRECTORY "${MANAGED_OUTPUT_DIR}/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Managed"
		PATTERN "runtimes" EXCLUDE
	)

	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Project/Templates/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Project/Templates"
	)

	# Install Engine's export-mode interop sources as templates so the editor
	# can reliably sync them into user projects.
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Engine/Managed/Source/Export/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Project/Templates/Export"
		FILES_MATCHING PATTERN "*.cs"
	)

	# Install rule: keep virtual-geometry validation notes with the installed
	# editor/runtime tree so clean-checkout QA does not depend on source paths.
	install(FILES
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/Renderer/VirtualGeometry.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/Renderer/VirtualGeometryAlternativePlan.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/TerraEngineMeshFile.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/Testing.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/EditorMcpBridge.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/PhysicsColliderAssets.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/PhysicsGameplay.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/PhysicsConstraintsAndCharacters.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/CSharpRuntimeAPI.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/Terrain.md"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Docs"
	)
	# Install the complete animation guide set. Asset authors, gameplay users,
	# automation clients, and release validators need different parts of this
	# documentation, so selecting only the managed API pages leaves the installed
	# editor unable to explain its own advanced workflows and failure modes.
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Docs/Animation/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Docs/Animation"
		FILES_MATCHING PATTERN "*.md"
	)
	if(BUILD_TESTING)
	# Animation acquisition, fixture, soak, validation, and evidence drivers are
	# shipped as inspectable command-line tools. They still require
	# the inputs named by each command, but no validation script should disappear
	# merely because the editor is being exercised from its installed tree.
	# Replace the directory before copying so renamed or retired validation files
	# cannot survive an incremental install and leak obsolete planning identities.
	install(CODE
		"file(REMOVE_RECURSE \"${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Animation\")"
	)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Animation/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Animation"
		FILES_MATCHING PATTERN "*.ps1" PATTERN "*.json"
	)
	# Cleanup was registered before the tool subdirectory, so these current
	# manifests join its freshly installed executable/DLL closure without erasing it.
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/VirtualGeometry/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/VirtualGeometry"
		FILES_MATCHING
			PATTERN "*.json"
			PATTERN "*.ps1"
			PATTERN "*.cmd"
			PATTERN "*.md"
	)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain"
		FILES_MATCHING PATTERN "*.json" PATTERN "*.md"
	)
	if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${TERRAENGINE_TERRAIN_AUTOMATION_RUNNER}")
		install(FILES
			"${CMAKE_CURRENT_SOURCE_DIR}/${TERRAENGINE_TERRAIN_AUTOMATION_RUNNER}"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/CaptureTerrainEvidence.ps1"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/PrepareTerrainEvidenceManifest.ps1"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/ValidateTerrainEvidenceManifest.ps1"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/RunTerrainSoak.ps1"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/VerifyInstalledTerrainContract.ps1"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/VerifyTerrainArchitecture.ps1"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/hardware-matrix.json"
			"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Terrain/quality-profiles.json"
			DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain"
		)
	endif()
	endif()
	# Keep the small deterministic animation and export-parity inputs beside the
	# installed validation tooling. The Tests path makes their QA-only role clear;
	# exported games continue to consume cooked TEPAK data, never these sources.
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/Animation/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/Animation"
	)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/UnboundedScenes/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/UnboundedScenes"
		COMPONENT TerraEngineRuntime
	)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/UnboundedScenes/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/UnboundedScenes"
		COMPONENT TerraEngineRuntime
	)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/AnimationExportRuntime/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/AnimationExportRuntime"
	)
	# Runtime acceptance carries its own inputs and scripts. Checkout-only build
	# and baseline helpers are excluded because an installed bundle is not a repo.
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/Locomotion/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/Locomotion"
	)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Tools/Locomotion/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Locomotion"
		FILES_MATCHING PATTERN "*.ps1" PATTERN "*.json" PATTERN "*.md" PATTERN "*.cpp" PATTERN "*.h" PATTERN "*.cs" PATTERN "*.csproj"
		PATTERN "InvokeLocomotionBuild.ps1" EXCLUDE
		PATTERN "CaptureLocomotionBaseline.ps1" EXCLUDE
	)
	if(TARGET TerraEngine-LocomotionFixtureMaterializer)
		install(TARGETS TerraEngine-LocomotionFixtureMaterializer
			RUNTIME DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Locomotion")
		if(WIN32)
			# This direct launcher needs its engine and bundled DLLs beside it;
			# a parent folder or developer PATH is not an installed runtime closure.
			install(FILES $<TARGET_FILE:TerraEngine-Engine>
				$<TARGET_RUNTIME_DLLS:TerraEngine-LocomotionFixtureMaterializer>
				DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Locomotion")
		endif()
	endif()
	install(FILES
		"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/VirtualGeometry/README.md"
		"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/VirtualGeometry/hardening-fixtures.json"
		"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/VirtualGeometry/production-validation-fixtures.json"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/VirtualGeometry"
	)
	install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/Terrain/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/Terrain"
		FILES_MATCHING PATTERN "*.json" PATTERN "*.png" PATTERN "*.raw"
	)
	install(FILES
		"${CMAKE_CURRENT_SOURCE_DIR}/Docs/TerrainAutomation.md"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Docs"
	)
	install(FILES
		"${CMAKE_CURRENT_SOURCE_DIR}/Editor/TerraEngine-Editor/Help/TerrainHelp.md"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Editor/Help"
	)
	# Install the complete deterministic animated-page fixture so installed
	# validation never reaches back into the source checkout for inputs.
	install(DIRECTORY
		"${CMAKE_CURRENT_SOURCE_DIR}/Tests/Fixtures/AnimatedVirtualGeometry/"
		DESTINATION "${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures/AnimatedVirtualGeometry"
	)
	# Install cimgui (TerraEngine-ImGui)
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
		# Target installation removes build-only GLFW paths while preserving
		# cimgui's declared local RUNPATH at each existing consumer location.
		foreach(TERRAENGINE_CIMGUI_RUNTIME_DIR Editor Editor/Managed Launcher)
			install(TARGETS cimgui
				LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/${TERRAENGINE_CIMGUI_RUNTIME_DIR})
		endforeach()
		# The editor directly imports glTF and fastgltf directly uses simdjson;
		# install both real target owners, including their SONAME links.
		install(TARGETS fastgltf simdjson
			LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor)
	else()
		install(FILES $<TARGET_FILE:cimgui> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor)
		install(FILES $<TARGET_FILE:cimgui> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/Managed)
		install(FILES $<TARGET_FILE:cimgui> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher)
	endif()

	# Ship a bundled fallback UI font so runtime UI text rendering works in both
	# the editor and exported builds without depending on any OS-installed font.
	install(FILES
		${CMAKE_CURRENT_SOURCE_DIR}/External/cimgui/imgui/misc/fonts/Roboto-Medium.ttf
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/Fonts
	)
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(FILES
		${CMAKE_CURRENT_SOURCE_DIR}/External/cimgui/imgui/misc/fonts/Roboto-Medium.ttf
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher/Fonts
	)

	# Install dependencies (glfw) to both
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(TARGETS glfw
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
		LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/Engine
	)
	# Install the same bundled GLFW owner beside each existing native consumer.
	if(UNIX AND NOT APPLE)
		# Let CMake emit the target's real SONAME chain; a hard-coded minor
		# version can leave dangling links on Linux or other ELF Unix platforms.
		foreach(TERRAENGINE_GLFW_RUNTIME_DIR Launcher Editor Editor/ExportRuntime Editor/Managed)
			install(TARGETS glfw
				LIBRARY DESTINATION ${ENGINE_INSTALL_DESTINATION}/${TERRAENGINE_GLFW_RUNTIME_DIR})
		endforeach()
	else()
		install(FILES $<TARGET_FILE:glfw> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher)
		install(FILES $<TARGET_FILE:glfw> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor)
		install(FILES $<TARGET_FILE:glfw> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/ExportRuntime)
		install(FILES $<TARGET_FILE:glfw> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor/Managed)

	endif()

	if(UNIX AND NOT APPLE)
		# Linux executables resolve local shared objects from their run
		# directory during smoke validation, so copy vendored runtime libraries
		# beside every native consumer that needs them.
		install(FILES $<TARGET_FILE:volk> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Launcher OPTIONAL)
		install(FILES $<TARGET_FILE:volk> DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor OPTIONAL)
	endif()

# Install rule: every code change must keep the install tree reproducible for downstream users.
install(TARGETS TerraEngineMeshCompiler
	RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
)
# Install rule: every code change must keep the install tree reproducible for downstream users.
install(TARGETS TerraEngineTextureCompiler
	RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
)
# Install rule: every code change must keep the install tree reproducible for downstream users.
install(TARGETS TerraEngineModelPackageCompiler
	RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
)
# Install rule: every code change must keep the install tree reproducible for downstream users.
install(TARGETS TerraEngineShaderCompiler
	RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
)
# Install rule: exported projects and CI can cook physics assets without the UI.
install(TARGETS TerraEnginePhysicsColliderCompiler
	RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
)
# Install the audio cooker next to the other offline editor compilers.
install(TARGETS TerraEngineAudioClipCompiler
	RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
)
if(TARGET TerraEngineTerrainCompiler)
	install(TARGETS TerraEngineTerrainCompiler
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	)
endif()
if(TARGET TerraEngineTerrainTransactionStress)
	install(TARGETS TerraEngineTerrainTransactionStress
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain
	)
	if(WIN32)
		# The stress probe exercises the public engine DLL from the installed tree.
		# Keep its complete runtime closure beside the executable so validation does
		# not accidentally depend on the developer build directory or PATH.
		install(FILES $<TARGET_FILE:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain
		)
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngineTerrainTransactionStress>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain
			OPTIONAL
		)
	endif()
endif()
if(TARGET TerraEngineTerrainFixtureGenerator)
	install(TARGETS TerraEngineTerrainFixtureGenerator TerraEngineTerrainBenchmark
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Terrain
	)
endif()
if(BUILD_TESTING)
	# Install the isolated fault child before sealing the shared artifact manifest.
	add_subdirectory(Tests/Tools/AudioRendererSafety)
	if(WIN32)
		add_test(NAME Engine.RenderPublicationAllocationSafety
			COMMAND ${TERRAENGINE_CORRECTNESS_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
			-File ${CMAKE_SOURCE_DIR}/Tests/Tools/AudioRendererSafety/RunRenderPublicationAllocationSafety.ps1
			-Executable $<TARGET_FILE:RenderPublicationAllocationFixture> -Repetitions 100
			-WatchdogPath ${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/RunWithWatchdog.ps1)
		set_tests_properties(Engine.RenderPublicationAllocationSafety PROPERTIES
			LABELS "Engine;Renderer;Correctness;FailureSafety" RUN_SERIAL TRUE TIMEOUT 135)
		add_test(NAME Audio.ControlAcceptanceContracts
			COMMAND ${TERRAENGINE_CORRECTNESS_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
			-File ${CMAKE_SOURCE_DIR}/Tests/Tools/AudioRendererSafety/TestAudioControlAcceptanceContracts.ps1)
		set_tests_properties(Audio.ControlAcceptanceContracts PROPERTIES LABELS "Audio;Correctness;Protocol" TIMEOUT 120)
	endif()
	install(FILES ${CMAKE_SOURCE_DIR}/Tests/Tools/AudioRendererSafety/TestAudioControlAcceptanceContracts.ps1
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/AudioRendererSafety)
endif()
if(BUILD_TESTING)
	# Install validation executables under the test tree so the installed layout
	# preserves the same production-versus-test boundary as the source tree.
	install(TARGETS TerraEngine-EngineTests TerraEngineCorrectnessProcessFixture
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Engine
	)
	install(TARGETS TerraEngine-EditorTests TerraEngineCorrectnessProcessFixture
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Editor
	)
	install(TARGETS TerraEngineTextureUiFixtureGenerator
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Correctness)
	install(FILES
		${CMAKE_SOURCE_DIR}/Tests/Engine/Runtime/CorrectnessTestSupport.h
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Include/Runtime
	)
	install(FILES
		${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/RunWithWatchdog.ps1
		${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/RunNativeCorrectnessSlice.ps1
		${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/RunInstalledCorrectnessAcceptance.ps1
		${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/RunInstalledTextureUiAcceptance.ps1
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Correctness
	)
	# The gameplay fixture and runner are sealed inputs, never local build output.
	install(FILES
		${CMAKE_SOURCE_DIR}/Tests/Tools/Audio/RunInstalledAudioControlAcceptance.ps1
		${CMAKE_SOURCE_DIR}/Tests/Tools/Audio/AudioControlAcceptanceContract.ps1
		${CMAKE_SOURCE_DIR}/Tests/Tools/Audio/README.md
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Audio)
	install(DIRECTORY ${CMAKE_SOURCE_DIR}/Tests/Tools/Audio/Fixtures/ControlContinuityProject
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Audio/Fixtures
		PATTERN "Build" EXCLUDE PATTERN "Builds" EXCLUDE PATTERN "obj" EXCLUDE
		PATTERN "bin" EXCLUDE PATTERN "Library" EXCLUDE PATTERN "Temp" EXCLUDE)
	# Recovery acceptance consumes only sealed installed runners and authored inputs.
	install(FILES
		${CMAKE_SOURCE_DIR}/Tests/Tools/ContentArchive/RunArchiveSafetyWatchdog.ps1
		${CMAKE_SOURCE_DIR}/Tests/Tools/ContentArchive/RunArchiveSafetyStress.ps1
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/ContentArchive)
	install(DIRECTORY ${CMAKE_SOURCE_DIR}/Tests/Tools/LifecycleRecovery/
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/LifecycleRecovery)
	install(FILES ${CMAKE_SOURCE_DIR}/Tests/Tools/ExportRuntimeBaseline/RunBaseline.ps1
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/ExportRuntimeBaseline)
	install(DIRECTORY
		${CMAKE_SOURCE_DIR}/Tests/Fixtures/ExportRuntimeBaseline
		${CMAKE_SOURCE_DIR}/Tests/Fixtures/PhysicsExportRuntime
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Fixtures
		PATTERN "obj" EXCLUDE PATTERN "bin" EXCLUDE PATTERN "Build" EXCLUDE
		PATTERN "Builds" EXCLUDE PATTERN "Library" EXCLUDE PATTERN "Temp" EXCLUDE)
	install(DIRECTORY ${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/Fixtures/
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Correctness/Fixtures
		# Install authored fixtures only; local SDK validation outputs are not inputs.
		PATTERN "obj" EXCLUDE PATTERN "bin" EXCLUDE PATTERN "Build" EXCLUDE
		PATTERN "Builds" EXCLUDE PATTERN "Library" EXCLUDE PATTERN "Temp" EXCLUDE
	)
	install(FILES ${CMAKE_SOURCE_DIR}/Tests/Editor/AssetPipeline/Fixtures/Gltf/one-material.gltf
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Editor/Fixtures/AssetPipeline/Gltf)
	# Genuine native import tests use the same colocated compiler lookup as the
	# editor. Keep their child executable and matching runtime closure local.
	install(TARGETS TerraEngineModelPackageCompiler
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Editor)
	# Native installed tests must use the DLL closure beside their executable;
	# never resolve an old build-tree engine when validating the installed tree.
	if(WIN32)
		# The generator must load the same installed engine closure as its tests.
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngineTextureUiFixtureGenerator>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Correctness)
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-EngineTests>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Engine
		)
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-EditorTests>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Editor
		)
	endif()
	# Managed native-harness tests need the same self-contained runtimeconfig,
	# deps, runtime and analyzer closure as the installed editor.
	install(DIRECTORY ${MANAGED_OUTPUT_DIR}/
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Editor/Managed
	)
	install(TARGETS TerraEngineAudioStressRunner
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Audio
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Audio
	)
	install(TARGETS
		TerraEnginePhysicsGameplayStress
		TerraEnginePhysicsOptimizationBenchmark
		TerraEnginePhysicsConstraintCharacterStress
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Physics
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Physics
	)
	install(TARGETS TerraEngineAnimationSoakRunner
		RUNTIME DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Animation
		BUNDLE DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Animation
	)
	if(WIN32)
		# Test runners link the production engine DLL. Copy the complete known
		# runtime closure beside each category so clean installed-tree runs work.
		install(FILES $<TARGET_FILE:TerraEngine-Engine>
			$<TARGET_RUNTIME_DLLS:TerraEngineAudioStressRunner>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Audio
		)
		install(FILES $<TARGET_FILE:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Physics
		)
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEnginePhysicsGameplayStress>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Physics
			OPTIONAL
		)
		install(FILES $<TARGET_FILE:TerraEngine-Engine>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Animation
		)
		install(FILES $<TARGET_RUNTIME_DLLS:TerraEngineAnimationSoakRunner>
			DESTINATION ${ENGINE_INSTALL_DESTINATION}/Tests/Tools/Animation
			OPTIONAL
		)
	endif()
endif()



# Configure-time guard: select platform or option behavior before generating build files.
if(WIN32)
	install(PROGRAMS
		${CMAKE_CURRENT_SOURCE_DIR}/External/dxc/windows/bin/x64/dxc.exe
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	)
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(FILES
		${CMAKE_CURRENT_SOURCE_DIR}/External/dxc/windows/bin/x64/dxcompiler.dll
		${CMAKE_CURRENT_SOURCE_DIR}/External/dxc/windows/bin/x64/dxil.dll
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	)
	# Also need DXC for Launcher? No, Launcher just runs. Editor compiles.
else()
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(PROGRAMS
		${CMAKE_CURRENT_SOURCE_DIR}/External/dxc/linux/bin/dxc
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/Editor
	)
	# Ship the authored relative DXC library layout without host library paths.
	# Install rule: every code change must keep the install tree reproducible for downstream users.
	install(FILES
		${CMAKE_CURRENT_SOURCE_DIR}/External/dxc/linux/lib/libdxcompiler.so
		${CMAKE_CURRENT_SOURCE_DIR}/External/dxc/linux/lib/libdxil.so
		# The bundled Editor/dxc retains its authored $ORIGIN/../lib RPATH.
		# Preserve that bin-to-lib relationship instead of relying on host paths.
		DESTINATION ${ENGINE_INSTALL_DESTINATION}/lib
	)
endif()

# Seal only after every runtime, test, shader and authored fixture install rule.
if(BUILD_TESTING)
	add_subdirectory(Tests/Tools/Water)
	configure_file(cmake/WriteCorrectnessArtifactManifest.cmake.in
		${CMAKE_CURRENT_BINARY_DIR}/WriteCorrectnessArtifactManifest.configured.cmake @ONLY)
	file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/WriteCorrectnessArtifactManifest-$<CONFIG>.cmake
		INPUT ${CMAKE_CURRENT_BINARY_DIR}/WriteCorrectnessArtifactManifest.configured.cmake)
	install(SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/WriteCorrectnessArtifactManifest-$<CONFIG>.cmake)
endif()

# Renderer validation seals its dedicated inputs after the shared correctness
# inventory, so installed acceptance never combines old tools with new binaries.
if(BUILD_TESTING AND WIN32)
	add_subdirectory(Tests/Tools/RendererEfficiency)
	# Runtime-memory validation reads the same durable profiler format through
	# the codec target above; keep its installed closure independently sealed.
	add_subdirectory(Tests/Tools/RuntimeMemorySafety)
	# Real readback lifetime evidence has its own protocol and installed closure.
	add_subdirectory(Tests/Tools/ReadbackLifetime)
	add_subdirectory(Tests/Tools/PostProcessing)
endif()

# Installed tool protocol tests own Windows process and compiler fixtures.
if(BUILD_TESTING AND WIN32)
	add_subdirectory(Tests/Tools/Correctness)
endif()

# Visit project-owned directories after target creation, so engine, editor and
# later test/tool targets receive the same policy. Vendored subprojects retain
# their own build settings; no dependency source or flags are rewritten here.
function(terraengine_apply_optimization_policy directory)
	if(directory MATCHES "/External(/|$)")
		return()
	endif()
	get_property(project_targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
	foreach(project_target IN LISTS project_targets)
		# These bundled dependency targets are declared here rather than inside
		# their External subdirectories; preserve their own policy as well.
		if(project_target STREQUAL "basisu" OR project_target STREQUAL "mikktspace" OR project_target STREQUAL "nethost"
			OR project_target STREQUAL "TerraEngineRecastCore" OR project_target STREQUAL "TerraEngineDetourCore")
			continue()
		endif()
		get_target_property(target_kind ${project_target} TYPE)
		if(target_kind STREQUAL "INTERFACE_LIBRARY" OR target_kind STREQUAL "UTILITY")
			continue()
		endif()
		if(ipo_supported)
			get_target_property(automatic_exports ${project_target} WINDOWS_EXPORT_ALL_SYMBOLS)
			# CMake scans ordinary COFF objects to generate automatic DLL exports.
			# MSVC /GL objects contain compiler IR instead, which that scanner cannot
			# read. Keep these DLLs on native objects; explicit-export targets and
			# executables can still use the supported IPO path.
			if(MSVC AND automatic_exports)
				set(target_ipo OFF)
			else()
				set(target_ipo ON)
			endif()
			foreach(configuration RELEASE RELWITHDEBINFO MINSIZEREL)
				set_property(TARGET ${project_target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_${configuration} ${target_ipo})
			endforeach()
		endif()
		# Keep stack checks and IEEE finite-value checks: authored input validation
		# relies on NaN/infinity rejection even in optimized configurations.
		if(MSVC)
			target_compile_options(${project_target} PRIVATE
				$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/Ot>
				$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/Ox>
				/GS
				$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/Oi>)
			target_link_options(${project_target} PRIVATE
				$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/OPT:REF>
				$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:/OPT:ICF>)
		else()
			target_compile_options(${project_target} PRIVATE
				$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:-O3>
				-fno-fast-math)
		endif()
	endforeach()
	get_property(project_subdirectories DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
	foreach(project_subdirectory IN LISTS project_subdirectories)
		terraengine_apply_optimization_policy("${project_subdirectory}")
	endforeach()
endfunction()
terraengine_apply_optimization_policy("${CMAKE_CURRENT_SOURCE_DIR}")

if(BUILD_TESTING AND CMAKE_GENERATOR STREQUAL "Ninja")
	# Ninja's generated all target builds the same inputs as install. Wait for
	# it before staging artifacts, then run CTest against that exact build.
	add_custom_target(Testing
		COMMAND "${CMAKE_COMMAND}" --install "${CMAKE_BINARY_DIR}" --config "$<CONFIG>"
		COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${CMAKE_BINARY_DIR}"
			--build-config "$<CONFIG>" --output-on-failure --no-tests=error
		DEPENDS all
		USES_TERMINAL
		VERBATIM)
endif()
