# Editor tests compile deterministic support and bounded production frontend
# actions. They do not start a platform window, graphics device or launcher.
file(GLOB_RECURSE TERRAENGINE_EDITOR_ANIMATION_TEST_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Animation/*.cpp"
)
# These new suites require the complete real editor closure, rather than this
# older executable's intentionally headless window/service link substitutes.
list(FILTER TERRAENGINE_EDITOR_ANIMATION_TEST_SOURCES EXCLUDE REGEX
	"/(AnimationJobRetryLifecycleTests|AuthoringControlContinuityTests)\\.cpp$")

add_executable(TerraEngine-EditorTests
	EditorTests.cpp
	Water/WaterPoolAuthoringTests.cpp
	Water/WaterGraphicsSettingsTests.cpp
	Water/WaterSourceInteractionAuthoringTests.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/WaterAuthoringHandles.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/WaterAuthoringControls.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/WaterOutdoorAuthoringControls.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/WaterWaveAuthoringControls.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/WaterQualityControls.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/WaterInteractionSourceControls.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/WaterOutdoorAuthoringHandles.cpp
	Scene/EditorTransactionReceiptBatchTests.cpp
	Export/ExportLifecycleTests.cpp
	# Lifecycle recovery cases use the same production gate and watcher paths.
	Export/ExportArtifactValidationTests.cpp
	AssetPipeline/AssetDiscoveryRecoveryTests.cpp
	# Private import candidates must be pruned before the browser queries status.
	AssetPipeline/AssetImportTemporaryPathTests.cpp
	AssetPipeline/AssetImportAdmissionTests.cpp
	Scene/SceneSaveFailureSafetyTests.cpp
	# The actual export frontend actions share the production window/controller.
	# Tests instantiate it without starting a platform window or graphics device.
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/BuildProfilesWindow.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Framework/EditorWindow.cpp
	${CMAKE_SOURCE_DIR}/External/ImGuiFileDialog/ImGuiFileDialog.cpp
	Audio/AudioClipCompilerTests.cpp
	Audio/AudioImportPlaybackTests.cpp
	Audio/AudioAuthoringPersistenceTests.cpp
	Audio/AudioControlPersistenceTests.cpp
	Audio/AudioEditorControlTests.cpp
	Audio/AudioExportTests.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/AudioClipCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/NavigationGeometryCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/Export/NavigationExportDependencies.cpp
	# Navigation editor contract tests link the same deterministic support code
	# used by the production editor; only the thin ImGui window remains UI-facing.
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Navigation/NavigationInspectorSupport.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Locomotion/LocomotionInspectorSupport.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/LocomotionAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Navigation/NavigationSceneOverlay.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Navigation/NavigationAuthoringTransactions.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/NavigationAutomationProvider.cpp
	${TERRAENGINE_EDITOR_ANIMATION_TEST_SOURCES}
	${TERRAENGINE_TERRAIN_EDITOR_TEST_SOURCES}
	# Terrain editor tests exercise the real provider-neutral creation/session
	# implementation instead of local mocks. UI windows remain on the production
	# editor target; only the small deterministic services are linked here.
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/TerrainCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainCreationService.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainAuthoringSession.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainPicking.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainBrushPresetStore.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainAuthoringSystem.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainHistoryCommand.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainDirtyState.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainSurfaceBrush.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainHoleBrush.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainProceduralOperators.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainHydraulicErosion.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainThermalErosion.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainProceduralJobs.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainResizeJobs.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainSplineGrader.cpp
	# The schema contract test links the same lowering implementation used by
	# the installed automation provider, avoiding a test-only validator fork.
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/TerrainAutomationSchema.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/TerrainAutomationProvider.cpp
	# Keep the generation-safe adapter available to editor contract tests. It
	# only queues typed transactions and never mutates live roots from JSON.
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainAutomationAdapter.cpp
	Export/ArchiveSerializationTests.cpp
	Export/BuildProfileCollectionTests.cpp
	Export/BuildProfileEdgeTests.cpp
	Export/BuildProfileRoundTripTests.cpp
	Export/ExportEvidenceTests.cpp
	Export/ExportOutputTransactionTests.cpp
	Export/ExportPathNormalizerTests.cpp
	Export/ExportPackageValidatorTests.cpp
	Export/ExportRuntimeBaselineSampleTests.cpp
	Export/ExportScriptBindingRewriterTests.cpp
	Export/ExportValidatorManagedSourceTests.cpp
	Export/ExportValidatorTests.cpp
	Export/ExportParityTests.cpp
	Export/PhysicsExportManifestTests.cpp
	Export/PhysicsExportValidationTests.cpp
	Export/PhysicsExportParityTests.cpp
	Export/NavigationExportParityTests.cpp
	Project/NavigationProjectLifecycleTests.cpp
	Export/NavigationExportTests.cpp
	Export/HeadlessExportBaselineTests.cpp
	Export/HeadlessExportContractTests.cpp
	Export/HeadlessExportDocumentationTests.cpp
	Export/HeadlessExportPipelineTests.cpp
	Export/LinuxPlatformExportTests.cpp
	Export/MaterialExportValidationTests.cpp
	Export/MaterialPreviewContractTests.cpp
	Export/NativeAotProjectWorkspaceTests.cpp
	Export/PackRoundTripTests.cpp
	Export/PackagingRequestValidationTests.cpp
	Export/ResidencyPolicyExportTests.cpp
	Export/StreamingPolicyExportTests.cpp
	Export/VirtualGeometryExportTests.cpp
	Export/VirtualGeometryScalingExportTests.cpp
	Profiling/ProfilerCaptureStoreTests.cpp
	Profiling/ProfilerWindowTests.cpp
	Profiling/ProfilerIdleOverheadTests.cpp
	Project/LinuxScriptCompilationTests.cpp
	Project/LinuxScriptEditorLaunchTests.cpp
	Project/LinuxScriptWorkspaceTests.cpp
	Project/PreferencesWindowTests.cpp
	Project/ProjectSettingsWindowTests.cpp
	Project/ProjectSettingsMenuInventoryTests.cpp
	Project/ProjectSettingsPersistenceTests.cpp
	Project/WorkspaceLayoutSectionRestoreTests.cpp
	Project/ManagedReadinessTests.cpp
	Project/ProjectReadinessPerformanceTests.cpp
	Core/EditorCommandLineTests.cpp
	Core/EditorRuntimeLayoutTests.cpp
	Core/EditorStartupRendererConfigurationTests.cpp
	Core/EditorPostFrameBoundaryTests.cpp
	Core/MainEditorToolbarTests.cpp
	Core/InspectorDisplayNameTests.cpp
	Core/InspectorComponentHeaderTests.cpp
	VirtualGeometry/VirtualGeometryProductionScaffoldingTests.cpp
	VirtualGeometry/VirtualGeometryDiagnosticsTests.cpp
	VirtualGeometry/DenseAnimatedVirtualGeometryFixtureTests.cpp
	# Read-only scratch diagnostics use the exact serializer linked by the editor.
	Automation/RendererScratchDiagnosticsTests.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/RendererScratchDiagnostics.cpp
	Automation/EditorAutomationServiceTests.cpp
	Automation/EditorAutomationRegistryTests.cpp
	Automation/EditorAutomationJobTests.cpp
	Automation/EditorAutomationLogTests.cpp
	Automation/EditorAutomationIdempotencyTests.cpp
	Automation/EditorAutomationSchedulerTests.cpp
	Automation/EditorAutomationTransactionTests.cpp
	Automation/EditorMcpHistoryTests.cpp
	Automation/EditorReflectionWorkerBoundaryTests.cpp
	Automation/EditorMcpBridgeContractTests.cpp
	Automation/EditorMcpBridgeSafetyTests.cpp
	Automation/EditorMcpCameraImageContractTests.cpp
	Automation/EditorMcpCameraImageSafetyTests.cpp
	Automation/EditorMcpProjectLifecycleTests.cpp
	Automation/EditorMcpSceneLifecycleTests.cpp
	Automation/EditorMcpExportJobTests.cpp
	Automation/EditorMcpEndToEndTests.cpp
	Automation/EditorMcpPlayModeTests.cpp
	Automation/EditorMcpStructuredLogTests.cpp
	Automation/EditorMcpAssetOrganizationTests.cpp
	Automation/EditorMcpPrefabTests.cpp
	Automation/EditorMcpScriptTests.cpp
	Automation/EditorMcpBuildProfileTests.cpp
	Automation/EditorMcpSettingsTests.cpp
	Automation/EditorMcpSceneViewTests.cpp
	Automation/UnboundedWorldAutomationTests.cpp
	Automation/SceneViewAutomationLinkStubs.cpp
	Automation/PrefabAuthoringServiceLinkStubs.cpp
	Automation/EditorMcpProfilerTests.cpp
	Automation/EditorAutomationExtensibilityTests.cpp
	Automation/EditorMcpPhysicsContractTests.cpp
	Automation/EditorMcpPhysicsSafetyTests.cpp
	Automation/EditorMcpTransportTests.cpp
	Automation/CurrentProjectCompatibilityTests.cpp
	Automation/EditorMcpAssetImportTests.cpp
	Automation/EditorMcpAssetImportSafetyTests.cpp
	Automation/ProfilerDiagnosticsAutomationTests.cpp
	Automation/FramePublicationToolContractTests.cpp
	Automation/RendererRecoveryAutomationTests.cpp
	Automation/VirtualGeometryAutomationTests.cpp
	Automation/VirtualGeometryCapabilityAutomationTests.cpp
	Automation/VirtualGeometryScalingAutomationTests.cpp
	AssetPipeline/ModelPackageImportResultTests.cpp
	AssetPipeline/FbxPackageImporterTests.cpp
	AssetPipeline/FbxReimportTests.cpp
	AssetPipeline/FbxMaterialTextureTests.cpp
	AssetPipeline/FbxMaterialAssignmentTests.cpp
	AssetPipeline/FbxImportDiagnosticsTests.cpp
	AssetPipeline/FbxPackageBrowserContractTests.cpp
	AssetPipeline/FbxReadOnlySubAssetTests.cpp
	AssetPipeline/AssetDatabaseCancellationTests.cpp
	AssetPipeline/TextureCompilerWorkerTests.cpp
	AssetPipeline/NavigationGeometryCompilerTests.cpp
	Navigation/NavigationAuthoringTests.cpp
	Navigation/NavigationHistoryTests.cpp
	Navigation/NavigationDiagnosticsTests.cpp
	Navigation/NavigationAutomationTests.cpp
	Navigation/NavigationAgentAutomationTests.cpp
	Navigation/NavigationOutcomeParityTests.cpp
	Navigation/NavigationAgentAuthoringTests.cpp
	Locomotion/LocomotionAuthoringTests.cpp
	Locomotion/LocomotionAutomationTests.cpp
	Locomotion/LocomotionExportTests.cpp
	Navigation/NavigationAgentPreviewTests.cpp
	Navigation/NavigationAgentPersistenceParityTests.cpp
	AssetPipeline/GltfPackageImporterTests.cpp
	AssetPipeline/GltfMaterialTextureTests.cpp
	AssetPipeline/GltfMaterialAssignmentTests.cpp
	AssetPipeline/GltfImportDiagnosticsTests.cpp
	AssetPipeline/GltfUnsupportedFeatureTests.cpp
	AssetPipeline/GltfImportFailureTests.cpp
	AssetPipeline/GltfReimportTests.cpp
	AssetPipeline/VirtualGeometryInspectorTests.cpp
	AssetPipeline/VirtualGeometryAttributeSimplificationTests.cpp
	AssetPipeline/VirtualGeometryClusterDagTests.cpp
	AssetPipeline/VirtualGeometryCompactFormatTests.cpp
	AssetPipeline/VirtualGeometryDeterministicBuildTests.cpp
	AssetPipeline/VirtualGeometryScalingAssetPipelineTests.cpp
	AssetPipeline/VirtualGeometryMeshCompilerTests.cpp
	AssetPipeline/VirtualGeometryPageProfileTests.cpp
	AssetPipeline/VirtualGeometryStableIdentityTests.cpp
	AssetPipeline/VirtualGeometryQuantizationProfileTests.cpp
	AssetPipeline/VirtualGeometryQuantizationBoundaryTests.cpp
	AssetPipeline/VirtualGeometryProductionBlockTests.cpp
	AssetPipeline/VirtualGeometryRecookPublicationTests.cpp
	AssetPipeline/VirtualGeometryDirectRouteCookTests.cpp
	AssetPipeline/DeformableDemandedPageFormatTests.cpp
	AssetPipeline/VirtualGeometryPackageImportTests.cpp
	AssetPipeline/VirtualGeometryCanonicalRejectionTests.cpp
	Automation/VirtualGeometryProductionAutomationTests.cpp
	Export/VirtualGeometryBenchmarkExportTests.cpp
	Renderer/GameViewStatsOverlayTests.cpp
	Renderer/CheckedImGuiVulkanBridgeTests.cpp
	Renderer/ViewportTextureRetirementTests.cpp
	Renderer/RendererRecoveryEditorTests.cpp
	Renderer/RendererRecoveryWindowTests.cpp
	Renderer/PostProcessViewTests.cpp
	Renderer/ResourceResidencyWindowTests.cpp
	Renderer/SceneViewDisplayToggleTests.cpp
	Renderer/SceneViewMarkerOverlayTests.cpp
	Renderer/SceneViewMarkerPerformanceTests.cpp
	Renderer/SceneViewOrientationWidgetTests.cpp
	Renderer/SceneViewOverlayAccessibilityTests.cpp
	Renderer/SceneViewOverlayRendererUnavailableTests.cpp
	Renderer/SceneViewToolbarOverlayTests.cpp
	Renderer/SceneViewToolbarSnapTests.cpp
	Renderer/VirtualGeometryDebugViewTests.cpp
	Renderer/VirtualGeometryHardeningDebugViewTests.cpp
	Renderer/VirtualGeometryScalingDebugViewTests.cpp
	Renderer/UnboundedRenderViewTests.cpp
	# Virtual geometry asset-pipeline, automation, and export tests will be
	# registered here when their story-specific test files are added.
	Scene/ArchitectureHardeningPlayModeTests.cpp
	Scene/FullParallelFrameDiagnosticsTests.cpp
	Scene/RuntimeLayoutDiagnosticsTests.cpp
	Scene/SceneViewMarkerSelectionTests.cpp
	Scene/SceneViewOverlaySchedulerTests.cpp
	Scene/TransactionalMutationDiagnosticsWindowTests.cpp
	Scene/TransactionalMutationUndoTests.cpp
	Scene/PrefabAuthoringWorkflowTests.cpp
	Project/RendererRecoveryProjectSaveTests.cpp
	Project/SceneViewOverlayPreferenceTests.cpp
	Physics/PhysicsPlayModeTests.cpp
	Physics/PhysicsColliderCompilerTests.cpp
	Physics/PhysicsMaterialAssetTests.cpp
	Physics/PhysicsInspectorTests.cpp
	Physics/PhysicsPrefabUndoTests.cpp
	Physics/PhysicsProjectSettingsTests.cpp
	Physics/PhysicsSceneViewTests.cpp
	Physics/PhysicsPlayModeSoakTests.cpp
	Physics/PhysicsDiagnosticsWindowTests.cpp
	Physics/PhysicsEditorPerformanceTests.cpp
	Performance/PerformanceTestFixtures.cpp
	Profiling/RendererRecoveryProfilerTests.cpp
	Scene/SchedulerPlayModeGraphTests.cpp
	Scene/SceneRuntimeParityTests.cpp
	Scene/StreamingEditorWorkflowTests.cpp
	Scene/UnboundedSceneAuthoringTests.cpp
	Scene/UnboundedScenePersistenceTests.cpp
	Hierarchy/HierarchyVirtualizationTests.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Subsystems/PrefabAuthoringSubsystem.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Subsystems/ScriptCompilationSubsystem.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Subsystems/UndoRedoSystem.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Core/EditorCommandLine.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Core/EditorRuntimeLayout.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Core/EditorStartupRendererConfiguration.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Core/CheckedImGuiVulkanBridge.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Core/ViewportTextureRegistry.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/AnimationPreviewController.cpp
	# Animation authoring and automation tests link the same UI-independent
	# production models used by the installed editor and MCP provider.
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/AnimationAuthoringTransaction.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/AnimationControllerAuthoringService.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/AnimationOverlays.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/AnimationPrefabIntegration.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/AnimationRecorder.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Animation/AnimationSceneHandles.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Assets/AnimationAssetActions.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Project/EditorPreferencesStorage.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Project/ProjectManager.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Project/ManagedReadinessManifest.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Project/ScriptWorkspaceService.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Assets/AssetDatabase.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Assets/FileWatcher.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorAutomationService.cpp
	${CMAKE_SOURCE_DIR}/Tests/Support/RendererEfficiency/Editor/EditorRendererEfficiencyValidation.cpp
	${CMAKE_SOURCE_DIR}/Tests/Support/RendererEfficiency/Editor/RendererEfficiencyFixtureBindings.cpp
	# Test the same causal publication gate used by the installed editor host.
	${CMAKE_SOURCE_DIR}/Tests/Support/RendererEfficiency/Editor/RendererEfficiencyScenePublication.cpp
	${CMAKE_SOURCE_DIR}/Tests/Support/RendererEfficiency/Editor/RendererEfficiencyEvidenceExport.cpp
	${CMAKE_SOURCE_DIR}/Tests/Support/RendererEfficiency/Editor/RendererEfficiencyInstallIdentity.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererEfficiencyDeviceRecreationTests.cpp
	Automation/RendererEfficiencyAutomationTests.cpp
	# Exercise production export rejection and independent overhead availability.
	Automation/RendererEfficiencyEvidenceTests.cpp
	# Owned fixture edits use the existing atomic scene queue and flush boundary.
	Automation/RendererEfficiencyMutationTests.cpp
	Automation/RendererEfficiencyControlTransitionExportTests.cpp
	# P2 ingress/export cases stay headless; native acceptance is a separate gate.
	Automation/RendererEfficiencyLightingEvidenceTests.cpp
	Automation/RendererEfficiencyDepthEvidenceExportTests.cpp
	Automation/RendererEfficiencyDepthFixtureTests.cpp
	Automation/RendererEfficiencyShadowBatchExportTests.cpp
	Automation/RendererEfficiencyShadowBatchFixtureTests.cpp
	Automation/RendererEfficiencyStaticShadowFixtureTests.cpp
	${CMAKE_SOURCE_DIR}/Tests/Tools/RendererEfficiency/StaticShadowFixture.cpp
	${CMAKE_SOURCE_DIR}/Tests/Tools/RendererEfficiency/ShadowBatchingFixture.cpp
	${CMAKE_SOURCE_DIR}/Tests/Tools/RendererEfficiency/ShadowInvalidationFixture.cpp
	Automation/RendererEfficiencyLightingFixtureTests.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorAutomationRegistry.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorAutomationTransaction.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorAutomationJobService.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorAutomationLogStore.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorAutomationIdempotencyStore.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorMcpBridge.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/EditorMcpTransport.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/AutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/ProjectSceneAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/AssetPrefabAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/ScriptBuildAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/EditorDiagnosticsAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/HistoryPlayModeAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/AuthoringAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/PhysicsAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/AudioAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/AnimationAutomationSchemas.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/AnimationAutomationTransactions.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/AnimationAutomationJobs.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/AnimationAssetOperations.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/AnimationControllerOperations.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/AnimationAdvancedOperations.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/AnimationRuntimeOperations.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation/Providers/AnimationAutomationProvider.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SceneViewOrientationWidget.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SceneViewCameraState.cpp
	Core/EditorWindowRttiStubs.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SceneViewMarkerPipeline.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SceneViewOverlayIcons.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SceneViewOverlayMarkers.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/SceneViewOverlayTypes.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/MeshCompiler.cpp
	${TERRAENGINE_VIRTUAL_GEOMETRY_ASSET_COMPILER_SOURCES}
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/AnimationClipCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/MotionDatabaseCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/MotionDatabaseAuthoringHost.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RetargetEditorWindow.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RagdollEditorWindow.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/TextureCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/ShaderCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/ModelPackageImporter.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/FbxPackageImporter.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/GltfImportTypes.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/GltfPackageImporter.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/MaterialAssetWriter.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/PhysicsColliderCompiler.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/PhysicsMaterialAssetWriter.cpp
	${CMAKE_SOURCE_DIR}/Engine/Resource/MaterialRuntimeContract.cpp
	${CMAKE_SOURCE_DIR}/Tools/HeadlessExport/HeadlessExportCommandLine.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Profiling/ProfilerCaptureStore.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Profiling/EditorProfilerService.cpp
	${CMAKE_SOURCE_DIR}/Engine/Profiling/ProfilerCapture.cpp
	${CMAKE_SOURCE_DIR}/Engine/Profiling/ProfilerJournalV1.cpp
)

add_test(NAME Editor.AudioClipCompiler COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.AudioClipCompiler PROPERTIES
	LABELS "Editor;Audio;AssetPipeline"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Audio.Compile")

# Audio editor tests are state based, so CI does not need an audible hardware device.
add_test(NAME Editor.AudioIntegration COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.AudioIntegration PROPERTIES
	LABELS "Editor;Audio;AssetPipeline;Export"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.AudioImportPlayback,Editor.AudioAuthoring,Editor.AudioControl,Editor.AudioExport")

target_include_directories(TerraEngine-EditorTests
	PRIVATE
		${CMAKE_SOURCE_DIR}/External/ImGuiFileDialog
		${CMAKE_CURRENT_SOURCE_DIR}
		${CMAKE_SOURCE_DIR}
		${CMAKE_SOURCE_DIR}/Engine
		${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Core
		${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Project
		${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Subsystems
		${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Assets
		${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Automation
		${CMAKE_SOURCE_DIR}/Editor/AssetCompilers
		${CMAKE_SOURCE_DIR}/Editor/Export
		${CMAKE_SOURCE_DIR}/Tools/HeadlessExport
		${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Profiling
		${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain
		${CMAKE_SOURCE_DIR}/External/basisu/encoder
		${CMAKE_SOURCE_DIR}/External/basisu/transcoder
		${CMAKE_SOURCE_DIR}/External/basisu/zstd
		${CMAKE_SOURCE_DIR}/External/cimgui/imgui
		${CMAKE_SOURCE_DIR}/External/json/single_include
)

set_target_properties(TerraEngine-EditorTests PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	# Installed tests resolve their bundled native owners relative to this
	# Tests category, so clean runs never depend on build-tree loader paths.
	set_target_properties(TerraEngine-EditorTests PROPERTIES
		INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}/../../Engine;${TERRAENGINE_LOCAL_RPATH}/../../Editor")
endif()

# Native file-sharing/hash identity tests exercise Windows-only contracts.
# Keep source selection and registry guards aligned on non-Windows hosts.
if(WIN32)
	target_sources(TerraEngine-EditorTests PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}/Automation/RendererEfficiencyInstallIdentityTests.cpp)
endif()

if(MSVC)
	# The editor test binary intentionally compiles production translation units with
	# extensive reflection and automation coverage, which can exceed COFF's default
	# section count in optimized builds. /bigobj preserves that coverage.
	target_compile_options(TerraEngine-EditorTests PRIVATE /FS /bigobj)
endif()

target_compile_definitions(TerraEngine-EditorTests
	PRIVATE
		TERRAENGINE_EDITOR_TESTS
		TERRAENGINE_APPLICATION_VALIDATION=1
		XXH_STATIC_LINKING_ONLY
		ZSTD_STATIC_LINKING_ONLY
		TERRAENGINE_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

target_link_libraries(TerraEngine-EditorTests
	PRIVATE
		TerraEngine-Engine
		TerraEngine-ExportSupport
		cimgui
		Threads::Threads
		assimp::assimp
		fastgltf::fastgltf
		meshoptimizer
		mikktspace
		basisu
		# This shared test-only decoder inspects actual MCP image content.
		TerraEngineCaptureDecodeAssertions
		libzstd_static
		xxhash
)

# Script-workspace tests must consume the managed bridge and source generator
# produced by this CMake build. Declaring the dependency prevents a developer's
# pre-existing Engine/Managed/bin output from masking a clean-checkout failure.
add_dependencies(TerraEngine-EditorTests
	TerraEngine
	TerraEngine.Export.Generator
)

if(WIN32)
	# Match the editor's OS hashing API when exercising native install identities.
	target_link_libraries(TerraEngine-EditorTests PRIVATE ws2_32 bcrypt)
endif()

if(WIN32)
	add_custom_command(TARGET TerraEngine-EditorTests POST_BUILD
		# Editor tests now exercise shared engine scene code, so copy dependent
		# runtime DLLs beside the executable just like the engine test target does.
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			$<TARGET_RUNTIME_DLLS:TerraEngine-EditorTests>
			$<TARGET_FILE_DIR:TerraEngine-EditorTests>
		# ScriptWorkspaceService resolves managed assets relative to the running
		# executable. Stage the CMake-owned outputs there so synchronization tests
		# remain self-contained when no direct dotnet bin directory exists.
		COMMAND ${CMAKE_COMMAND} -E make_directory
			"$<TARGET_FILE_DIR:TerraEngine-EditorTests>/Managed/Analyzers"
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"${MANAGED_OUTPUT_DIR}/TerraEngine.CSharp.dll"
			"$<TARGET_FILE_DIR:TerraEngine-EditorTests>/Managed/TerraEngine.CSharp.dll"
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			"${MANAGED_OUTPUT_DIR}/Analyzers/TerraEngine.Export.Generator.dll"
			"$<TARGET_FILE_DIR:TerraEngine-EditorTests>/Managed/Analyzers/TerraEngine.Export.Generator.dll"
		COMMAND_EXPAND_LISTS
	)
endif()

add_test(NAME Editor.ExportUnitTests COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.ExportUnitTests PROPERTIES LABELS "Editor"
	ENVIRONMENT "TERRAENGINE_TEST_EXCLUDE_FILTER=Editor.ExportLifecycle,Editor.AssetDiscoveryRecovery,Editor.AssetImportAdmission,Editor.ExportArtifactValidation,Editor.ExportRetention,Editor.Water.,Water.Graphics."
)

add_test(NAME Editor.Water.PoolAuthoring COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Water.PoolAuthoring PROPERTIES
	LABELS "Editor;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Water."
)
add_test(NAME Editor.Water.GraphicsSettings COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Water.GraphicsSettings PROPERTIES
	LABELS "Editor;Water;Renderer"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Graphics."
)

add_test(NAME Editor.HeadlessExport COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.HeadlessExport PROPERTIES
	LABELS "Editor;Export;HeadlessExport"
	# This lane already runs transaction, parity, and documentation cases.
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=HeadlessExport,ExportEvidence,ExportOutputTransaction,ExportParity"
)

add_test(NAME Editor.ExportBaseline COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.ExportBaseline PROPERTIES
	LABELS "Editor;Export;HeadlessExport;Baseline"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=ExportRuntimeBaseline"
)

add_test(NAME Editor.VirtualGeometryFoundation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.VirtualGeometryFoundation PROPERTIES
	LABELS "Editor;VirtualGeometry"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry,Editor.AssetPipeline.ModelPackage,Editor.Automation"
)

# Keep the installed/package contract selectable without running the complete
# editor registry. The filter also covers migration, benchmark-claim, and
# automation contract cases introduced for the production-readiness phase.
add_test(NAME Editor.VirtualGeometryProductionContracts COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.VirtualGeometryProductionContracts PROPERTIES
	LABELS "Editor;VirtualGeometry;Production;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Editor.Production,VirtualGeometry.Editor.AssetPipeline.CanonicalProduction,VirtualGeometry.Editor.Export.Benchmark,VirtualGeometry.Editor.Automation"
)

add_test(NAME Editor.VirtualGeometryHardening COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.VirtualGeometryHardening PROPERTIES
	LABELS "Editor;VirtualGeometry;Hardening"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Editor.Hardening"
)

add_test(NAME Editor.VirtualGeometryAssetPipeline COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.VirtualGeometryAssetPipeline PROPERTIES
	LABELS "Editor;VirtualGeometry;AssetPipeline"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.AssetPipeline.VirtualGeometry,VirtualGeometry.Editor.PackageImport,VirtualGeometry.Editor.Inspector,VirtualGeometry.Editor.AssetDatabase"
)

add_test(NAME Editor.AssetDatabaseCancellation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.AssetDatabaseCancellation PROPERTIES
	LABELS "Editor;AssetPipeline;Cancellation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=AssetDatabaseCancellation"
)

add_test(NAME Editor.VirtualGeometryAutomation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.VirtualGeometryAutomation PROPERTIES
	LABELS "Editor;VirtualGeometry;Automation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Editor.Automation"
)

add_test(NAME Editor.VirtualGeometryExport COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.VirtualGeometryExport PROPERTIES
	LABELS "Editor;VirtualGeometry;Export"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Editor.Export,VirtualGeometry.Editor.DebugView"
)

add_test(NAME Editor.VirtualGeometryDiagnostics COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.VirtualGeometryDiagnostics PROPERTIES
	LABELS "Editor;VirtualGeometry;Diagnostics"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Editor.Diagnostics"
)

add_test(NAME Editor.ProfilerIdleOverhead COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.ProfilerIdleOverhead PROPERTIES
	LABELS "Editor;Profiler;Performance"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.ProfilerIdleOverhead"
)

add_test(NAME Editor.DenseAnimatedVirtualGeometryFixture COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.DenseAnimatedVirtualGeometryFixture PROPERTIES
	LABELS "Editor;VirtualGeometry;Animation;Fixture"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Editor.DenseAnimatedFixture"
)

add_test(NAME Editor.CurrentProjectCompatibility COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.CurrentProjectCompatibility PROPERTIES
	LABELS "Editor;Automation;Compatibility"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Automation.CurrentProjectCompatibility"
)

add_test(NAME Editor.HierarchyVirtualization COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.HierarchyVirtualization PROPERTIES
	LABELS "Editor;Hierarchy;Performance"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Hierarchy.Virtualization"
)

add_test(NAME Editor.RendererRecovery COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.RendererRecovery PROPERTIES
	LABELS "Editor;RendererRecovery;DeviceLoss"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=RendererRecovery,ExportPackageValidator,LinuxPlatformExport"
)

add_test(NAME Editor.PhysicsWorkflows COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.PhysicsWorkflows PROPERTIES
	LABELS "Editor;Physics;Workflows"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Editor"
)

add_test(NAME Editor.PhysicsAssetPipeline COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.PhysicsAssetPipeline PROPERTIES
	LABELS "Editor;Physics;AssetPipeline"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Editor.ColliderCompiler,Physics.Editor.Material"
)

add_test(NAME Editor.PhysicsDiagnostics COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.PhysicsDiagnostics PROPERTIES
	LABELS "Editor;Physics;Diagnostics"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.PhysicsInspector,Editor.PhysicsPrefabUndo,Editor.PhysicsProjectSettings,Physics.SceneView,Physics.Diagnostics"
)

add_test(NAME Editor.PhysicsPerformance COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.PhysicsPerformance PROPERTIES
	LABELS "Editor;Physics;Performance"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Editor.Performance"
)

add_test(NAME Editor.PhysicsAutomation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.PhysicsAutomation PROPERTIES
	LABELS "Editor;Physics;Automation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.MCP.Physics"
)

add_test(NAME Editor.PhysicsExport COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.PhysicsExport PROPERTIES
	LABELS "Editor;Physics;Export"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=PhysicsExport"
)

add_test(NAME Editor.PhysicsSoak COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.PhysicsSoak PROPERTIES
	LABELS "Editor;Physics;Stress;Soak"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Editor.Soak"
)

# Keep design-time navigation evidence split by authoring, saved-cache/export,
# and automation diagnostics so an installed-editor regression is actionable.
add_test(NAME Editor.Navigation.Authoring COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Navigation.Authoring PROPERTIES
	LABELS "Editor;Navigation;Authoring;History"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.NavigationAuthoring,Editor.NavigationHistory,Navigation.Editor.Compiler"
)
add_test(NAME Editor.Navigation.DiagnosticsAutomation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Navigation.DiagnosticsAutomation PROPERTIES
	LABELS "Editor;Navigation;Diagnostics;Automation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Navigation.Diagnostics,Editor.Navigation.Automation,Editor.NavigationProjectLifecycle,Editor.Navigation.OutcomeParity"
)
add_test(NAME Editor.Navigation.Export COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Navigation.Export PROPERTIES
	LABELS "Editor;Navigation;Export;Headless"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.NavigationExport,Editor.NavigationExportParity"
)
add_test(NAME Editor.Navigation.Agents COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Navigation.Agents PROPERTIES
	LABELS "Editor;Navigation;Agent;Automation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Navigation.Agent"
)

# Editor animation tests share one durable filter so later authoring and MCP
# stories can add files without reopening this central registration list.
add_test(NAME Editor.Animation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Animation PROPERTIES
	LABELS "Editor;Animation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Animation"
)
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Editor/Terrain/TerrainAutomationContractTests.cpp")
	target_compile_definitions(TerraEngine-EditorTests PRIVATE TERRAENGINE_HAS_TERRAIN_AUTOMATION_CONTRACT_TESTS=1)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Editor/Terrain/TerrainAutomationJobTests.cpp")
	target_compile_definitions(TerraEngine-EditorTests PRIVATE TERRAENGINE_HAS_TERRAIN_AUTOMATION_JOB_TESTS=1)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Editor/Terrain/TerrainAutomationParityTests.cpp")
	target_compile_definitions(TerraEngine-EditorTests PRIVATE TERRAENGINE_HAS_TERRAIN_AUTOMATION_PARITY_TESTS=1)
endif()

add_test(NAME Editor.Terrain.Foundation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.Foundation PROPERTIES
	LABELS "Editor;Terrain;Foundation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain."
)

add_test(NAME Editor.Terrain.CreateSculpt COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.CreateSculpt PROPERTIES
	LABELS "Editor;Terrain;Create;Sculpt"
	# The executable uses behavior-specific names; select the real creation,
	# sculpt-session, and preset tests instead of an empty umbrella substring.
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainCreation,Editor.TerrainSculpt,Terrain.CreateSculpt"
)

add_test(NAME Editor.Terrain.Layers COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.Layers PROPERTIES
	LABELS "Editor;Terrain;Surface;Layers"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainLayers")

add_test(NAME Editor.Terrain.MappingPreview COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.MappingPreview PROPERTIES
	LABELS "Editor;Terrain;Mapping;Preview;Transactions"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainLayers.Mapping,Editor.TerrainLifecycle.Mapping")

add_test(NAME Editor.Terrain.Compatibility COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.Compatibility PROPERTIES
	LABELS "Editor;Terrain;Format;Compatibility;Recovery"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainCreation.TERRAROOT1,Editor.TerrainSaveRecovery.TERRAROOT1")

add_test(NAME Editor.Terrain.CollisionAlignment COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.CollisionAlignment PROPERTIES
	LABELS "Editor;Terrain;Physics;Collision"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=TerrainCollision")

add_test(NAME Editor.Terrain.Procedural COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.Procedural PROPERTIES
	LABELS "Editor;Terrain;Procedural;Cancellation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=TerrainProcedural,TerrainSpline")

if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Editor/Terrain/TerrainAutomationContractTests.cpp"
	OR EXISTS "${CMAKE_SOURCE_DIR}/Tests/Editor/Terrain/TerrainAutomationJobTests.cpp"
	OR EXISTS "${CMAKE_SOURCE_DIR}/Tests/Editor/Terrain/TerrainAutomationParityTests.cpp")
	add_test(NAME Editor.Terrain.Automation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
	set_tests_properties(Editor.Terrain.Automation PROPERTIES
		LABELS "Editor;Terrain;Automation;Parity;Jobs"
		ENVIRONMENT "TERRAENGINE_TEST_FILTER=TerrainAutomation,Terrain.Automation")
endif()

add_test(NAME Editor.Terrain.History COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.History PROPERTIES
	LABELS "Editor;Terrain;History"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainHistory"
)

add_test(NAME Editor.Terrain.Resize COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.Resize PROPERTIES
	LABELS "Editor;Terrain;Resize;Expansion;Crop;History"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainResize"
)

add_test(NAME Editor.Terrain.SaveRecovery COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.SaveRecovery PROPERTIES
	LABELS "Editor;Terrain;Save;Recovery;Lifecycle"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainSaveRecovery,Editor.TerrainLifecycle"
)

add_test(NAME Editor.Locomotion.Authoring COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Locomotion.Authoring PROPERTIES
	LABELS "Editor;Locomotion;Authoring;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Locomotion.Authoring"
)

add_test(NAME Editor.Locomotion.Automation COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Locomotion.Automation PROPERTIES
	LABELS "Editor;Locomotion;Automation;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.Locomotion.Automation"
)

add_test(NAME Editor.Terrain.LargeWorld COMMAND $<TARGET_FILE:TerraEngine-EditorTests>)
set_tests_properties(Editor.Terrain.LargeWorld PROPERTIES
	LABELS "Editor;Terrain;LargeWorld;Soak"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Editor.TerrainLargeWorldSoak"
)

# Let the catch-all run cases without a direct focused entry. Partition feature
# umbrellas afterward so their focused owners still cover the entire union.
get_property(editor_direct_tests DIRECTORY PROPERTY TESTS)
terraengine_exclude_focused_native_cases(Editor.ExportUnitTests ${editor_direct_tests})
terraengine_exclude_focused_native_cases(Editor.VirtualGeometryFoundation
	Editor.VirtualGeometryProductionContracts Editor.VirtualGeometryHardening
	Editor.VirtualGeometryAssetPipeline Editor.VirtualGeometryAutomation Editor.VirtualGeometryExport
	Editor.VirtualGeometryDiagnostics Editor.DenseAnimatedVirtualGeometryFixture Editor.CurrentProjectCompatibility)
terraengine_exclude_focused_native_cases(Editor.VirtualGeometryProductionContracts
	Editor.VirtualGeometryAutomation Editor.VirtualGeometryExport)
terraengine_exclude_focused_native_cases(Editor.PhysicsWorkflows
	Editor.PhysicsAssetPipeline Editor.PhysicsPerformance Editor.PhysicsSoak)

terraengine_add_correctness_slice(Editor.ExportLifecycle TerraEngine-EditorTests Editor.ExportLifecycle 6)
# Malformed descriptors and late worker results must reject before collision
# publication and leave subsequent valid preparation usable.
terraengine_add_correctness_slice(Editor.TerrainPreparationRejection TerraEngine-EditorTests
	"Editor.TerrainDescriptor,Editor.TerrainPrecommit" 5)
# Independent layout sections retain the user's camera even when optional
# visibility data is malformed; these cases exercise the real shared dispatcher.
terraengine_add_correctness_slice(Editor.WorkspaceLayoutSections TerraEngine-EditorTests
	"Editor.WorkspaceSections" 4)

# Recovery slices retain independent process-tree watchdogs and exact case floors.
terraengine_add_correctness_slice(Editor.AssetDiscoveryRecovery TerraEngine-EditorTests Editor.AssetDiscoveryRecovery 10)
terraengine_add_correctness_slice(Editor.ExportArtifactValidation TerraEngine-EditorTests Editor.ExportArtifactValidation 12)
terraengine_add_correctness_slice(Editor.ExportRetention TerraEngine-EditorTests Editor.ExportRetention 10)

terraengine_add_correctness_slice(Editor.AssetImportAdmission TerraEngine-EditorTests Editor.AssetImportAdmission 14)

# Conditional sources support a staged handoff without linker placeholders.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Export/ContentArchiveSafetyTests.cpp")
	target_sources(TerraEngine-EditorTests PRIVATE Export/ContentArchiveSafetyTests.cpp)
	target_compile_definitions(TerraEngine-EditorTests PRIVATE TERRAENGINE_HAS_CONTENT_ARCHIVE_SAFETY_TESTS=1)
	terraengine_add_correctness_slice(Editor.ContentArchiveSafety TerraEngine-EditorTests Editor.ContentArchiveSafety 29)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Terrain/TerrainIndependentCopyTests.cpp")
	target_sources(TerraEngine-EditorTests PRIVATE Terrain/TerrainIndependentCopyTests.cpp)
	target_sources(TerraEngine-EditorTests PRIVATE ${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainIndependentCopyService.cpp)
	# Only the registrar entry point needs this switch. Keep the remaining
	# objects reusable when a new test file lands during staged integration.
	set_property(SOURCE EditorTests.cpp APPEND PROPERTY COMPILE_DEFINITIONS TERRAENGINE_HAS_TERRAIN_INDEPENDENT_COPY_TESTS=1)
	terraengine_add_correctness_slice(Editor.Terrain.IndependentCopy TerraEngine-EditorTests Editor.TerrainIndependentCopy 24)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Terrain/TerrainIndependentCopyFailureTests.cpp")
	target_sources(TerraEngine-EditorTests PRIVATE Terrain/TerrainIndependentCopyFailureTests.cpp)
	set_property(SOURCE EditorTests.cpp APPEND PROPERTY COMPILE_DEFINITIONS TERRAENGINE_HAS_TERRAIN_INDEPENDENT_COPY_FAILURE_TESTS=1)
endif()
terraengine_add_correctness_slice(Editor.McpAuthority TerraEngine-EditorTests Editor.MCP.Transport.HttpAuthority 4)
# Include native device-recreation guards as well as automation contracts.
terraengine_add_correctness_slice(Editor.RendererEfficiency TerraEngine-EditorTests Renderer.Efficiency 94)

# This opt-in lane creates one hidden native desktop window and therefore stays
# separate from the deterministic headless editor executable. It exercises the
# actual bundled platform backend without starting an editor or Vulkan device.
option(TERRAENGINE_BUILD_NATIVE_GLFW_RECOVERY_TEST "Build the isolated hidden-window GLFW recovery regression" OFF)
if(TERRAENGINE_BUILD_NATIVE_GLFW_RECOVERY_TEST)
	add_executable(TerraEngine-RendererEfficiencyGlfwRecoveryTests
		Renderer/RendererEfficiencyGlfwRecoveryTests.cpp)
	target_compile_features(TerraEngine-RendererEfficiencyGlfwRecoveryTests PRIVATE cxx_std_20)
	set_target_properties(TerraEngine-RendererEfficiencyGlfwRecoveryTests PROPERTIES
		BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}" INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}")
	target_include_directories(TerraEngine-RendererEfficiencyGlfwRecoveryTests PRIVATE ${CMAKE_SOURCE_DIR})
	target_link_libraries(TerraEngine-RendererEfficiencyGlfwRecoveryTests PRIVATE cimgui glfw)
	if(WIN32)
		target_compile_definitions(TerraEngine-RendererEfficiencyGlfwRecoveryTests PRIVATE NOMINMAX GLFW_DLL)
		target_link_libraries(TerraEngine-RendererEfficiencyGlfwRecoveryTests PRIVATE user32)
		add_custom_command(TARGET TerraEngine-RendererEfficiencyGlfwRecoveryTests POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				$<TARGET_RUNTIME_DLLS:TerraEngine-RendererEfficiencyGlfwRecoveryTests>
				$<TARGET_FILE_DIR:TerraEngine-RendererEfficiencyGlfwRecoveryTests>
			COMMAND_EXPAND_LISTS)
	endif()
	add_test(NAME Editor.RendererEfficiency.NativeGlfwRecovery
		COMMAND $<TARGET_FILE:TerraEngine-RendererEfficiencyGlfwRecoveryTests>)
	set_tests_properties(Editor.RendererEfficiency.NativeGlfwRecovery PROPERTIES
		LABELS "Editor;Renderer;Recovery;Native;OptIn" RUN_SERIAL TRUE TIMEOUT 30)
	# The installed diagnostic consumes only the same bundled runtime libraries.
	install(TARGETS TerraEngine-RendererEfficiencyGlfwRecoveryTests
		RUNTIME DESTINATION ${CMAKE_BINARY_DIR}/Build/Tests/Editor/NativeGlfwRecovery)
	install(FILES $<TARGET_FILE:cimgui> $<TARGET_FILE:glfw>
		DESTINATION ${CMAKE_BINARY_DIR}/Build/Tests/Editor/NativeGlfwRecovery)
endif()

# Preserve the frozen four-case diagnostics floor in installed native slices.
terraengine_add_correctness_slice(Editor.RuntimeMemorySafety.Diagnostics TerraEngine-EditorTests Editor.RuntimeMemorySafety.Diagnostics 4)
terraengine_add_correctness_slice(Editor.AudioControlPersistence TerraEngine-EditorTests Editor.AudioControlPersistence 4)

# Decode the actual MCP image item and retain the existing rejection cases.
terraengine_add_correctness_slice(Editor.RenderCaptureContracts TerraEngine-EditorTests Editor.MCP.CameraImages 14)
terraengine_add_correctness_slice(Editor.PostProcessView TerraEngine-EditorTests PostProcess.View 19)

# Review regressions invoke real MainEditor, window drawing and authoring code.
# Reuse the maintained application source/link closure, replacing only its
# entrypoint. No headless RTTI, SceneView or prefab behavior substitutes enter
# this executable; initialization of a desktop/GPU remains explicit per test.
get_target_property(review_editor_sources TerraEngine-Editor SOURCES)
set(review_production_sources)
foreach(review_source IN LISTS review_editor_sources)
	get_filename_component(review_absolute "${review_source}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
	if(NOT review_absolute MATCHES "/Core/EditorMain\\.cpp$")
		list(APPEND review_production_sources "${review_absolute}")
	endif()
endforeach()
list(APPEND review_production_sources
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryAssemblyBuilder.cpp)
list(REMOVE_DUPLICATES review_production_sources)
add_executable(TerraEngine-EditorReviewTests
	ReviewRemediationTests.cpp
	AssetPipeline/RawMeshStagingTests.cpp
	AssetPipeline/ShaderCompilerArgumentTests.cpp
	AssetPipeline/CompilerPipeOwnershipTests.cpp
	AssetPipeline/AssetOrganizationAtomicityTests.cpp
	VirtualGeometry/AssemblyIdentityCollisionTests.cpp
	VirtualGeometry/DeformationPageBoundaryTests.cpp
	Animation/AnimationJobRetryLifecycleTests.cpp
	Animation/AuthoringControlContinuityTests.cpp
	Automation/ProjectPathBoundaryTests.cpp
	Automation/CapabilityFailureRecoveryTests.cpp
	Automation/RendererSessionAdmissionTests.cpp
	Project/ScriptWorkspaceConcurrencyTests.cpp
	Project/LayoutPreferenceMigrationTests.cpp
	Scene/AuthoringReplacementSafetyTests.cpp
	Scene/SceneViewGenerationTests.cpp
	Terrain/TerrainPersistenceRoundTripTests.cpp
	Terrain/ProceduralPreviewCancellationTests.cpp
	Hierarchy/HierarchyEditInputTests.cpp
	Export/BuildProfileCollectionIdentityTests.cpp
	Export/ExportCancellationPublicationTests.cpp
	Export/ExportPublicationRollbackTests.cpp
	UI/UIBuilderReferencePersistenceTests.cpp
	Profiling/ProfilerOperationFailureStatusTests.cpp
	${review_production_sources})
target_compile_features(TerraEngine-EditorReviewTests PRIVATE cxx_std_20)
get_target_property(review_editor_includes TerraEngine-Editor INCLUDE_DIRECTORIES)
get_target_property(review_editor_definitions TerraEngine-Editor COMPILE_DEFINITIONS)
get_target_property(review_editor_libraries TerraEngine-Editor LINK_LIBRARIES)
get_target_property(review_editor_dependencies TerraEngine-Editor MANUALLY_ADDED_DEPENDENCIES)
target_include_directories(TerraEngine-EditorReviewTests PRIVATE
	${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/Engine ${review_editor_includes})
target_compile_definitions(TerraEngine-EditorReviewTests PRIVATE
	${review_editor_definitions} TERRAENGINE_EDITOR_TESTS=1
	TERRAENGINE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# These two established authoring units omit their window constructors/UI when
# the older headless-test macro is set. Compile their real window definitions
# only for this runner; keep the original EditorTests compilation unchanged.
set_property(SOURCE
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RetargetEditorWindow.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Windows/RagdollEditorWindow.cpp
	APPEND PROPERTY COMPILE_OPTIONS
	"$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,TerraEngine-EditorReviewTests>:-UTERRAENGINE_EDITOR_TESTS>")
target_link_libraries(TerraEngine-EditorReviewTests PRIVATE
	${review_editor_libraries} Threads::Threads)
add_dependencies(TerraEngine-EditorReviewTests ${review_editor_dependencies})
set_target_properties(TerraEngine-EditorReviewTests PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
	BUILD_RPATH "${TERRAENGINE_LOCAL_RPATH}"
	INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}")
if(MSVC)
	target_compile_options(TerraEngine-EditorReviewTests PRIVATE /FS /bigobj)
endif()
if(WIN32)
	# The real compiler process seam needs an actual native child to test handle
	# ownership; keep it beside the runner in both maintained layouts.
	add_executable(TerraEngineCompilerProcessFixture
		${CMAKE_SOURCE_DIR}/Tests/Editor/AssetPipeline/Fixtures/CompilerProcessChild.cpp)
	target_compile_features(TerraEngineCompilerProcessFixture PRIVATE cxx_std_20)
	set_target_properties(TerraEngineCompilerProcessFixture PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
	add_dependencies(TerraEngine-EditorReviewTests TerraEngineCompilerProcessFixture)
	target_compile_definitions(TerraEngine-EditorReviewTests PRIVATE
		TERRAENGINE_COMPILER_PROCESS_FIXTURE_PATH="$<TARGET_FILE_NAME:TerraEngineCompilerProcessFixture>")
	add_custom_command(TARGET TerraEngine-EditorReviewTests POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			$<FILTER:$<TARGET_RUNTIME_DLLS:TerraEngine-EditorReviewTests>,EXCLUDE,.*[\\\\/]TerraEngine\\.dll$>
			$<TARGET_FILE_DIR:TerraEngine-EditorReviewTests>
		COMMAND_EXPAND_LISTS)
	install(TARGETS TerraEngineCompilerProcessFixture
		RUNTIME DESTINATION ${CMAKE_BINARY_DIR}/Build/Editor COMPONENT ReviewRemediation)
	install(FILES $<TARGET_RUNTIME_DLLS:TerraEngine-EditorReviewTests>
		DESTINATION ${CMAKE_BINARY_DIR}/Build/Editor COMPONENT ReviewRemediation)
endif()
# This runner executes real workspace services, which discover the application's
# complete managed SDK beside their executable. Share the maintained editor
# closure instead of giving Tests/Editor a second SDK or a build-tree fallback.
install(TARGETS TerraEngine-EditorReviewTests
	RUNTIME DESTINATION ${CMAKE_BINARY_DIR}/Build/Editor COMPONENT ReviewRemediation)
# Five rollback cases require Windows file locking or redirect behavior. Keep
# the nonzero floor equal to the cases actually registered on each platform.
if(WIN32)
	set(editor_review_minimum_cases 95)
else()
	set(editor_review_minimum_cases 90)
endif()
terraengine_add_correctness_slice(Editor.ReviewRemediation TerraEngine-EditorReviewTests Editor. ${editor_review_minimum_cases})

# Loose-mesh inspector tests use AssetDatabase's ordinary sibling-executable
# discovery. Preserve that real compiler dependency in the installed test
# package instead of depending on a build-root executable or a PATH fallback.
add_dependencies(TerraEngine-EditorTests TerraEngineMeshCompiler)
install(TARGETS TerraEngineMeshCompiler
	RUNTIME DESTINATION ${CMAKE_BINARY_DIR}/Build/Tests/Editor COMPONENT ReviewRemediation)
if(WIN32)
	install(FILES $<TARGET_RUNTIME_DLLS:TerraEngineMeshCompiler>
		DESTINATION ${CMAKE_BINARY_DIR}/Build/Tests/Editor COMPONENT ReviewRemediation)
endif()

# Compile the same checked layout decoder used by EditorSystem with assertions
# enabled. This single translation unit never mixes Release JSON definitions
# with an assertions-enabled editor object or links an Engine/editor DLL.
add_executable(TerraEngine-WorkspaceLayoutDecodeAssertions
	Project/WorkspaceLayoutDecodeAssertions.cpp)
target_compile_features(TerraEngine-WorkspaceLayoutDecodeAssertions PRIVATE cxx_std_20)
target_include_directories(TerraEngine-WorkspaceLayoutDecodeAssertions PRIVATE
	${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/External/json/single_include)
if(MSVC)
	target_compile_options(TerraEngine-WorkspaceLayoutDecodeAssertions PRIVATE /UNDEBUG)
	target_compile_definitions(TerraEngine-WorkspaceLayoutDecodeAssertions PRIVATE _ITERATOR_DEBUG_LEVEL=0)
else()
	target_compile_options(TerraEngine-WorkspaceLayoutDecodeAssertions PRIVATE -UNDEBUG)
endif()
add_test(NAME Editor.WorkspaceLayoutDecodeAssertions
	COMMAND $<TARGET_FILE:TerraEngine-WorkspaceLayoutDecodeAssertions>
		--evidence-root ${CMAKE_BINARY_DIR}/Testing/WorkspaceLayoutDecodeAssertions)
set_tests_properties(Editor.WorkspaceLayoutDecodeAssertions PROPERTIES
	LABELS "Editor;Correctness;Portability" TIMEOUT 20)
install(TARGETS TerraEngine-WorkspaceLayoutDecodeAssertions
	RUNTIME DESTINATION ${CMAKE_BINARY_DIR}/Build/Tests/Editor COMPONENT ReviewRemediation)
