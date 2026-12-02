# Engine unit tests stay headless and deterministic so contributors can run
# them before the editor or renderer is available.
# Compile the independent decoder once. Keeping basisu private to this support
# library prevents decoder include paths from changing every test translation
# unit, while both executables still link the same committed implementation.
add_library(TerraEngineCaptureDecodeAssertions STATIC
	${CMAKE_SOURCE_DIR}/Tests/Support/DecodedCaptureAssertions.cpp)
target_compile_features(TerraEngineCaptureDecodeAssertions PRIVATE cxx_std_20)
target_include_directories(TerraEngineCaptureDecodeAssertions PRIVATE
	${CMAKE_SOURCE_DIR}/External/basisu)
target_link_libraries(TerraEngineCaptureDecodeAssertions PRIVATE basisu)

# Exercise the actual dynamic-loader ABI with a real sibling library. The same
# filename/layout is used by build-tree and installed native test processes.
add_library(TerraEngineDotNetHostFixture SHARED
	${CMAKE_SOURCE_DIR}/Tests/Fixtures/DotNetHost/ExportVTableFixture.cpp)
target_compile_features(TerraEngineDotNetHostFixture PRIVATE cxx_std_20)
target_include_directories(TerraEngineDotNetHostFixture PRIVATE ${CMAKE_SOURCE_DIR}/Engine)
set_target_properties(TerraEngineDotNetHostFixture PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
	LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
install(TARGETS TerraEngineDotNetHostFixture
	RUNTIME DESTINATION ${CMAKE_BINARY_DIR}/Build/Tests/Engine
	LIBRARY DESTINATION ${CMAKE_BINARY_DIR}/Build/Tests/Engine)

# This child has no engine dependency: the watchdog can terminate a deliberately
# blocked test without loading providers, managed assemblies or GPU resources.
add_executable(TerraEngineCorrectnessProcessFixture
	Runtime/CorrectnessProcessFixture.cpp
)
target_compile_features(TerraEngineCorrectnessProcessFixture PRIVATE cxx_std_20)
target_link_libraries(TerraEngineCorrectnessProcessFixture PRIVATE Threads::Threads)
set_target_properties(TerraEngineCorrectnessProcessFixture PROPERTIES
	OUTPUT_NAME "CorrectnessProcessFixture"
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

file(GLOB_RECURSE TERRAENGINE_ENGINE_ANIMATION_TEST_SOURCES CONFIGURE_DEPENDS
	"${CMAKE_CURRENT_SOURCE_DIR}/Animation/*.cpp"
)

add_executable(TerraEngine-EngineTests
	EngineTests.cpp
	Water/WaterPublicationTests.cpp
	Water/WaterRasterContractTests.cpp
	Water/WaterPreconditionTests.cpp
	Water/WaterPoolTests.cpp
	Water/WaterDisturbanceMeshTopologyTests.cpp
	Water/WaterPreviewTests.cpp
	Water/WaterTemporalTests.cpp
	Water/WaterOutdoorTests.cpp
	Water/WaterOceanVisibleRefinementTests.cpp
	Water/WaterWaveTests.cpp
	Water/WaterBreakerTests.cpp
	Water/WaterFoamTests.cpp
	Water/WaterSourceTests.cpp
	Water/WaterContactImpulseTests.cpp
	Water/WaterOutdoorContactTests.cpp
	Water/WaterInteractionFoamTests.cpp
	Water/WaterInteractionRetirementTests.cpp
	Water/WaterBodyManagedContracts.cpp
	Water/WaterThreadedLifecycleTests.cpp
	# Lighting transfer regressions use the production pure planner, without a GPU.
	Renderer/LightingUploadPlanTests.cpp
	Renderer/LightingUploadOwnershipTests.cpp
	# Scratch episode ownership is checked independently of graphics availability.
	Renderer/RenderFrameScratchTests.cpp
	Renderer/VulkanEmptyFramePolicyTests.cpp
	# Correctness cases exercise production entry points; watchdogs bound hangs.
	Runtime/FrameFailureLifecycleTests.cpp
	Runtime/ArtifactValidationTests.cpp
	# Typed child settlement and isolated import capacity use real pool tasks.
	ThreadPool/ScopedTaskSettlementTests.cpp
	ThreadPool/OwnedImportExecutorTests.cpp
	ThreadPool/DependencyAdmissionFailureTests.cpp
	Audio/AudioWorldCellCaptureTests.cpp
	Runtime/OwnedProcessTests.cpp
	Resource/ResourceAsyncDependencyTests.cpp
	Scene/TransactionalMutationFailureSafetyTests.cpp
	Scene/GenericMutationFailureSafetyTests.cpp
	Scene/SceneMutationQueueFailureSafetyTests.cpp
	Resource/ResourcePublicationLifecycleTests.cpp
	# Fresh legal cooked fixtures exercise safe ranges and tight RGBA image rows.
	Resource/TextureLoadingTests.cpp
	Scene/SceneSaveFailureSafetyTests.cpp
	Scene/SceneAsyncLoadLifecycleTests.cpp
	# Locomotion contracts are registered explicitly so empty filters cannot pass.
	Locomotion/LocomotionSchedulerTests.cpp
	Locomotion/LocomotionConfigurationTests.cpp
	Locomotion/LocomotionCommandStoreTests.cpp
	Locomotion/LocomotionLeaseTests.cpp
	Locomotion/LocomotionLifecycleTests.cpp
	Locomotion/LocomotionCoreTests.cpp
	Locomotion/LocomotionAuthorityTests.cpp
	Locomotion/LocomotionPhysicsTests.cpp
	Locomotion/LocomotionNavigationProfileTests.cpp
	Locomotion/LocomotionNavigationBoundaryTests.cpp
	Locomotion/LocomotionNavigationIngressTests.cpp
	Locomotion/LocomotionNavigationInteropTests.cpp
	Locomotion/LocomotionAnimationBindingTests.cpp
	Locomotion/LocomotionRootIntervalTests.cpp
	Locomotion/LocomotionRagdollAuthorityTests.cpp
	Locomotion/LocomotionRagdollRecoveryTests.cpp
	Locomotion/LocomotionObservedAnimationTests.cpp
	Locomotion/LocomotionRootBindingTests.cpp
	Locomotion/LocomotionRootLifecycleTests.cpp
	Locomotion/LocomotionStressTests.cpp
	Locomotion/LocomotionTraceTests.cpp
	Locomotion/LocomotionReplayTests.cpp
	Audio/AudioProviderContractTests.cpp
	Audio/AudioFileFormatTests.cpp
	Audio/AudioResourceTests.cpp
	Audio/AudioControlQueueTests.cpp
	Audio/AudioControlContinuityTests.cpp
	Audio/AudioPlaybackBindingTests.cpp
	Audio/AudioSourceSettingsTests.cpp
	Scene/AudioSourceSettingsTransactionTests.cpp
	Audio/AudioControlIntegrationTests.cpp
	Audio/AudioPlaybackTests.cpp
	Audio/AudioSpatialTests.cpp
	Audio/AudioListenerTests.cpp
	Audio/AudioVoiceLimitTests.cpp
	Audio/AudioFailureRecoveryTests.cpp
	Audio/AudioResourceStabilityTests.cpp
	Audio/AudioSchedulerTests.cpp
	Audio/AudioOfflineRenderTests.cpp
	Audio/AudioUnboundedWorldTests.cpp
	Audio/FakeAudioBackend.cpp
	Scripting/AudioManagedAbiTests.cpp
	${TERRAENGINE_ENGINE_ANIMATION_TEST_SOURCES}
	# Codec round-trip tests use the production cooker encoders directly while
	# the runtime decoder remains linked from the TerraEngine library.
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryCodecs.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryMeshoptCodec.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryProductionBlocks.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryAssemblyBuilder.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryFoliageCurveBuilder.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryVoxelBuilder.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometrySplineCurveBuilder.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/VirtualGeometryDisplacementBuilder.cpp
	${CMAKE_SOURCE_DIR}/Tests/Tools/VirtualGeometry/VirtualGeometryComparativeEvidence.cpp
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/AnimationClipCompiler.cpp
	# Motion database cook tests link the production deterministic compiler
	# directly, matching the existing clip compiler test boundary above.
	${CMAKE_SOURCE_DIR}/Editor/AssetCompilers/MotionDatabaseCompiler.cpp
	${TERRAENGINE_TERRAIN_ENGINE_TEST_SOURCES}
	# Procedural operators are editor-owned implementations, but these focused
	# engine tests exercise their deterministic, provider-neutral API directly.
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainProceduralOperators.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainHydraulicErosion.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainThermalErosion.cpp
	${CMAKE_SOURCE_DIR}/Editor/TerraEngine-Editor/Terrain/TerrainBrushEngine.cpp
	Runtime/ArchiveSerializationTests.cpp
	Runtime/AnimationParityValidatorTests.cpp
	Runtime/BinaryIOTests.cpp
	Runtime/BootSummaryValidationTests.cpp
	Runtime/CodecProviderTests.cpp
	Runtime/ContentMountPathNormalizerTests.cpp
	Runtime/ContentMountPublicApiTests.cpp
	Runtime/ExportRuntimeBaselineLaunchTests.cpp
	Runtime/ExportRuntimeSmokeTests.cpp
	Runtime/AudioExportRuntimeTests.cpp
	Runtime/ExportScriptingRuntimeTests.cpp
	Runtime/ExportStartupFlowTests.cpp
	Runtime/LinuxStartupSmokeTests.cpp
	Runtime/MaterialRuntimeContractTests.cpp
	Runtime/ArchitectureMigrationSummaryTests.cpp
	Runtime/RenderProfileBootSummaryTests.cpp
	Runtime/SceneRuntimeParityTests.cpp
	Runtime/ThreadPoolSingletonTests.cpp
	Runtime/WorkerPoolTests.cpp
	Runtime/WorkerPoolTelemetryTests.cpp
	Runtime/ExportRuntimePresentationTests.cpp
	Runtime/RendererStabilitySmokeToolTests.cpp
	Utilities/BoundedRingBufferTests.cpp
	Memory/MemoryFoundationTests.cpp
	# Runtime memory regressions exercise the retained arena's real fast path.
	Memory/FrameArenaSafetyTests.cpp
	${CMAKE_SOURCE_DIR}/Editor/Export/archive/PackagingRequest.cpp
	${CMAKE_SOURCE_DIR}/Editor/Export/archive/PackPlanner.cpp
	${CMAKE_SOURCE_DIR}/Editor/Export/archive/PackWriter.cpp
	Core/ActiveMembershipTests.cpp
	Core/RuntimeActiveMembershipTests.cpp
	Core/ObjectIdentityTests.cpp
	Core/ComponentAccessGrantTests.cpp
	Core/ComponentAccessTests.cpp
	Core/EcsQueryTaskGraphTests.cpp
	Core/FrameWorkloadExecutionTests.cpp
	Core/FullParallelFrameTestFixtures.cpp
	Core/FullParallelFrameExecutionTests.cpp
	Core/FullParallelFrameStressTests.cpp
	Core/WorkerConversionBaselineTests.cpp
	Core/WorkerConversionScenarioTests.cpp
	Core/WorkerCoverageReportTests.cpp
	Core/WorkerHardBoundaryTests.cpp
	Core/ObjectFacadeRemovalValidationTests.cpp
	Core/ObjectManagerTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Core/JobGraphTests.cpp
	Core/SystemSchedulerTests.cpp
	Core/WorldSpatialSchedulerTests.cpp
	Core/FramePublicationSchedulerContractTests.cpp
	Core/TransformTaskGraphTests.cpp
	Performance/PerformanceTestFixtures.cpp
	Performance/PerformanceBaselineTests.cpp
	Input/InputSystemTests.cpp
	Input/WindowInputWorkerBoundaryTests.cpp
	Platform/PlatformUtilsTests.cpp
	Platform/FatalErrorDialogTests.cpp
	Physics/PhysicsDependencyContractTests.cpp
	Navigation/NavigationDependencyContractTests.cpp
	Navigation/NavigationTypesTests.cpp
	Navigation/NavigationGeometrySnapshotTests.cpp
	Navigation/NavigationComponentTests.cpp
	Navigation/NavigationAgentFoundationTests.cpp
	Navigation/NavigationAgentStateTests.cpp
	Navigation/NavigationAgentLifecycleTests.cpp
	Navigation/NavigationAgentSchedulerTests.cpp
	Navigation/NavigationAgentStressTests.cpp
	Navigation/NavigationAgentPreparationTests.cpp
	Navigation/NavigationAgentBoundaryTests.cpp
	Navigation/NavigationAgentAdmissionTests.cpp
	Scripting/NavigationAgentAbiTests.cpp
	Scripting/LocomotionAbiTests.cpp
	Scripting/NavigationAgentGameplayTests.cpp
	Scripting/NavigationAgentControllerTests.cpp
	Scripting/NavigationOutcomeParityTests.cpp
	Scripting/NavigationDirectQueryAbiTests.cpp
	Navigation/NavigationDirectQueryTests.cpp
	Navigation/NavigationDynamicContractTests.cpp
	Navigation/NavigationPublicationContractTests.cpp
	Navigation/NavigationSchedulerContractTests.cpp
	Navigation/NavigationQueryTests.cpp
	Navigation/NavigationConnectionTests.cpp
	Navigation/MeshGroundNavigationTests.cpp
	Navigation/TerrainGroundNavigationTests.cpp
	Navigation/NavigationClearanceKernelTests.cpp
	Navigation/NavigationStreamingTests.cpp
	Navigation/NavigationLargeWorldTests.cpp
	Scripting/NavigationManagedTests.cpp
	Scripting/NavigationAbiTests.cpp
	Navigation/NavigationLifecycleTests.cpp
	Navigation/RecastDetourGroundBackendTests.cpp
	Navigation/DynamicNavigationGeometryTests.cpp
	Navigation/NavigationMutationPublicationTests.cpp
	Navigation/NavigationRouteValidityTests.cpp
	Navigation/NavigationConcurrencyTests.cpp
	Navigation/NavigationObjectIntegrationTests.cpp
	# Prepared-route rebasing exercises protected dynamic publication boundaries.
	Navigation/NavigationPreparedTransitionTests.cpp
	Navigation/NavigationAsyncBuildCoordinatorTests.cpp
	Scripting/NavigationObjectManagedTests.cpp
	Navigation/SavedNavigationTests.cpp
	Navigation/NavigationSavedCoverageImportTests.cpp
	Physics/PhysicsHandleTests.cpp
	Physics/PhysicsSettingsTests.cpp
	Physics/PhysicsBackendBoundaryTests.cpp
	Physics/PhysicsJobAdapterTests.cpp
	Physics/PhysicsCommandQueueTests.cpp
	Physics/PhysicsGameplayCommandTests.cpp
	Physics/PhysicsQueryTests.cpp
	Physics/PhysicsEventTests.cpp
	Physics/PhysicsAuthoringIncrementalTests.cpp
	Physics/PhysicsPreparationPlanTests.cpp
	Physics/PhysicsBackendExtractionTests.cpp
	Physics/IncrementalBodyStateStoreTests.cpp
	Physics/PhysicsPublicationPacketTests.cpp
	Physics/PhysicsStalePublicationTests.cpp
	Physics/PhysicsProviderQueryEventTests.cpp
	Physics/PhysicsTransactionTests.cpp
	Physics/PhysicsComponentTests.cpp
	Physics/PhysicsConstraintComponentTests.cpp
	Physics/PhysicsCharacterComponentTests.cpp
	Physics/PhysicsConstraintSimulationTests.cpp
	Physics/PhysicsCharacterSimulationTests.cpp
	Physics/PhysicsConstraintWorldTests.cpp
	Physics/PhysicsCharacterContractTests.cpp
	Physics/PhysicsSerializationTests.cpp
	Physics/PhysicsMaterialAssetTests.cpp
	Physics/ColliderRecipeTests.cpp
	Physics/CookedColliderAssetTests.cpp
	Physics/PhysicsCookedShapeSimulationTests.cpp
	Physics/PhysicsFixedStepTests.cpp
	Physics/PhysicsRigidBodyTransactionTests.cpp
	Physics/PhysicsRigidBodySimulationTests.cpp
	Physics/PhysicsSchedulerTests.cpp
	Physics/PhysicsPerformanceTests.cpp
	Physics/PhysicsFrameTests.cpp
	Physics/PhysicsFrameMigrationTests.cpp
	Physics/UnboundedPhysicsPerformanceTests.cpp
	Physics/PhysicsManagedAbiTests.cpp
	Physics/PhysicsManagedIntegrationTests.cpp
	Physics/PhysicsDeterminismStressTests.cpp
	Physics/PhysicsLifecycleStressTests.cpp
	Runtime/PhysicsExportRuntimeTests.cpp
	Profiling/ProfilerCaptureTests.cpp
	Profiling/ProfilerJournalV1Tests.cpp
	Profiling/ProfilerLifecycleTests.cpp
	Profiling/ProfilerOptimizationEvidenceTests.cpp
	Profiling/ProfilerFramePublicationEvidenceTests.cpp
	Profiling/FramePublicationToolContractTests.cpp
	Profiling/ProfilerCaptureLevelTests.cpp
	Profiling/ProfilerCapturePerformanceTests.cpp
	Profiling/ProfilerPerformanceSummaryTests.cpp
	Profiling/PerformanceTelemetryTests.cpp
	Resource/ResourceResidencyBudgetTests.cpp
	Resource/ResourceResidencyDiagnosticsTests.cpp
	Resource/ResourceResidencyPolicyTests.cpp
	Resource/ResourceResidencyUsageTests.cpp
	Resource/ResourceManagerMeshTests.cpp
		Resource/ResourceStreamingDiagnosticsTests.cpp
		Resource/ResourceStreamingPolicyTests.cpp
		Resource/ResourceStreamingPreloadTests.cpp
		Resource/ResourceStreamingTests.cpp
		Resource/ResourceStreamingResidencyIntegrationTests.cpp
	Resource/VirtualGeometryPageResidencyTests.cpp
	Resource/VirtualGeometryPageStreamingHardeningTests.cpp
	Resource/VirtualGeometryFeedbackStreamingTests.cpp
	Resource/VirtualGeometryPhysicalPageTests.cpp
	Resource/VirtualGeometryStreamingEndToEndTests.cpp
	Resource/VirtualGeometryPagePublicationTests.cpp
	Resource/VirtualGeometryResidencyLifecycleTests.cpp
	Resource/VirtualGeometryStreamingSoakTests.cpp
	Resource/VirtualGeometryPublicationContractTests.cpp
	Resource/VirtualGeometryCodecTests.cpp
	Resource/VirtualGeometryProductionFormatTests.cpp
	Resource/VirtualGeometryResourceTests.cpp
	Resource/VirtualGeometryResidencyTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedRenderViewTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedVirtualGeometryAbiTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedVirtualGeometryRuntimeTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedVirtualGeometrySchedulerTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/DeformableVirtualGeometryTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererThreadingTestFixtures.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderBackendStageTimingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderBackendStallDiagnosticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderBudgetDiagnosticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderCaptureDiagnosticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderCaptureEncodingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderCaptureQueueTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/SyntheticCaptureLifecycleTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderDeferredRetirementTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderRuntimeLayoutTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderDiagnosticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererDeviceLossLatchTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererRecoveryDiagnosticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderFrameBreakdownTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderFrameSnapshotTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderFramePublicationContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderDynamicPageTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderViewPublicationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderPublicationFailureTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderPublicationSourceGuardTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderGraphThreadingContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderPassValidationStressTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderPerformanceGateTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/UnboundedWorldPerformanceTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderReferenceFrameTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderPreparationCacheTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderInstanceAbiTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererEfficiencyContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessFoundationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessColorTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessAATests.cpp
	# History remains internal to the renderer. Link its implementation into its CPU tests.
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanIndexedGeometryTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessHistoryTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessTemporalTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessLightingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessAuthoringTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessCameraTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessCameraAuthoringTransactionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PostProcessingStressTests.cpp
	${PROJECT_SOURCE_DIR}/Engine/Renderer/RHI/Vulkan/VulkanPostProcessHistory.cpp
	# Final evidence tests use production timing/session policies, without a GPU.
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererEfficiencyEvidenceTests.cpp
	# CPU contracts distinguish numerical expectations from actual GPU proof.
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/LightingDepthReductionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/LightingDepthTimingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/LightingDepthFixtureControlTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/LightingDepthEvidenceTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/LightingDepthSchedulerTests.cpp
	# Shadow checks distinguish semantic identity from GPU publication and capture.
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowInvalidationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowCachePublicationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowPreparationBoundaryTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowBatchPlanTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowGroupedSubmissionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowBatchFixtureControlTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/StaticShadowPolicyTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/StaticShadowPublicationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowValidationReadbackTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShaderPipelinePublicationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ShadowPagePreparationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanUploadAcceptanceTests.cpp
	# Bootstrap fallback texture writes must precede renderer readiness.
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanTextureDescriptorAdmissionTests.cpp
	# Cold and recreated HiZ descriptors must stay valid without inventing history.
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanHiZDescriptorPlanTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanTextureDescriptorRetirementTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererEfficiencyFixtureControlTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererEfficiencyFixtureCameraTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderResourceReadinessTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderStreamingNeedTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderShadowParallelParityTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderSmallSceneOverheadTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderSnapshotContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/UnboundedMultiViewTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryBatchingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryAggregateContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryAggregateTransitionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryBenchmarkTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryCapabilityContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryCapabilityTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryCapabilityTruthTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryCompactionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryCullingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryDiagnosticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryEvidenceSchemaTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryComparativeEvidenceTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryClaimClassificationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryHardeningTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryHiZTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryGpuTimingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryInstanceTraversalTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryMultiViewTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryPageStreamingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryPerformanceGateTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryQualityTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryRenderTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryShaderLayoutTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryShadowTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometrySchedulerContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryRoutePolicyTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryDirectRouteTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryClassPolicyTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/ProceduralGeometryPublicationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryProductionClassTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryStressTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryVisibilityLayoutTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryVisibilityResolveTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryVisibilitySemanticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanVirtualGeometryCompactionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanVirtualGeometryIndirectTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanVirtualGeometryProductionDecodeTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryMultiPassTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryMaterialIntegrationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryBackendContractTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryShaderProvenanceTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryTraversalOracleTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryTraversalOverflowTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryTwoPassOcclusionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryViewOwnershipTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderRouteParityTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryViewEvidenceTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererViewLifecycleTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/PersistentRenderTopologyTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/SharedRenderSubmissionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanGroupedSubmissionTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RendererScalePerformanceTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryProductionSoakTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryHardwareVisibilityTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryComputeRasterTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryHybridRasterTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryShadingBinTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VirtualGeometryBackendParityTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedVirtualGeometryMorphParityTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedVirtualGeometryBoundsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedVirtualGeometryLodTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/AnimatedVirtualGeometryPerformanceTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderWorkerTaskGroupTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/LiveGpuSubmissionBoundaryTests.cpp
	# Virtual geometry renderer tests will be registered here as each
	# implementation story adds real test files.
	Renderer/RenderTypesTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderUiPreparationTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderUploadBudgetTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/RenderViewSubmitReuseTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanFrameDiagnosticsTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanVirtualGeometryTimingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanImageReadbackTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanReadbackLifetimeTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanPresentationLifecycleTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanUiSubmissionFailureTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/EditorFrameCompletionTrackerTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanRecordingSchedulingTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanNestedTaskSettlementTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Renderer/VulkanThreadLocalContextTests.cpp
	# Animation ABI and managed parity tests live with the scripting boundary
	# instead of the recursively discovered native Animation tests, so list them
	# explicitly.
	Scripting/AnimationAbiTests.cpp
	Scripting/AnimationManagedLifecycleTests.cpp
	Scripting/AnimationManagedParityTests.cpp
	Scripting/ScriptingComponentAccessTests.cpp
	Scripting/GraphicsSettingsContractTests.cpp
	Scripting/ScriptingDiagnosticsTests.cpp
	Scripting/ScriptingDispatchTests.cpp
	Scripting/ScriptingMutationTests.cpp
	Scripting/UnboundedWorldManagedTests.cpp
	Scripting/ScriptingRuntimeTestFixtures.cpp
	Scripting/ScriptingWorkloadTests.cpp
	Scripting/ScriptingWorkerBoundaryTests.cpp
	Scene/PrefabCompositionTests.cpp
	Scene/DerivedSceneCacheTests.cpp
	Scene/BulkScenePublicationTests.cpp
	Scene/HierarchySnapshotTests.cpp
	Scene/RuntimeHierarchyLayoutTests.cpp
	Scene/RuntimeLayoutCompatibilityTests.cpp
	Scene/SceneSerializationTests.cpp
	Scene/SceneGraphRuntimeTests.cpp
	Scene/UnboundedSceneTestFixtures.cpp
	Scene/WorldCoordinateTests.cpp
	Scene/WorldHierarchyTests.cpp
	Scene/WorldRegionDirectoryTests.cpp
	Scene/WorldRegionSpatialQueryTests.cpp
	Scene/WorldSpatialTransactionTests.cpp
	Scene/WorldSpatialTransitionTests.cpp
	Scene/WorldStreamingSystemTests.cpp
	Scene/WorldStreamingNavigationIntegrationTests.cpp
	Scene/UnboundedWorldMemoryTests.cpp
	Scene/UnboundedSceneSerializationTests.cpp
	Scene/UnboundedPrefabAndCacheTests.cpp
	Scene/SceneChangePacketTests.cpp
	Scene/FrameSceneChangePublicationTests.cpp
	Scene/SceneMutationQueueTests.cpp
	Scene/TransactionalMutationTestFixtures.cpp
	Scene/TransactionalMutationTests.cpp
	Scene/TransactionalMutationConflictTests.cpp
	Scene/TransactionalMutationStressTests.cpp
	Scene/TransactionalMutationDiagnosticsTests.cpp
	Scene/TransactionalMutationPolicyTests.cpp
	Scene/TransactionalMutationSerializationTests.cpp
	Scene/AutomationTransactionVisibilityTests.cpp
	Scene/ParallelMutationBufferTests.cpp
	${CMAKE_CURRENT_SOURCE_DIR}/Scene/SkyComponentSerializationTests.cpp
	Scene/SceneStreamingDeferredLoadTests.cpp
	Scene/SpatialBoundsTests.cpp
	Scene/SpatialIndexEdgeTests.cpp
	Scene/SpatialIndexQueryTests.cpp
	Scene/SpatialIndexRefreshTests.cpp
	UI/UIElementTests.cpp
	UI/UILayoutEngineTests.cpp
	UI/UIParserTests.cpp
	UI/UISystemPreparationTests.cpp
	UI/UIStyleTests.cpp
	${CMAKE_SOURCE_DIR}/Engine/Resource/MaterialRuntimeContract.cpp
)

target_include_directories(TerraEngine-EngineTests
	PRIVATE
		${CMAKE_CURRENT_SOURCE_DIR}
		# Some cooker-side codec headers intentionally include the public engine
		# format contract through its repository-qualified path.
		${CMAKE_SOURCE_DIR}
		${CMAKE_SOURCE_DIR}/Engine/Core/Object
		${CMAKE_SOURCE_DIR}/Engine/Runtime/ContentMount
		${CMAKE_SOURCE_DIR}/Editor/Export
		${CMAKE_SOURCE_DIR}/Editor/AssetCompilers
		${CMAKE_SOURCE_DIR}/External/xxhash
		${CMAKE_SOURCE_DIR}/External/zstd/lib
		# The real-provider offline test includes miniaudio privately. Provider
		# headers remain absent from TerraEngine's installed public SDK.
		${TERRAENGINE_MINIAUDIO_ROOT}
)

target_link_libraries(TerraEngine-EngineTests
	PRIVATE
		TerraEngine-Engine
		TerraEngineVirtualGeometrySchemas
		# PhysicsJobAdapterTests exercises the provider-private bridge directly.
		# Keep Jolt private to this test target so gameplay consumers still see no
		# provider headers or link requirements.
		Jolt
		TerraEngineAudioMiniaudioRuntime
		TerraEngineCaptureDecodeAssertions
		libzstd_static
		xxhash
)

# Generate owned legal texture inputs beside the installed acceptance runner.
# This validation utility reuses fixture definitions and the production engine
# for file writing; expected image grids remain independently authored in tests.
add_executable(TerraEngineTextureUiFixtureGenerator
	${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/TextureUiFixtureGenerator.cpp)
target_compile_features(TerraEngineTextureUiFixtureGenerator PRIVATE cxx_std_20)
target_include_directories(TerraEngineTextureUiFixtureGenerator PRIVATE
	${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/Engine ${CMAKE_SOURCE_DIR}/Tests/Engine
	${CMAKE_SOURCE_DIR}/External/json/include)
target_link_libraries(TerraEngineTextureUiFixtureGenerator PRIVATE TerraEngine-Engine)

# Preserve the exact rejected bytes as validation data in a clean install.
install(FILES ${CMAKE_SOURCE_DIR}/Tests/Fixtures/McpCameraImages/invalid-fallback.png
	DESTINATION "${CMAKE_BINARY_DIR}/Build/Tests/Fixtures/McpCameraImages"
	COMPONENT CaptureValidation)
set_target_properties(TerraEngineTextureUiFixtureGenerator PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

set_target_properties(TerraEngine-EngineTests PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	# Installed tests resolve their bundled native owners relative to this
	# Tests category, so clean runs never depend on build-tree loader paths.
	set_target_properties(TerraEngine-EngineTests PROPERTIES
		INSTALL_RPATH "${TERRAENGINE_LOCAL_RPATH}/../../Engine")
endif()

if(MSVC)
	target_compile_options(TerraEngine-EngineTests PRIVATE /FS)
endif()

target_compile_definitions(TerraEngine-EngineTests
	PRIVATE
		XXH_STATIC_LINKING_ONLY
		ZSTD_STATIC_LINKING_ONLY
		TERRAENGINE_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

if(WIN32)
	add_custom_command(TARGET TerraEngine-EngineTests POST_BUILD
		# Windows loads dependent DLLs from the executable directory first, so copy
		# the engine and vendor runtime DLLs beside the test executable for CTest.
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			$<TARGET_RUNTIME_DLLS:TerraEngine-EngineTests>
			$<TARGET_FILE_DIR:TerraEngine-EngineTests>
		COMMAND_EXPAND_LISTS
	)
endif()

# Keep held-worker fault cases in their owned watchdog lane, so a regression
# cannot strand the aggregate native test process on an unreleased worker.
add_test(NAME Engine.SpatialUnitTests COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
# The long journal gate owns a singleton profiler plus a controlled worker pool.
# Run it in its own process below so the aggregate registry cannot inherit test
# state or ThreadPool history, while full CTest still executes the exact gate.
set(profiler_journal_stress_filter Engine.ProfilerCapturePerformance.LiveThirtyThousandFramesStayResidentBounded)
set_tests_properties(Engine.SpatialUnitTests PROPERTIES
	LABELS "Engine"
	ENVIRONMENT "TERRAENGINE_TEST_EXCLUDE_FILTER=${profiler_journal_stress_filter},Engine.FrameFailureLifecycle,Engine.ResourceAsyncLifecycle,Engine.SceneMutationFailureSafety,Scene.SaveFailureSafety,Audio.WorldCellCapture,Engine.OwnedProcess,Engine.SceneLoadRecovery,Engine.NestedTaskSettlement,Engine.OwnedImportExecutor,Engine.ArtifactValidation,Engine.JobGraph.FailureSettlement,Engine.RuntimeMemorySafety,Water."
)

# These CPU contracts own Water registration and graph ordering. The installed
# fixture lane supplies the separate native raster and readback evidence.
add_test(NAME Engine.Water.Foundation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Foundation PROPERTIES
	LABELS "Engine;Water;Scene;Renderer"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Publication,Water.Raster"
)
add_test(NAME Engine.Water.AuthoringTransactions COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.AuthoringTransactions PROPERTIES
	LABELS "Engine;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Authoring."
)
add_test(NAME Engine.Water.Pool COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Pool PROPERTIES
	LABELS "Engine;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Pool."
)
add_test(NAME Engine.Water.Preview COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Preview PROPERTIES
	LABELS "Engine;Water;Scene;Scheduler"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Preview."
)
add_test(NAME Engine.Water.Temporal COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Temporal PROPERTIES
	LABELS "Engine;Water;Renderer"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Temporal."
)

add_test(NAME Engine.Water.Outdoor COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Outdoor PROPERTIES
	LABELS "Engine;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Outdoor."
)

# Keep certified outdoor contact regressions independently runnable.
add_test(NAME Engine.Water.OutdoorContact COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.OutdoorContact PROPERTIES
	LABELS "Engine;Water;Physics;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.OutdoorContact."
)

add_test(NAME Engine.Water.Wave COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Wave PROPERTIES
	LABELS "Engine;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Wave."
)

add_test(NAME Engine.Water.Foam COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Foam PROPERTIES
	LABELS "Engine;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Foam."
)

# Isolate River contact foam transport and source authority checks.
add_test(NAME Engine.Water.InteractionFoam COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.InteractionFoam PROPERTIES
	LABELS "Engine;Water;Physics;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.InteractionFoam."
)

add_test(NAME Engine.Water.MeshTopology COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.MeshTopology PROPERTIES
	WORKING_DIRECTORY $<TARGET_FILE_DIR:TerraEngine-EngineTests>
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.MeshTopology."
)

add_test(NAME Engine.Water.Breakers COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.Breakers PROPERTIES
	WORKING_DIRECTORY $<TARGET_FILE_DIR:TerraEngine-EngineTests>
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Breakers."
)

add_test(NAME Engine.Water.Source COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
add_test(NAME Engine.Water.ManagedBody COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.ManagedBody PROPERTIES
	LABELS "Engine;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Managed."
)
set_tests_properties(Engine.Water.Source PROPERTIES
	LABELS "Engine;Water;Scene"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.Source."
)
add_test(NAME Engine.Water.ContactImpulse COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.ContactImpulse PROPERTIES
	LABELS "Engine;Water;Physics"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.ContactImpulse."
)
add_test(NAME Engine.Water.ThreadedLifecycle COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Water.ThreadedLifecycle PROPERTIES
	LABELS "Engine;Water;Scene;Scheduler"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Water.ThreadedLifecycle."
)

# Give the unbounded-scene scheduler contract its own focused CTest entry.
add_test(NAME Engine.WorldSpatialScheduler COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.WorldSpatialScheduler PROPERTIES
	LABELS "Engine;Scene;Scheduler;UnboundedScenes"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.WorldSpatialScheduler"
)

# Audio slices stay device-independent: the fake backend and immutable planning
# contracts provide authoritative CI evidence even on muted/headless machines.
add_test(NAME Engine.AudioProviderContract COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioProviderContract PROPERTIES LABELS "Engine;Audio;Provider" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.ProviderContract")
add_test(NAME Engine.AudioFileFormat COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioFileFormat PROPERTIES LABELS "Engine;Audio;Asset" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.FileFormat")
add_test(NAME Engine.AudioPlayback COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioPlayback PROPERTIES LABELS "Engine;Audio;Playback" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.Playback")
add_test(NAME Engine.AudioSpatial COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioSpatial PROPERTIES LABELS "Engine;Audio;Spatial" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.Spatial")
add_test(NAME Engine.AudioControl COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioControl PROPERTIES LABELS "Engine;Audio;Control" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.ControlQueue,Audio.ControlIntegration,Audio.MixConfiguration")
add_test(NAME Engine.AudioManaged COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioManaged PROPERTIES LABELS "Engine;Audio;Managed" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.ManagedAbi")
add_test(NAME Engine.AudioScheduler COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioScheduler PROPERTIES LABELS "Engine;Audio;Scheduler" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.Scheduler")
add_test(NAME Engine.AudioRuntimeRobustness COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioRuntimeRobustness PROPERTIES LABELS "Engine;Audio;Robustness" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.Listener,Audio.VoiceLimit,Audio.FailureRecovery,Audio.ResourceStability")
add_test(NAME Engine.AudioOfflineRender COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
# This registration calls miniaudio's manual mixer with noDevice=true, so it is
# safe on muted workstations and headless CI while still exercising real decoding.
set_tests_properties(Engine.AudioOfflineRender PROPERTIES LABELS "Engine;Audio;Provider;Offline" ENVIRONMENT "TERRAENGINE_TEST_FILTER=Audio.OfflineRender")
add_test(NAME Engine.AudioExportRuntime COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AudioExportRuntime PROPERTIES
	LABELS "Engine;Audio;Export;Runtime"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=AudioExportRuntime")

add_test(NAME Engine.ProfilerJournalStress COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.ProfilerJournalStress PROPERTIES
	LABELS "Engine;Profiler;Stress;Performance"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=${profiler_journal_stress_filter}"
)

# This smoke process loads TerraEngine.CSharp.dll through the real .NET host and
# crosses the native dispatcher with public API calls. Running from the native
# output directory lets Windows resolve TerraEngine.dll and its bundled peers.
add_test(
	NAME Engine.ManagedRuntimeApiSmoke
	COMMAND ${TERRAENGINE_DOTNET_COMMAND} run
		--project "${CMAKE_SOURCE_DIR}/Tests/Managed/RuntimeApiSmoke/RuntimeApiSmoke.csproj"
		--configuration Debug
)
set_tests_properties(Engine.ManagedRuntimeApiSmoke PROPERTIES
	LABELS "Engine;Managed;Scripting"
	WORKING_DIRECTORY "$<TARGET_FILE_DIR:TerraEngine-EngineTests>"
)

add_test(NAME Engine.PhysicsDependencyContract COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsDependencyContract PROPERTIES
	LABELS "Engine;Physics;Dependency"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.DependencyContract"
)

add_test(NAME Engine.PhysicsFoundation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsFoundation PROPERTIES
	LABELS "Engine;Physics;Foundation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Handle,Physics.Settings,Physics.BackendBoundary,Physics.JobAdapter,Physics.CommandQueue,Physics.Transaction"
)

add_test(NAME Engine.PhysicsSimulationComponents COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsSimulationComponents PROPERTIES
	LABELS "Engine;Physics;Simulation;Components"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Components,Physics.Serialization,Physics.Material,Physics.FixedStep,Physics.RigidBody,Physics.Scheduler"
)

add_test(NAME Engine.PhysicsCookedShapes COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsCookedShapes PROPERTIES
	LABELS "Engine;Physics;Cooking"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.ColliderRecipe,Physics.CookedColliderAsset,Physics.CookedShapeSimulation,Physics.CookedShapeCache"
)

add_test(NAME Engine.PhysicsQueriesAndEvents COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsQueriesAndEvents PROPERTIES
	LABELS "Engine;Physics;Queries;Events"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.GameplayCommand,Physics.Query,Physics.Event,Physics.StalePublication,Physics.Provider"
)

add_test(NAME Engine.PhysicsConstraintsAndCharacters COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsConstraintsAndCharacters PROPERTIES
	LABELS "Engine;Physics;Constraints;Characters"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.ConstraintComponent,Physics.CharacterComponent,Physics.Serialization.ConstraintAndCharacter,Physics.ConstraintSimulation,Physics.CharacterSimulation,Physics.ConstraintWorld,Physics.CharacterWorld"
)

add_test(NAME Engine.PhysicsDiagnostics COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsDiagnostics PROPERTIES
	LABELS "Engine;Physics;Diagnostics;Profiler"
	# The dedicated stress lane already runs the long journal case in isolation.
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Scheduler,Engine.Profiler;TERRAENGINE_TEST_EXCLUDE_FILTER=${profiler_journal_stress_filter}"
)

add_test(NAME Engine.PhysicsPerformance COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsPerformance PROPERTIES
	LABELS "Engine;Physics;Performance"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.Performance"
)

add_test(NAME Engine.PhysicsManaged COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsManaged PROPERTIES
	LABELS "Engine;Physics;Managed"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=PhysicsManaged"
)

add_test(NAME Engine.PhysicsExport COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsExport PROPERTIES
	LABELS "Engine;Physics;Export"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=PhysicsExportRuntime"
)

add_test(NAME Engine.PhysicsStress COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.PhysicsStress PROPERTIES
	LABELS "Engine;Physics;Stress;Determinism;Lifecycle"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Physics.DeterminismStress,Physics.LifecycleStress"
)

# Navigation has deliberately narrow CTest lanes so contributors can isolate
# foundation, terrain-backed ground routing, hard-break absence, dynamic publication, and
# managed ABI regressions without selecting unrelated engine workloads.
add_test(NAME Engine.Navigation.Foundation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Navigation.Foundation PROPERTIES
	LABELS "Engine;Navigation;Foundation;Dependency;Scheduler"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Navigation.DependencyContract,Engine.Navigation.Types,Navigation.Geometry,Navigation.HardBreak,Navigation.Scheduler,Navigation.Backend"
)
add_test(NAME Engine.Navigation.Ground COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Navigation.Ground PROPERTIES
	LABELS "Engine;Navigation;Ground;Terrain;HardBreak"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Navigation.MeshGround,Navigation.GroundTerrain,Navigation.ClearanceKernel,Navigation.Query,Navigation.HardBreak"
)
add_test(NAME Engine.Navigation.Dynamic COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Navigation.Dynamic PROPERTIES
	LABELS "Engine;Navigation;Dynamic;Streaming;Concurrency;Lifecycle"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Navigation.Dynamic,Navigation.Streaming,Navigation.LargeWorld,Navigation.RouteValidity,Engine.NavigationLifecycle,Navigation.SavedNavigation,Navigation.SavedCoverage"
)
add_test(NAME Engine.Navigation.ManagedAbi COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Navigation.ManagedAbi PROPERTIES
	LABELS "Engine;Navigation;Managed;ABI"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=NavigationManaged,Navigation.ManagedAbi,Navigation.ObjectManaged,Navigation.OutcomeParity"
)

add_test(NAME Engine.Navigation.ObjectIntegration COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Navigation.ObjectIntegration PROPERTIES
	LABELS "Engine;Navigation;Object;Integration"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Navigation.ObjectIntegration"
)

# Agent and preserved direct-query contracts remain individually visible in CTest.
add_test(NAME Engine.Navigation.Agents COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Navigation.Agents PROPERTIES
	LABELS "Engine;Navigation;Agent;Concurrency;Lifecycle"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Navigation.Agent,Navigation.DirectQuery,Navigation.DynamicContract,Navigation.Publication"
)

add_test(NAME Engine.VirtualGeometryFoundation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryFoundation PROPERTIES
	LABELS "Engine;VirtualGeometry"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry,RenderTypes,Renderer.Diagnostics,Resource.Residency"
)

# Keep a stable production contract slice independent of the broader renderer
# registry. It covers truth/evidence, scheduler/publication boundaries,
# portable visibility, backend contracts, and animated-page integration without
# pretending that a live GPU or soak ran inside CTest.
add_test(NAME Engine.VirtualGeometryProductionContracts COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryProductionContracts PROPERTIES
	LABELS "Engine;VirtualGeometry;Production;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Capability,VirtualGeometry.GpuTiming,Renderer.VulkanVirtualGeometryTiming,VirtualGeometry.Evidence,VirtualGeometry.Scheduler,VirtualGeometry.Publication,VirtualGeometry.Visibility,VirtualGeometry.Backend,AnimatedVirtualGeometry"
)

add_test(NAME Engine.RenderRouteParity COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.RenderRouteParity PROPERTIES
	LABELS "Engine;Renderer;VirtualGeometry;Parity"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Renderer.RouteParity,VirtualGeometry.ViewEvidence,Renderer.ViewLifecycle"
)

add_test(NAME Engine.RendererScaleAndGrouping COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.RendererScaleAndGrouping PROPERTIES
	LABELS "Engine;Renderer;Performance;Grouping"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Renderer.PersistentTopology,Renderer.SharedSubmission,Renderer.VulkanGroupedSubmission,Renderer.ScalePerformance"
)

add_test(NAME Engine.VirtualGeometryHardening COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryHardening PROPERTIES
	LABELS "Engine;VirtualGeometry;Hardening"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Hardening"
)

add_test(NAME Engine.VirtualGeometryRenderer COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryRenderer PROPERTIES
	LABELS "Engine;VirtualGeometry;Renderer;Stress"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Render,VirtualGeometry.Diagnostics,VirtualGeometry.HiZ,VirtualGeometry.ShaderLayout,VirtualGeometry.Quality,VirtualGeometry.Stress"
)

add_test(NAME Engine.VirtualGeometryBatching COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryBatching PROPERTIES
	LABELS "Engine;VirtualGeometry;Batching"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Batching"
)

add_test(NAME Engine.VirtualGeometryCompaction COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryCompaction PROPERTIES
	LABELS "Engine;VirtualGeometry;Compaction"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Compaction"
)

add_test(NAME Engine.VirtualGeometryCulling COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryCulling PROPERTIES
	LABELS "Engine;VirtualGeometry;Culling"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Culling"
)

add_test(NAME Engine.VirtualGeometryPerformanceGate COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryPerformanceGate PROPERTIES
	LABELS "Engine;VirtualGeometry;Performance"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.PerformanceGate"
)

add_test(NAME Engine.VirtualGeometryShadow COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryShadow PROPERTIES
	LABELS "Engine;VirtualGeometry;Shadow"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Render.Shadow,VirtualGeometry.Diagnostics.PublishesPerShadowViewCountersSeparately"
)

add_test(NAME Engine.VirtualGeometryResource COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryResource PROPERTIES
	LABELS "Engine;VirtualGeometry;Resource;Streaming"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometry.Resource,Resource.Residency,Resource.Streaming"
)

add_test(NAME Engine.VirtualGeometryPageStreaming COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryPageStreaming PROPERTIES
	LABELS "Engine;VirtualGeometry;Streaming"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometryPageStreaming"
)

add_test(NAME Engine.VirtualGeometryPageResidency COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VirtualGeometryPageResidency PROPERTIES
	LABELS "Engine;VirtualGeometry;Resource;Streaming"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=VirtualGeometryPageResidency"
)

add_test(NAME Engine.RendererRecovery COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.RendererRecovery PROPERTIES
	LABELS "Engine;RendererRecovery;DeviceLoss"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=RendererRecovery,DeviceLoss,RenderFailureContainment,PlatformUtils,SystemScheduler,ExportRuntime"
)

add_test(NAME Engine.VulkanImageReadback COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.VulkanImageReadback PROPERTIES
	LABELS "Engine;Renderer;Vulkan;ImageReadback"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Renderer.VulkanImageReadback"
)

add_test(NAME Engine.AdaptiveVirtualGeometry COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AdaptiveVirtualGeometry PROPERTIES
	LABELS "Engine;VirtualGeometry;AdaptiveVirtualGeometry"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=AdaptiveVirtualGeometry"
)

# The broad Animation filter is intentionally stable. Story-specific test names
# can be added under Tests/Engine/Animation without changing CTest wiring.
add_test(NAME Engine.Animation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Animation PROPERTIES
	LABELS "Engine;Animation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Animation"
)
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Engine/Terrain/TerrainDiagnosticsTests.cpp")
	target_compile_definitions(TerraEngine-EngineTests PRIVATE TERRAENGINE_HAS_TERRAIN_DIAGNOSTICS_TESTS=1)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Engine/Terrain/TerrainAutomationDiagnosticTests.cpp")
	target_compile_definitions(TerraEngine-EngineTests PRIVATE TERRAENGINE_HAS_TERRAIN_AUTOMATION_DIAGNOSTIC_TESTS=1)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Engine/Terrain/TerrainMultithreadedStressTests.cpp")
	target_compile_definitions(TerraEngine-EngineTests PRIVATE TERRAENGINE_HAS_TERRAIN_MULTITHREADED_STRESS_TESTS=1)
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Engine/Terrain/TerrainExportRuntimeTests.cpp")
	target_compile_definitions(TerraEngine-EngineTests PRIVATE TERRAENGINE_HAS_TERRAIN_EXPORT_RUNTIME_TESTS=1)
endif()

add_test(NAME Engine.Terrain.Foundation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Foundation PROPERTIES
	LABELS "Engine;Terrain;Foundation"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain."
)

add_test(NAME Engine.Terrain.Sculpt COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Sculpt PROPERTIES
	LABELS "Engine;Terrain;Sculpt"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.BrushKernel,Terrain.PageCooker"
)

add_test(NAME Engine.MemoryFoundation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.MemoryFoundation PROPERTIES
	LABELS "Engine;Memory"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Memory")

add_test(NAME Engine.Terrain.Resize COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Resize PROPERTIES
	LABELS "Engine;Terrain;Resize;Expansion;Crop;Atomicity"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Resize"
)

add_test(NAME Engine.Terrain.AtomicEdit COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.AtomicEdit PROPERTIES
	LABELS "Engine;Terrain;Transactions;AtomicEdit"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.AtomicEdit"
)

add_test(NAME Engine.Terrain.LargeWorld COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.LargeWorld PROPERTIES
	LABELS "Engine;Terrain;LargeWorld"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.LargeWorld"
)

if(TARGET TerraEngineTerrainTransactionStress)
	add_test(NAME Engine.Terrain.TransactionStress COMMAND $<TARGET_FILE:TerraEngineTerrainTransactionStress> --workers 4 --iterations 10000 --seed 0x7e11a9)
	set_tests_properties(Engine.Terrain.TransactionStress PROPERTIES
		LABELS "Engine;Terrain;Transactions;Stress"
		TIMEOUT 120
	)
endif()
if(TARGET TerraEngineTerrainFixtureGenerator)
	add_test(NAME Engine.Terrain.LargeWorldFixture COMMAND $<TARGET_FILE:TerraEngineTerrainFixtureGenerator> --output ${CMAKE_BINARY_DIR}/terrain-256km.json)
	set_tests_properties(Engine.Terrain.LargeWorldFixture PROPERTIES
		LABELS "Engine;Terrain;LargeWorld;Fixture")
	add_test(NAME Engine.Terrain.LargeWorldBenchmark COMMAND $<TARGET_FILE:TerraEngineTerrainBenchmark>
		--fixture ${CMAKE_BINARY_DIR}/terrain-256km.json --route terrain-1000km-edit-route
		--output ${CMAKE_BINARY_DIR}/terrain-benchmark-result.json)
	set_tests_properties(Engine.Terrain.LargeWorldBenchmark PROPERTIES
		LABELS "Engine;Terrain;LargeWorld;Benchmark"
		DEPENDS Engine.Terrain.LargeWorldFixture)
endif()

add_test(NAME Engine.Terrain.Surface COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Surface PROPERTIES
	LABELS "Engine;Terrain;Surface;Layers"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Layers,Terrain.Surface")

# The terrain rendering overhaul keeps focused contracts independently runnable so a failure
# identifies format, mapping, sampler, selection, or residency ownership.
add_test(NAME Engine.Terrain.Format COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Format PROPERTIES
	LABELS "Engine;Terrain;Format;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Format")

add_test(NAME Engine.Terrain.Mapping COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Mapping PROPERTIES
	LABELS "Engine;Terrain;Mapping"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Mapping,Terrain.Coordinates")

# These cases live under Residency. Commas belong to the harness filter;
# semicolons would split CMake's ENVIRONMENT property into separate variables.
add_test(NAME Engine.Terrain.Sampler COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Sampler PROPERTIES
	LABELS "Engine;Terrain;Sampler;Vulkan;Residency"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Residency.SamplerPolicy,Terrain.Residency.SampledAliases,Terrain.Residency.DiagnosticsExposeValidationSampler")

add_test(NAME Engine.Terrain.Lod COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Lod PROPERTIES
	LABELS "Engine;Terrain;LOD;Seams;VirtualGeometry"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Lod")

add_test(NAME Engine.Terrain.Residency COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Residency PROPERTIES
	LABELS "Engine;Terrain;Residency;Streaming;Fallback"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Residency")

add_test(NAME Engine.Terrain.Collision COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Collision PROPERTIES
	LABELS "Engine;Terrain;Physics;Collision"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Holes,Terrain.HeightFieldRecipe,Terrain.CollisionPublication")

add_test(NAME Engine.Terrain.Procedural COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Terrain.Procedural PROPERTIES
	LABELS "Engine;Terrain;Procedural;Determinism"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Procedural")

if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Engine/Terrain/TerrainAutomationDiagnosticTests.cpp")
	add_test(NAME Engine.Terrain.AutomationDiagnostics COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
	set_tests_properties(Engine.Terrain.AutomationDiagnostics PROPERTIES
		LABELS "Engine;Terrain;Automation;Diagnostics"
		ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.AutomationDiagnostics")
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Engine/Terrain/TerrainMultithreadedStressTests.cpp")
	add_test(NAME Engine.Terrain.MultithreadedStress COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
	set_tests_properties(Engine.Terrain.MultithreadedStress PROPERTIES
		LABELS "Engine;Terrain;Stress;Concurrency"
		ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.Stress")
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/Tests/Engine/Terrain/TerrainExportRuntimeTests.cpp")
	add_test(NAME Engine.Terrain.ExportRuntime COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
	set_tests_properties(Engine.Terrain.ExportRuntime PROPERTIES
		LABELS "Engine;Terrain;Export;Runtime;ContentMount"
		ENVIRONMENT "TERRAENGINE_TEST_FILTER=Terrain.ExportRuntime")
endif()

add_test(NAME Engine.Locomotion.Scheduler COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Scheduler PROPERTIES
	LABELS "Engine;Locomotion;Scheduler;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Locomotion.Scheduler"
)

add_test(NAME Engine.Locomotion.Core COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Core PROPERTIES
	LABELS "Engine;Locomotion;Core;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Locomotion.Configuration,Engine.Locomotion.Core"
)

add_test(NAME Engine.Locomotion.Physics COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Physics PROPERTIES
	LABELS "Engine;Locomotion;Physics;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Locomotion.Physics"
	RUN_SERIAL TRUE
)

add_test(NAME Engine.Locomotion.Authority COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Authority PROPERTIES
	LABELS "Engine;Locomotion;Authority;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Locomotion.Commands,Locomotion.Lease,Engine.Locomotion.Lifecycle,Engine.Locomotion.Authority"
)

# Keep every navigation contract in one explicitly registered qualification lane.
add_test(NAME Engine.Locomotion.Navigation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Navigation PROPERTIES
	LABELS "Engine;Locomotion;Navigation;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Locomotion.Navigation,Locomotion.NavigationIngress"
	RUN_SERIAL TRUE
)

add_test(NAME Engine.Locomotion.Interop COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Interop PROPERTIES
	LABELS "Engine;Locomotion;Interop;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Locomotion.Interop"
)

add_test(NAME Engine.Locomotion.Animation COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Animation PROPERTIES
	LABELS "Engine;Locomotion;Animation;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Locomotion.Animation,Locomotion.RootInterval,Engine.Locomotion.RootBinding,Engine.Locomotion.RagdollRecovery"
	RUN_SERIAL TRUE
)

add_test(NAME Engine.Locomotion.Stress COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.Locomotion.Stress PROPERTIES
	LABELS "Engine;Locomotion;Stress;Contract"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Engine.Locomotion.Stress"
	RUN_SERIAL TRUE
	TIMEOUT 180
)

# The cross-platform acceptance stream is semantic correctness work, not a
# benchmark. Keeping it as a separately named serial test makes the exact
# 100,000-tick evidence selectable on every installed toolchain without hiding
# the workload behind the shorter developer smoke profile.
add_test(NAME Engine.AnimationDeterminism100k COMMAND $<TARGET_FILE:TerraEngine-EngineTests>)
set_tests_properties(Engine.AnimationDeterminism100k PROPERTIES
	LABELS "Engine;Animation;Determinism;CrossPlatform"
	ENVIRONMENT "TERRAENGINE_TEST_FILTER=Animation.CrossPlatformDeterminism;TERRAENGINE_ANIMATION_DETERMINISM_TICKS=100000"
	RUN_SERIAL TRUE
	TIMEOUT 1800
)

# Give the catch-all the direct-test filter union first. The narrower feature
# groups below still execute the union when their catalogs run together.
get_property(engine_direct_tests DIRECTORY PROPERTY TESTS)
terraengine_exclude_focused_native_cases(Engine.SpatialUnitTests ${engine_direct_tests})
terraengine_exclude_focused_native_cases(Engine.VirtualGeometryFoundation
	Engine.VirtualGeometryProductionContracts Engine.RenderRouteParity
	Engine.VirtualGeometryHardening Engine.VirtualGeometryRenderer Engine.VirtualGeometryBatching
	Engine.VirtualGeometryCompaction Engine.VirtualGeometryCulling Engine.VirtualGeometryPerformanceGate
	Engine.VirtualGeometryResource Engine.VirtualGeometryPageStreaming Engine.VirtualGeometryPageResidency
	Engine.AdaptiveVirtualGeometry)
terraengine_exclude_focused_native_cases(Engine.VirtualGeometryRenderer Engine.VirtualGeometryShadow)
terraengine_exclude_focused_native_cases(Engine.Terrain.Foundation
	Engine.Terrain.Sculpt Engine.Terrain.Resize Engine.Terrain.AtomicEdit Engine.Terrain.LargeWorld
	Engine.Terrain.Surface Engine.Terrain.Format Engine.Terrain.Mapping Engine.Terrain.Lod
	Engine.Terrain.Residency Engine.Terrain.Collision Engine.Terrain.Procedural
	Engine.Terrain.AutomationDiagnostics Engine.Terrain.MultithreadedStress Engine.Terrain.ExportRuntime)
terraengine_exclude_focused_native_cases(Engine.Terrain.Residency Engine.Terrain.Sampler)

# Independent process-tree ownership protects deadlock/teardown regressions.
# Native harnesses also reject zero selected cases on every supported platform.
if(WIN32)
	# Developer command prompts can omit PowerShell from PATH. Both supported
	# Windows installations provide these standard discovery locations.
	find_program(TERRAENGINE_CORRECTNESS_POWERSHELL NAMES pwsh powershell
		HINTS "$ENV{ProgramFiles}/PowerShell/7"
			"$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0" REQUIRED)
endif()
function(terraengine_add_correctness_slice name target filter minimum_cases)
	if(WIN32)
		add_test(NAME ${name} COMMAND ${TERRAENGINE_CORRECTNESS_POWERSHELL}
			-NoProfile -ExecutionPolicy Bypass -File ${CMAKE_SOURCE_DIR}/Tests/Tools/Correctness/RunNativeCorrectnessSlice.ps1
			-Executable $<TARGET_FILE:${target}> -Filter ${filter} -MinimumCases ${minimum_cases} -TimeoutSeconds 120)
	else()
		add_test(NAME ${name} COMMAND $<TARGET_FILE:${target}>)
	endif()
	if(name STREQUAL "Engine.ResourceAsyncLifecycle")
		set(worker_count 0)
	else()
		set(worker_count 2)
	endif()
	set_tests_properties(${name} PROPERTIES LABELS "Correctness;FailureSafety"
		TIMEOUT 135 RUN_SERIAL TRUE
		ENVIRONMENT "TERRAENGINE_TEST_FILTER=${filter};TERRAENGINE_THREADPOOL_WORKERS=${worker_count}")
endfunction()
terraengine_add_correctness_slice(Engine.SceneMutationFailureSafety TerraEngine-EngineTests Engine.SceneMutationFailureSafety 52)

# Admission tests deliberately reproduce pre-fix defects before the repair wave.
# Their stable registry names also provide the final nonempty acceptance slice.
target_sources(TerraEngine-EngineTests PRIVATE
	Scripting/ManagedTransactionRejectionTests.cpp
	Scripting/HostInitializationContractTests.cpp
	Scene/MutationSubmissionOrderTests.cpp
	UI/MarkupReferenceRoundTripTests.cpp)
# Simulation review cases call the real preparation/publication APIs. Keep
# registration explicit so newly authored files cannot become empty evidence.
target_sources(TerraEngine-EngineTests PRIVATE
	Audio/SpatialDecoderChannelTests.cpp
	Input/ScrollFramePublicationTests.cpp
	Resource/PackagedNavigationCompanionTests.cpp
	Renderer/ViewPublicationIdentityTests.cpp
	Renderer/AnimationUploadIdentityTests.cpp
	Renderer/ShaderViewContractTests.cpp
	Navigation/NavigationSnapshotIdentityTests.cpp
	Navigation/PortalResidencyLifecycleTests.cpp
	Physics/FrameQueryAuthoringTests.cpp
	Physics/TerrainSeamOwnershipTests.cpp
	Terrain/SurfaceAllocationCanonicalityTests.cpp
	Terrain/LazyHeightLifecycleTests.cpp
	Terrain/TerrainSurfaceCoordinateTests.cpp
	Scene/SpatialStreamingProgressTests.cpp
	Terrain/DiagnosticStableOrderTests.cpp)
# Native review cases are registered only under an explicit runtime opt-in. The
# ordinary engine runner therefore remains headless, including unfiltered runs.
# VMA's implementation is local to this support translation unit; owned handles
# cross the test boundary, while its allocator implementation stays private.
add_library(TerraEngineReviewVulkanFixture STATIC
	${CMAKE_SOURCE_DIR}/Tests/Support/ReviewRemediation/VulkanReviewFixture.cpp
	${CMAKE_SOURCE_DIR}/Tests/Support/ReviewRemediation/TerrainSurfaceCoordinateInputs.cpp)
target_compile_features(TerraEngineReviewVulkanFixture PRIVATE cxx_std_20)
target_include_directories(TerraEngineReviewVulkanFixture
	PRIVATE ${CMAKE_SOURCE_DIR}/External/VMA/include ${CMAKE_SOURCE_DIR}/External/volk
	${CMAKE_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/Engine)
target_compile_definitions(TerraEngineReviewVulkanFixture PRIVATE
	VK_NO_PROTOTYPES TERRAENGINE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(TerraEngineReviewVulkanFixture
	PRIVATE Vulkan::Headers TerraEngine-Engine Threads::Threads ${CMAKE_DL_LIBS})
if(MSVC)
	target_compile_options(TerraEngineReviewVulkanFixture PRIVATE /FS /bigobj)
endif()
target_link_libraries(TerraEngine-EngineTests PRIVATE TerraEngineReviewVulkanFixture)
# The controlled vertex producer is validation-only shader source. Keeping it
# under the engine shader tree preserves the dedicated shader-file contract.
install(FILES
	${CMAKE_SOURCE_DIR}/Engine/Shaders/Tests/ReviewRemediation/TerrainVisibilityCoordinates.vert.hlsl
	${CMAKE_SOURCE_DIR}/Engine/Shaders/Tests/ReviewRemediation/VirtualGeometryReconstruction.comp.hlsl
	DESTINATION ${CMAKE_BINARY_DIR}/Build/Engine/Shaders/Tests/ReviewRemediation
	COMPONENT ReviewRemediation)
# Validation shader sources retain the same relative include tree as checkout.
install(DIRECTORY ${CMAKE_SOURCE_DIR}/Engine/Shaders/
	DESTINATION ${CMAKE_BINARY_DIR}/Build/Engine/Shaders
	COMPONENT ReviewRemediation FILES_MATCHING PATTERN "*.hlsli")
# Only native domain units include Vulkan/VMA. Source-local settings preserve
# unrelated test commands instead of rebuilding every headless test for a fixture.
set_property(SOURCE
	Animation/ProceduralGpuPoseParityTests.cpp
	Renderer/AnimationUploadIdentityTests.cpp
	Renderer/ShaderViewContractTests.cpp
	Terrain/TerrainSurfaceCoordinateTests.cpp
	APPEND PROPERTY INCLUDE_DIRECTORIES
	${CMAKE_SOURCE_DIR}/External/VMA/include
	${CMAKE_SOURCE_DIR}/External/volk
	$<TARGET_PROPERTY:Vulkan::Headers,INTERFACE_INCLUDE_DIRECTORIES>)
set_property(SOURCE
	Animation/ProceduralGpuPoseParityTests.cpp
	Renderer/AnimationUploadIdentityTests.cpp
	Renderer/ShaderViewContractTests.cpp
	Terrain/TerrainSurfaceCoordinateTests.cpp
	APPEND PROPERTY COMPILE_DEFINITIONS VK_NO_PROTOTYPES)
add_dependencies(TerraEngine-EngineTests TerraEngineDotNetHostFixture)
# Only the loader test needs this filename. Keeping it source-local avoids
# invalidating every unrelated engine test object when the fixture changes.
set_property(SOURCE Scripting/HostInitializationContractTests.cpp APPEND PROPERTY
	COMPILE_DEFINITIONS TERRAENGINE_DOTNET_HOST_FIXTURE_PATH="$<TARGET_FILE_NAME:TerraEngineDotNetHostFixture>")
terraengine_add_correctness_slice(Engine.ReviewRemediation TerraEngine-EngineTests
	"Engine.Review.MutationOrder,Scripting.TransactionRejection,Scripting.HostInitialization,Engine.UIParser.AttributeEntitiesSurviveSerialization,Engine.UIParser.SingleAndMultipleStyleReferencesSurviveEntities" 18)
# A coherent simulation group retains per-case evidence without adding a CTest
# for every finding. Native GPU work is a separate explicit acceptance lane.
set(review_simulation_cpu_filter "Audio.SpatialDecoder,Engine.Input.ScrollFrame,Resource.NavigationCompanion,Renderer.Review.ViewPublication,Renderer.Review.AnimationUpload,Animation.Review,Navigation.SnapshotIdentity,Navigation.PortalResidency,Physics.FrameQuery,Physics.FramePublication,Physics.TerrainSeam,Terrain.SurfaceAllocation,Terrain.WeightCanonicality,Terrain.LazyHeight,Engine.SpatialProgress,Engine.StreamingProgress,Terrain.Diagnostics.EqualCategoriesPreserveProducerOrder,Terrain.Diagnostics.AppendedConflictFactsFollowExistingFacts,Terrain.SurfaceCoordinates")
# Keep the admitted simulation cohort stable as later safety regressions arrive.
string(REPLACE "Animation.Review," "Animation.Review.Refresh,Animation.Review.AssetRollback,Animation.Review.AssetCodec,Animation.Review.Procedural,Animation.Review.HotReload," review_simulation_cpu_filter "${review_simulation_cpu_filter}")
terraengine_add_correctness_slice(Engine.ReviewSimulation TerraEngine-EngineTests
	"${review_simulation_cpu_filter}" 99)
option(TERRAENGINE_ENABLE_NATIVE_REVIEW_TESTS "Register watched native GPU review acceptance" OFF)
if(TERRAENGINE_ENABLE_NATIVE_REVIEW_TESTS)
	terraengine_add_correctness_slice(Engine.ReviewSimulationNative TerraEngine-EngineTests
		"Native.ReviewSimulation.AnimationUpload.,Native.ReviewSimulation.ShaderView.,Native.ReviewSimulation.Animation.,Native.ReviewSimulation.TerrainCoordinateInstruction." 10)
	set_property(TEST Engine.ReviewSimulationNative APPEND PROPERTY ENVIRONMENT
		TERRAENGINE_VULKAN_REVIEW_ENABLE=1
		"TERRAENGINE_REVIEW_INSTALL_ROOT=${CMAKE_BINARY_DIR}/Build"
		"TERRAENGINE_REVIEW_TERRAIN_SHADER_PACKAGES=${CMAKE_BINARY_DIR}/Build/Engine/Shaders/Terrain")
	set_tests_properties(Engine.ReviewSimulationNative PROPERTIES
		LABELS "Correctness;Native;GPU;OptIn" RUN_SERIAL TRUE TIMEOUT 300)
	terraengine_add_correctness_slice(Engine.PostProcessColorNative TerraEngine-EngineTests
		"Native.ReviewSimulation.PostProcessColor." 6)
	set_property(TEST Engine.PostProcessColorNative APPEND PROPERTY ENVIRONMENT
		TERRAENGINE_VULKAN_REVIEW_ENABLE=1
		"TERRAENGINE_REVIEW_INSTALL_ROOT=${CMAKE_BINARY_DIR}/Build")
	set_tests_properties(Engine.PostProcessColorNative PROPERTIES
		LABELS "Correctness;Native;GPU;OptIn" RUN_SERIAL TRUE TIMEOUT 300)
endif()

# Safety regressions use real ownership paths. Pre-narrowing observers stop
# malformed inputs before undefined conversion or vendor decoder calls.
include(${CMAKE_SOURCE_DIR}/Tests/Engine/Resource/Fixtures/ProductionShape/ReviewFixtureTargets.cmake)
target_sources(TerraEngine-EngineTests PRIVATE
	Resource/MalformedProductionShapeTests.cpp
	Resource/ProductionHierarchyCycleQualificationTests.cpp
	Resource/OptionalFallbackPlanningTests.cpp
	Utilities/ProcessCaptureLifecycleTests.cpp
	Renderer/RetirementSignalTests.cpp
	Renderer/DeformationTraversalFailureTests.cpp
	Renderer/SettingsPersistenceFailureTests.cpp
	Renderer/CompositePipelineRetirementTests.cpp
	Renderer/TextureUploadFailureOwnershipTests.cpp
	Renderer/DiscardedPrimaryRecoveryTests.cpp
	Navigation/NavigationOwnershipBoundsTests.cpp
	Physics/TerrainShapeRetirementTests.cpp
	Scene/PlanningNumericBoundsTests.cpp
	Terrain/CandidateRetentionRollbackTests.cpp
	Core/LoggerLifecycleTests.cpp
	Profiling/JournalAllocationBoundsTests.cpp
	Profiling/JournalEvidenceRoundTripTests.cpp
	Core/FrameWorkloadProfilingPublicationTests.cpp)
# Windows tests call the exact production fatal-dialog conversion through a
# synchronous borrowed sink; they own hidden windows and never open a modal UI.
target_sources(TerraEngine-EngineTests PRIVATE Platform/WindowTitleEncodingTests.cpp)
if(WIN32)
	set_property(SOURCE "${CMAKE_SOURCE_DIR}/Engine/Window/WindowSystem.cpp"
		TARGET_DIRECTORY TerraEngine-Engine APPEND PROPERTY COMPILE_DEFINITIONS
		TERRAENGINE_WINDOW_NATIVE_TITLE_TESTS=1)
	target_link_libraries(TerraEngine-EngineTests PRIVATE user32)
	terraengine_add_correctness_slice(Engine.ReviewPortability TerraEngine-EngineTests
		Engine.WindowTitleEncoding 8)
endif()
set_property(SOURCE Renderer/DeformationTraversalFailureTests.cpp
	Renderer/CompositePipelineRetirementTests.cpp
	Renderer/TextureUploadFailureOwnershipTests.cpp
	Renderer/DiscardedPrimaryRecoveryTests.cpp APPEND PROPERTY
	INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/External/VMA/include
	${CMAKE_SOURCE_DIR}/External/volk $<TARGET_PROPERTY:Vulkan::Headers,INTERFACE_INCLUDE_DIRECTORIES>)
set_property(SOURCE Renderer/DeformationTraversalFailureTests.cpp
	Renderer/CompositePipelineRetirementTests.cpp
	Renderer/TextureUploadFailureOwnershipTests.cpp
	Renderer/DiscardedPrimaryRecoveryTests.cpp APPEND PROPERTY
	COMPILE_DEFINITIONS VK_NO_PROTOTYPES)
# These three friends inspect Impl, whose validation-only fields are compiled
# into the BUILD_TESTING Engine DLL. Match both definitions source-locally so
# offsets agree; a different layout must fail compilation rather than touch GPU.
set_property(SOURCE
	Renderer/CompositePipelineRetirementTests.cpp
	Renderer/TextureUploadFailureOwnershipTests.cpp
	Renderer/DiscardedPrimaryRecoveryTests.cpp APPEND PROPERTY
	COMPILE_DEFINITIONS TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION=1
	TERRAENGINE_RENDERER_EFFICIENCY_VALIDATION=1)
install(FILES ${CMAKE_SOURCE_DIR}/Engine/Shaders/Tests/ReviewRemediation/ActualAnimatedVertexFetch.comp.hlsl
	DESTINATION ${CMAKE_BINARY_DIR}/Build/Engine/Shaders/Tests/ReviewRemediation COMPONENT ReviewRemediation)
set(review_lifetime_cpu_filter "Resource.MalformedProductionShape,Resource.ProductionHierarchy,Resource.OptionalFallback,Utilities.ProcessCapture,Animation.Review.Ragdoll,Renderer.Review.Retirement,Renderer.Review.Traversal,Navigation.OwnershipBounds,Physics.TerrainShapeRetirement,Engine.PlanningNumericBounds,Terrain.CandidateRetention,Engine.LoggerLifecycle,Engine.JournalAllocationBounds,Renderer.Review.SettingsPersistence")
if(WIN32)
	set(review_lifetime_cpu_floor 60)
else()
	# POSIX adds one process-reaping case and lacks the Windows wait-state case.
	set(review_lifetime_cpu_floor 60)
endif()
terraengine_add_correctness_slice(Engine.ReviewLifetime TerraEngine-EngineTests
	"${review_lifetime_cpu_filter}" ${review_lifetime_cpu_floor})
# Real journal persistence stays separate from malformed-allocation cases so
# the pre-fix evidence gate cannot be confused with the repaired lifetime lane.
terraengine_add_correctness_slice(Engine.ReviewEvidence TerraEngine-EngineTests
	"Engine.JournalEvidence,Engine.WorkloadPublication" 25)
if(TERRAENGINE_ENABLE_NATIVE_REVIEW_TESTS)
	terraengine_add_correctness_slice(Engine.ReviewLifetimeNative TerraEngine-EngineTests
		"Native.ReviewSimulation.Deformation.,Native.ReviewSimulation.Traversal.,Native.ReviewSimulation.Lifecycle." 16)
	set_property(TEST Engine.ReviewLifetimeNative APPEND PROPERTY ENVIRONMENT
		TERRAENGINE_VULKAN_REVIEW_ENABLE=1
		"TERRAENGINE_REVIEW_INSTALL_ROOT=${CMAKE_BINARY_DIR}/Build")
	set_tests_properties(Engine.ReviewLifetimeNative PROPERTIES
		LABELS "Correctness;Native;GPU;OptIn" RUN_SERIAL TRUE TIMEOUT 300)
endif()
terraengine_add_correctness_slice(Engine.ResourceAsyncLifecycle TerraEngine-EngineTests Engine.ResourceAsyncLifecycle 28)
terraengine_add_correctness_slice(Engine.SceneSaveFailureSafety TerraEngine-EngineTests Scene.SaveFailureSafety 10)
terraengine_add_correctness_slice(Engine.AudioWorldCellCapture TerraEngine-EngineTests Audio.WorldCellCapture 5)
terraengine_add_correctness_slice(Engine.AudioControlContinuity TerraEngine-EngineTests Audio.ControlContinuity 12)
terraengine_add_correctness_slice(Engine.AudioPlaybackBinding TerraEngine-EngineTests Audio.PlaybackBinding 10)
terraengine_add_correctness_slice(Engine.AudioSourceSettings TerraEngine-EngineTests Audio.SourceSettings 10)
terraengine_add_correctness_slice(Engine.FrameFailureLifecycle TerraEngine-EngineTests Engine.FrameFailureLifecycle 7)
terraengine_add_correctness_slice(Engine.OwnedProcess TerraEngine-EngineTests Engine.OwnedProcess 6)

# Actual production groups and lifecycle unions retain mandatory nonzero floors.
terraengine_add_correctness_slice(Engine.SceneLoadRecovery TerraEngine-EngineTests Engine.SceneLoadRecovery 14)
terraengine_add_correctness_slice(Engine.NestedTaskSettlement TerraEngine-EngineTests Engine.NestedTaskSettlement 11)
terraengine_add_correctness_slice(Engine.ArtifactValidation TerraEngine-EngineTests Engine.ArtifactValidation 6)
terraengine_add_correctness_slice(Engine.OwnedImportExecutor TerraEngine-EngineTests Engine.OwnedImportExecutor 5)

# Keep each reproduced failure independently selectable and reject empty lanes.
# JobGraph owns its held workers even when a coordinator exception is injected;
# the process watchdog bounds a regression without blessing forced cleanup.
terraengine_add_correctness_slice(Engine.TextureRangeValidation TerraEngine-EngineTests Engine.Resource.Texture.Bounds 8)
terraengine_add_correctness_slice(Engine.TextureRgbaLayout TerraEngine-EngineTests Engine.Resource.Texture.Rgba 5)
terraengine_add_correctness_slice(Engine.JobGraphFailureSettlement TerraEngine-EngineTests Engine.JobGraph.FailureSettlement 6)
terraengine_add_correctness_slice(Engine.UIHitTesting TerraEngine-EngineTests Engine.UI.HitTesting 6)
# Lifecycle and fault cases run under their own process watchdog and floors.
terraengine_add_correctness_slice(Engine.RuntimeMemorySafety.TaskCache TerraEngine-EngineTests Engine.RuntimeMemorySafety.TaskCache 8)
terraengine_add_correctness_slice(Engine.RuntimeMemorySafety.DependencyAdmission TerraEngine-EngineTests Engine.RuntimeMemorySafety.DependencyAdmission 10)
terraengine_add_correctness_slice(Engine.RuntimeMemorySafety.Allocators.FixedPool TerraEngine-EngineTests Engine.RuntimeMemorySafety.Allocators.FixedPool 4)
terraengine_add_correctness_slice(Engine.RuntimeMemorySafety.Allocators.Alignment TerraEngine-EngineTests Engine.RuntimeMemorySafety.Allocators.Alignment 4)
terraengine_add_correctness_slice(Engine.RuntimeMemorySafety.Allocators.Overflow TerraEngine-EngineTests Engine.RuntimeMemorySafety.Allocators.Overflow 6)
terraengine_add_correctness_slice(Engine.RuntimeMemorySafety.RendererScratch TerraEngine-EngineTests Engine.RuntimeMemorySafety.RendererScratch 10)
terraengine_add_correctness_slice(Engine.RuntimeMemorySafety.EmptyFramePolicy TerraEngine-EngineTests Engine.RuntimeMemorySafety.EmptyFramePolicy 8)
# Protect unchanged-extent recovery from host retirement-reservation failures.
terraengine_add_correctness_slice(Engine.VulkanPresentationReservationRecovery TerraEngine-EngineTests Renderer.VulkanPresentationLifecycle.ReservationFailureRetriesWithoutResize 1)

# The floor counts registered cases; each image case decodes both overlay modes.
terraengine_add_correctness_slice(Engine.RenderCaptureContracts TerraEngine-EngineTests "Renderer.CaptureEncoding,Renderer.CaptureQueue,Renderer.SyntheticCapture" 49)
terraengine_add_correctness_slice(Engine.PostProcessFoundation TerraEngine-EngineTests "Renderer.PostProcess.Foundation" 52)
# Keep typed settings and rollback separate from the native image-quality runs.
terraengine_add_correctness_slice(Engine.PostProcessAAContract TerraEngine-EngineTests "Renderer.PostProcess.AA.Contract." 15)
terraengine_add_correctness_slice(Engine.IndexedGeometryContract TerraEngine-EngineTests "Renderer.IndexedGeometry." 5)
terraengine_add_correctness_slice(Engine.PostProcessHistoryContract TerraEngine-EngineTests "Renderer.PostProcess.History." 7)
terraengine_add_correctness_slice(Engine.PostProcessTemporalContract TerraEngine-EngineTests "Renderer.PostProcess.Temporal.Contract." 17)
terraengine_add_correctness_slice(Engine.PostProcessLightingContract TerraEngine-EngineTests "Renderer.PostProcess.Lighting." 6)
terraengine_add_correctness_slice(Engine.PostProcessAuthoringContract TerraEngine-EngineTests "Renderer.PostProcess.Authoring." 26)
terraengine_add_correctness_slice(Engine.PostProcessCameraAuthoringTransactions TerraEngine-EngineTests "Renderer.PostProcess.CameraAuthoring." 5)
terraengine_add_correctness_slice(Engine.PostProcessCameraContract TerraEngine-EngineTests "Renderer.PostProcess.Camera.Contract." 8)
terraengine_add_correctness_slice(Engine.PostProcessingStressContract TerraEngine-EngineTests "Renderer.PostProcess.Stress." 1)
terraengine_add_correctness_slice(Engine.GraphicsSettingsContract TerraEngine-EngineTests "Scripting.GraphicsSettings." 28)
# Counted native-owner policy plus the renderer's real physical-charge adapter.
terraengine_add_correctness_slice(Engine.ReadbackLifetime TerraEngine-EngineTests "Renderer.ReadbackLifetime,Renderer.SyntheticCapture.FakeReadback" 29)
# Observe actual producer callbacks and retained publications before extraction.
# These CPU fixtures complement the separately sealed installed replay matrix.
terraengine_add_correctness_slice(Engine.FrameStageContracts TerraEngine-EngineTests
	"Engine.RuntimeMemorySafety.RendererScratch.Production,Renderer.FramePublication.StageContract,Animation.Scheduler.Production,Animation.Scheduler.GraphCancellation,Animation.Scheduler.LifecycleRetirementRejectsSealedCallbacks,Animation.AuthorityPublication.RejectedCandidatesPreservePinnedOwners" 12)
# The root install variable is declared later in the top-level file. Use the
# maintained build-relative destination here instead of emitting an empty value.
set_property(TEST Engine.NestedTaskSettlement APPEND PROPERTY ENVIRONMENT "TERRAENGINE_LIFECYCLE_INSTALL_ROOT=${CMAKE_BINARY_DIR}/Build")

# Safety groups are enabled only once their actual source files are present.
# CONFIGURE_DEPENDS is intentionally unnecessary here: a deliberate reconfigure
# before integrated acceptance captures the completed implementation handoff.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Runtime/ContentArchiveSafetyTests.cpp")
	target_sources(TerraEngine-EngineTests PRIVATE Runtime/ContentArchiveSafetyTests.cpp)
	target_compile_definitions(TerraEngine-EngineTests PRIVATE TERRAENGINE_HAS_CONTENT_ARCHIVE_SAFETY_TESTS=1)
	terraengine_add_correctness_slice(Engine.ContentArchiveSafety TerraEngine-EngineTests Engine.ContentArchiveSafety 30)
endif()
terraengine_add_correctness_slice(Engine.AnimationCompileFailure TerraEngine-EngineTests Animation.ProgramPublisher 9)
# Select every efficiency regression, including ownership, uploads and readbacks.
terraengine_add_correctness_slice(Engine.RendererEfficiency TerraEngine-EngineTests Renderer.Efficiency 297)
