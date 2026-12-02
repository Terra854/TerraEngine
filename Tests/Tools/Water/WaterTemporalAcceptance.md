# Same-event temporal Water validation

These are opt-in derived validation scenes, not completed optical acceptance.
Keep exactly one parent-owned GPU host on the selected adapter during capture.
The ordinary import editor closes before export and the normal exported player.
No tool here edits the installed tree or advances the provider clock manually.

`temporal-high-contrast.json` pins close fixed cameras and nonzero dark Water
appearance against real contact capsules. The original source dynamics, contact
radius/intensity, Water boundaries, source serialization and prescribed wake
route remain unchanged. Each copied scene retains exact before bytes, before and
after hashes, recipe hash and an explicit field-delta record. Both canonical and
parent-relative camera poses are updated together. These authored controls do
not prove that a GPU effect is visible or that a region has been revealed.

Run only after the parent installs the matching Testing build and wires
`WaterTemporalBoundaryTickSelected` into its existing protected capture gate.
The optional late interval preserves existing single-interval defaults. The
native helper limits each pass to64 completed HDR pairs; normal image permits
independently allow16 per permit and64 total per process. Counts/windows must
leave enough actual accepted frames in both phases; an undersampled window
fails rather than retiming an event or manufacturing a predecessor.

For the original slow Dynamic Splash, an example parent command is:

```powershell
$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1'
$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_PAIR='1'
$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_START_TICK='125'
$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_END_TICK='165'
$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_START_TICK='800'
$env:TERRAENGINE_WATER_TEMPORAL_BOUNDARY_LATE_END_TICK='822'
& "$tools/Invoke-WaterDynamicTemporalTwins.ps1" -InstallRoot $install `
 -OutputDirectory $freshSplash -AdapterUuid $adapter `
 -FixtureRoot "$repo/Tests/Fixtures/Water/Interaction" `
 -ManagedFixture "$repo/Tests/Fixtures/Water/Interaction/WaterKinematicInteractionFixture.cs" `
 -HighContrastLocal -CandidateOnly -MinimumWaterTick 125 -MaximumWaterTick 165 `
 -CaptureCount 16 -SettledCaptureCount 8 -SettledMinimumWaterTick 800 `
 -SettledMaximumWaterTick 822 -Run
```

The source starts from its real authored initial dynamics. There is no invented
managed start ACK or forced delay. A fast-dive selection uses the same original
camera recipe but needs its own actual native crossing tick window. Missing
Temporal readiness, event visibility or coverage stays Unverified.

For the actual managed Pour Start/Flow/Stop route, use the same enable flags with
primary20–60 and late300–322, then:

```powershell
& "$tools/Invoke-WaterPourTemporalReplay.ps1" -InstallRoot $install `
 -OutputDirectory $freshPour -AdapterUuid $adapter `
 -FixtureRoot "$repo/Tests/Fixtures/Water/Pour" -Run
```

The actual Source authoring ACK is separate from emission/contact/fence proof.
This single boot compares real same-command Stream inputs and keeps that same
owned world alive after the control terminal until real late captures finish.
The existing source script and all public authoring operations are reused.
Profile sidecar import normalization is accepted only by the exact captured
before bytes/UUID/importer/path/settings, real source FILETIME, source byte hash,
cooked profile semantic equality, and unchanged shared validation of every other
input. Original failed preparation evidence is retained.

Wake supports `Invoke-WaterTemporalTwins.ps1 -HighContrastLocal -CandidateOnly`.
Its close camera targets the original route at relative tick80. For example use
pinned start600, primary680–700, late2464–2480 and request8 active/8 late images.
The same-command branch avoids asserting that independent boots reproduce exact
Contact sequences. The native gate does not rewrite events or selection order.

After a completed lane, analyze without launching an application:

```powershell
& "$tools/Invoke-WaterTemporalBoundaryReplay.ps1" -LaneRoot $lane `
 -EventKind Splash -SourceId e3000000000000000000000000000002 `
 -SettledMinimumWaterTick 800 -OutputDirectory $freshAnalysis
```

Use `Pour` / `d6000000000000000000000000000003` /300 for the Pour lane, or
`Wake` / `e3000000000000000000000000000002` /2464 for the wake lane.
The report validates native HDR16/32 bytes, unique consumed color/view/Water
recording, real completion and exact per-event masks. HDR/color fence counters
have different owners and are never numerically aliased. Normal accepted prior
history is reported separately from per-pixel reuse. Identical HDR pairs or zero
vacated masks cannot establish recovery.

A recovery subset requires positive actual prior-only output pixels, three
accepted predecessor-linked normal HDR pairs in one exact view/lifetime and
fixed camera, real selected-event mask/elision, a later same-mode authored/camera/
jitter baseline, native contact absence and three distinct locally stationary
HDR observations. Settled luminance must be strictly positive; no epsilon is
inserted. Error is measured against that real baseline at the10% criterion.
The result remains an HDR/fixed-camera subset: composited display, carried moving
camera regions, broader event cohorts and absent optical contrast are separate.

Crest remains Unverified: whole-surface normal history and projected phase tags
cannot stand in for a unique conserved crest mask. Both retained source geometry
owners, actual ordinal and closed ROI exclusion of other crests/body/boundaries
are still required. No tool labels foam or a generic surface mask as that proof.

Offline checks (no native host):

```powershell
& "$tools/Test-WaterTemporalReplay.ps1"
& "$tools/Test-WaterTemporalCaptureWatch.ps1"
```

Synthetic receipts exercise rejection and numerical rules only. Parent native
launches, installation, quality assessment and final acceptance remain required.

## Permit-aligned recorded-end retry

The definitive Pour retry uses the installed Testing-only recorded-end opt-in:

```powershell
$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1'
& "$tools/Invoke-WaterPourTemporalReplay.ps1" -InstallRoot $install `
 -OutputDirectory $freshPour -AdapterUuid $adapter `
 -FixtureRoot "$repo/Tests/Fixtures/Water/Pour" -EndBurst `
 -MinimumWaterTick 80 -MaximumWaterTick 220 -CaptureCount 16 `
 -SettledMinimumWaterTick 300 -SettledMaximumWaterTick 360 `
 -SettledCaptureCount 24 -Run
& "$tools/Invoke-WaterTemporalBoundaryReplay.ps1" `
 -LaneRoot "$freshPour/ExportedRuntime" -EventKind Pour `
 -SourceId d6000000000000000000000000000003 -SettledMinimumWaterTick 300 `
 -SettledReplicatesPerPhase 3 -OutputDirectory $freshAnalysis
```

`-EndBurst` also opts into frame-sequence mode. It scopes/restores these controls:
`TERRAENGINE_WATER_TEMPORAL_BOUNDARY_PAIR`, `_FRAME_SEQUENCE`, `_END_BURST`,
`_START_TICK`, `_END_TICK`, `_LATE_START_TICK`, `_LATE_END_TICK` (the latter six
use the common `TERRAENGINE_WATER_TEMPORAL_BOUNDARY` prefix).
The runner does not change graphics settings, provider cadence or source physics.
Prepare-only mode launches nothing and changes none of these process controls.

The broad primary window is only a safety bound. A permit is selected without
consuming its ordinal. HDR and diagnostic color wait for the exact recorded
normal Water-history packet to have zero current effect draws and positive
accepted-prior effect draws. The latch retains that exact immutable permit and
settings revision, then captures successive eligible render frames, including
repeated Water ticks. Late captures use the real same-camera interval independently.
A missing pair prevents only the diagnostic permit readback from consuming quota;
the ordinary rendered output proceeds. Only the existing successful-submit
callback accepts the ordinal. Abandoned/failed commands never become evidence.

This fixes two measurement hazards without changing visual behavior: per-Water-
tick HDR deduplication could omit an actual accepted intermediate frame, and an
early capture window could spend every image before the last source geometry
left. The helper is private, bounded by the existing native per-slot/64-pair
allocation and64 accepted permit limit. Missing GPU readiness can still produce
Unverified results; no sleeps or view/time freezes manufacture a frame chain.
Actual mode markers must appear in completed native HDR receipts; an old binary
ignoring the environment cannot silently qualify the new lane.

The optional scorer mode requires three distinct same-camera/mode/**same-jitter**
late observations for each candidate phase. It retains exact zero-variation rest
checking and the10% recovery threshold. It does not mistake numerical differences
between different sampling phases for moving Water. The legacy default rest
behavior remains unchanged when the new argument is omitted.24 late images aim
for three eight-phase cycles; the scorer still checks actual frame/phase receipts
and refuses missing replicas.

This normal export uses owned files/MCP import, command recording and actual GPU
readbacks. It needs no mouse, screenshot, focus event or unlocked desktop. It
still needs a functioning selected Vulkan adapter/presentation path; desktop-
locked availability is proven only by the actual native receipts, never inferred.
