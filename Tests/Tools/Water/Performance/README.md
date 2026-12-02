# Water paired performance lane

This Testing-only lane reuses ordinary normal exports and original authored scenes. Import and New-WaterPerformanceRunPlan launch nothing. Invoke-WaterPerformanceReplay or explicit Invoke-WaterAcceptance -Lane Performance owns real application runs. Reference acceptance remains Unverified unless independent native residency/warmup, display, CPU/GPU stage and resource-elision gates qualify. Parent performs integrated build/install and actual displayed runs.

## Build/install and focused checks

From the repository developer shell, the parent installs the matching Testing build using the workflow in Docs/Testing.md:

```powershell
cmake --build --preset Testing --target install --parallel 2
pwsh -NoProfile -File Tests/Tools/Water/Performance/Test-WaterPerformanceReadiness.ps1
pwsh -NoProfile -File Tests/Tools/Water/Performance/Test-PresentMonOffline.ps1
python Tests/Tools/Water/Performance/test_presentmon_display.py
```

Worker-local checks parse and test mocks only. They do not replace install, normal export/bootstrap, foreground, actual GPU/display or final acceptance. CMake's existing recursive Testing utility install includes this folder and the fixture Performance manifest.

## Frozen default workloads and commands

Tests/Fixtures/Water/Performance/benchmark-manifest.json pins the unchanged Pool Plunge pair and the authored CoastWave shore-oblique-breakers pair. The coastal siblings use the same depth, wind, swell, optics and camera. Only Water enablement changes. The original calm, windy and normal-incidence routes remain separate controls. Native visual acceptance of crest transformation and foam requires its own evidence.

First obtain genuinely imported prepared Pool/CoastWave plans with the maintained WaterPoolReplay/WaterCoastReplay helpers. Existing original projects can be reused only if exact scene pins and actual cooked closure still match. Empty scripts and matching installed AOT references are copied to private export workspaces. Every package file is pinned before all12 independent boots, alternating On/Off, Off/On, On/Off independently for Pool and Coast. Only authored WaterBody.active/name differs within each pair. Output1920x1080, native resolution, AA Off and VRS Off must be observed; no hidden quality override is applied.

```powershell
$install = (Resolve-Path out/build/Testing/Build).Path
$runner = Join-Path $install 'Tests/Tools/Water/Invoke-WaterAcceptance.ps1'
$pool = '<completed-original-pool>/pool-plan.json'
$coast = '<completed-original-coast-wave>/coast-wave-plan.json'
$poolSha = (Get-FileHash $pool -Algorithm SHA256).Hash.ToLowerInvariant()
$coastSha = (Get-FileHash $coast -Algorithm SHA256).Hash.ToLowerInvariant()
$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE = '1'
pwsh -NoProfile -File $runner -InstallRoot $install -Lane Performance `
 -OutputDirectory '<fresh-owned-output>' -AdapterUuid '<exact-native-device-uuid>' `
 -PerformancePoolPlan $pool -PerformancePoolPlanSha256 $poolSha `
 -PerformanceCoastPlan $coast -PerformanceCoastPlanSha256 $coastSha `
 -PerformancePresentMon '<pinned>/PresentMon-2.4.1-x64.exe' `
 -PerformancePresentMonSha256 d74183e7ae630f72cd3690be0373ecbfdc6cbb86578148aab8fa2a7166068f34 `
 -PerformancePython '<existing-python.exe>'
```

Omit all three recorder/interpreter arguments for raw-only support. For offline planning import WaterPerformanceReplay.psm1 and call New-WaterPerformanceRunPlan with the corresponding InstallRoot/WaterToolRoot/OutputDirectory/AdapterUuid and pinned prepared-plan arguments. Optional FixtureRoot may point at repository Tests/Fixtures/Water before install; this is source-input validation, not installed acceptance. Review/freeze the returned plan SHA before invoking it. Re-prepare after install/helper/source drift. Use fresh PowerShell to avoid cached module/Add-Type state.

## Native completed readiness/warmup protocol: parent integration seam

The test consumer reads `water-performance-frame-completed` schema version 1 rows from the owned player's native trace. The Testing build emits these rows after a successful wait on the exact submitted fence. The consumer requires an observed completed-ready anchor and a later same-scope completed-present frame at least 30 seconds after that anchor's completion. A busy row or a change to the lifetime, request epoch, or `residencyReadySinceNs` resets the cohort. A run with missing rows retains its raw trace and receives an Unverified grade.

The official recorder captures raw QPC timestamps. The offline scorer associates actual native present-call brackets with the independently observed display window and joins completed GPU queries by their recorded query owner. It also reports a scoped WaterPass resource ledger. Other Water modules and cached target generations need independent ownership evidence before full resource elision can qualify.

Required fields:

- Correlation: actual runNonce/runId/bootId, startupScenePath (exact Scenes/... or Assets/Scenes/...), frame, sceneGeneration, renderer/backend/view/settingsRevision/sourceTarget/presentationTarget/resourceRequestEpoch.
- A dry view can render directly into the swapchain. A zero sourceTarget is accepted only when the actual recorded framebuffer identifies that route and its rasterTarget equals the active presentationTarget.
- Queue/fence proof: submitSerial/completionSerial (positive and completed >= submitted), queuePresentResult0, actual monotonicPresentNs and monotonicCompletionNs. These are native monotonic integer clocks, never stdout/host-loop arrival times. residencyReadySinceNs must reset on any ownership/readiness change.
- Actual native configuration: width1920/height1080, outputKind2 MainRuntimeView, aaMode0/upscalingMode0/opaqueRateAttachmentfalse; waterEnabled matches the variant, waterRecorded true and waterTriangles positive for enabled, false/zero for disabled.
- Ready predicates: resourcesQualified/expectedAssetSetQualified/pipelinesQualified true; pendingAssetRequests, physicalAssetTasks, pendingGpuUploads, pendingPipelines zero; positive expectedDrawCount equal actualPreparedDrawCount. An empty/omitted draw workload cannot qualify.

Exact producer locations for parent integration:

1. Copy actual CPU readiness after scene commit/frame sealing, using ResourceManager::GetRequestDiagnostics and its immutable residency/scene dependency snapshots. Zero pending requests alone is insufficient: qualify the exact expected visible/dependency set and retain its content/scene generations.
2. During ordinary protected Vulkan candidate preparation, qualify actual mesh/material/shader/pipeline owners for that sealed view; count logical visible renderer items before omission and after successful preparation in the same domain, not Vulkan calls that batching changes. Retain this proof with the accepted command owner.
3. Join the normal runtime-present callback in VulkanFrameSubmission.cpp (queue acceptance only) to the same frame's actual successful submit/fence completion path. VulkanPostProcessTargets' water-completed and VulkanGpuDiagnostics' completed timestamps illustrate retained completion ownership; dry frames require the general frame fence, not absence of a Water ledger.
4. Emit only after both actual accepted present and matching graphics completion are known. Reset native continuous readiness on dependency invalidation, readiness loss or lifetime changes. Routine per-frame dynamic Water uploads consumed by the matched completed command are not pending startup residency work. Do not echo an expected environment scene/digest as observed loaded-scene proof.

Do not acquire ResourceManager/cache locks from inside a device/stats/fence lock. Copy CPU facts at the declared protected frame boundary; completion reads only the retained immutable copy. No worker/ECS mutation, per-frame allocation survey or extra frame wait is needed. Scene dependency preparation can use the existing task system; protected admission/publication stays with its current owner. The native frame-fence proof is distinct from actual display completion, which the optional recorder separately observes.

## Display and remaining evidence

The optional pinned official PresentMon2.4.1 uses explicit v2 metrics/frame type/ETW status, a unique owned-PID session,62s recording and exact central60000ms by actual display coverage. The [official v2.4.1 docs](https://github.com/GameTechDev/PresentMon/blob/v2.4.1/README-ConsoleApplication.md) define DisplayedTime in milliseconds; it is not CPU FrameTime. Unknown headers, dropped/NA/unassigned/generated frames, gaps, changed PID/swapchain/configuration, ETW loss and shortened coverage fail closed. Legacy FrameView without positive loss counters remains unqualified. No elevation or dropped-frame filtering is requested. Missing CSV produces no display measurement, even if the recorder exits0.

The runner requests Testing reference uncapped/immediate and requires the later exact native1920x1080 immediate receipt. Foreground/extent readiness failures do not stop raw owned-PID collection but prevent reference/pair qualification. Only the recorder process/session created here is cleaned up; mocks do not leave command overrides installed. Per-pair displayed p95 deltas and the median of all3 pairs remain provisional and require native completed warmup, matching configuration and clean lifecycle. Pool1ms/Coast3ms are targets, not automatic acceptance.

No CPU command cost, all-stage GPU cost, physical sparse bytes or dry resource elision is inferred. The native water-surface-chain aggregate excludes later motion/history and preceding Hi-Z. Existing real short recorder trials currently produce no CSV; no displayed performance claim follows. Parent must complete installed/displayed checks and run a single graphify update after integrating all workers.
