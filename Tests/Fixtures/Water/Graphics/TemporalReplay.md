`Invoke-WaterTemporalTwins.ps1` prepares the existing original turning-wake route
with byte-identical authored/script/resource inputs in two isolated project
copies. It does not create a new optical scene or a settled reference. The shared
explicit experiment product ID is separated from each real run nonce and SaveData
root. Native camera/object/body/world/event generations remain in evidence.

Preparation launches nothing; add `-Run` only in the parent-owned installed run:

```powershell
& "$tools/Invoke-WaterTemporalTwins.ps1" -InstallRoot $install `
  -OutputDirectory 'C:/Temp/WaterTwinsFresh' `
  -AdapterUuid 'f21b172413c97641902f91d1039ca7ce' `
  -StartTick 600 -MinimumRelativeWaterTick 80 -MaximumRelativeWaterTick 112 `
  -Port 43820 -Run
```

When an install copied the old fixture before the final source freeze, explicitly
provide the current source with `-ManagedFixture <WaterKinematicInteractionFixture.cs>`;
the generated projects pin the actual bytes. Use the current Water tool directory
as `$tools`. The wrapper starts one owned application at a time. Its background
watcher reads files only and never controls foreground or native processes.

The actual C# fixture accepts `TERRAENGINE_WATER_KINEMATIC_START_TICK` as canonical
decimal64..3600. An unset value preserves the original observed-tick-plus16
behavior. A pinned value requires at least64 actual provider ticks of lead at
binding; a late start fails and is never retimed. The complete original1801
kinematic targets and64-tick admission horizon remain unchanged. The terminal
records requestedPinnedStartTick, firstObservedProviderTick, startProviderTick and
startTickPolicy independently from actual application/contact/visual grades.

The twin wrapper requests MSAA4, Temporal half-resolution and VRS off through the
existing typed facade, waits for Applied, and then runs the real provider route.
It sets the existing current-only selector explicitly false/true for the two
hosts, with native event coverage enabled. The file watcher arms an exact
actual-view permit just before Water tick680, for the fixed680..712 window. It
does not require a current wake input, so current0/prior1 and explicit elision
frames remain eligible. It never moves the window to hide a missed tick.

Actual native draw/event timing is still checked. A deterministic start removes
the variable startup offset; it cannot turn different native event sets into the
same event. Current-only rendering can lack a normal history mask. Its completed
color, complete current submitted event set, camera/settings/Water phase and actual
jitter must match; no reference mask is fabricated.

Offline analysis never launches an app:

```powershell
& "$tools/Invoke-WaterTemporalReplay.ps1" `
  -CandidateLaneRoot 'C:/Temp/WaterTwinsFresh/Candidate/ExportedRuntime' `
  -CurrentOnlyLaneRoot 'C:/Temp/WaterTwinsFresh/CurrentOnly/ExportedRuntime' `
  -SettledLaneRoot 'C:/Temp/IndependentSettled/ExportedRuntime' `
  -EventKind Wake -SourceId 'e3000000000000000000000000000002' `
  -OutputDirectory 'C:/Temp/WaterTwinsAnalysisFresh'
```

Omit SettledLaneRoot to collect real subsets while keeping recovery Unverified.
`candidate.json`, `current-only.json` and optional `settled.json` retain exact
receipt/artifact joins. `sequence.json` distinguishes camera-phase overlaps from
exact event pairs. `recovery.json` requires actual selected-event native masks,
three accepted-predecessor-linked captures and a positive independent settled
reference. It tests each revealed pixel, with relative luminance error at most
10% within three accepted views. Settled luminance must be positive without an
epsilon. Missing data stays Unverified; malformed scope/hash/mask bits fail.

Capsule mask bits0..3 are current physical sample lanes; bits4..7 are accepted
prior geometry reprojected into the current camera/depth. The tool validates
normalization, all1x/4x lanes and the real jittered2x2 output footprint. It never
averages masks or substitutes sample-zero motion for coverage. After an event
retires, only a completed exhaustive native enumeration can prove its draw
elision; a missing row does not create a zero mask. Truncated first-eight
selection does not establish exhaustive scene absence.

Set `TERRAENGINE_WATER_EVENT_COVERAGE_EXHAUSTIVE=1` alongside
`TERRAENGINE_WATER_EVENT_COVERAGE=1` when an optical comparison needs every
live capsule. The Testing observer captures up to 32 events within its
existing pixel-storage budget. The `AllNativeEventKeys` receipt requires a
complete capture, and an oversized frame produces no such receipt.

The fixed-camera scorer carries the first revealed region across the next two
accepted fixed-camera views. For a moving camera, `WaterMovingAnchorOptical.py`
uses the carried geometry rerasterized against each exact HDR capture's camera
and depth. It requires three accepted recovery frames and nine settled views.
Pass `--camera-route Fixed` for an anchored replay whose three recovery poses
are identical. Each settled view still has to match its recovery jitter.

The Testing-only coast lane accepts
`TERRAENGINE_WATER_TEMPORAL_CREST_TARGET=<body UUID>,<signed ordinal>,<alongshore>,<minimum>,<maximum>`
in place of `TERRAENGINE_WATER_TEMPORAL_ANCHOR_SOURCE_ID`. The three coordinates
are metres relative to the prepared field anchor. The declared Swell 0 section
requires a single enabled swell, no wind components, and an original accepted
spill whose indexed triangles fit the selected interval and ordinal. The
carrier uses those original buffers. Current and settled spill masks cover every
native spill in their respective frames so the scorer can exclude competing
geometry. The normal combined Water coverage selected with
`TERRAENGINE_WATER_NORMAL_HISTORY_COVERAGE=1` remains a separate surface subset.
This capture supplements the final live-crest contrast and optical checks, which
still require their own completed evidence.

For an independently timed live control, keep the declared crest target and
enable `TERRAENGINE_WATER_CREST_LIVE_COVERAGE=1` with the ordinary frame-sequence
permit. Disable EndBurst for that run. The live mask carries the exact current
source triangles and is only emitted when they exhaust the native spill
inventory at that frame. Its receipt pairs with the normal HDR recording and
fence by frame, phase, view and recording ID.

Wake/Splash and Pour/PourSplash use the actual Contact/Stream capsule domains.
Surface foam and spill crests are outside that domain. The existing kinematic
scene contains physics and Water owners but no high-contrast opaque receiver;
these tools do not claim that omitted final optical fixture or all four transient
scenarios were accepted.

Run the offline contract/adversarial checks with:

```powershell
& "$tools/Test-WaterTemporalReplay.ps1"
```

Those synthetic receipts exercise rejection and numerical rules; they are not
installed GPU evidence. Parent compilation, installation and native acceptance
remain separate.


The parent-owned fixed-camera twin runner supports a separate late window in the
same normal exported process. Defaults remain16 active images and no late images.
Native limits are16 per permit and64 accepted images per process; larger requested
cohorts are split into monotonically numbered permits, replaced only after every
real completed image of the preceding permit has arrived. This broader example
uses48 active and16 late images, with no relaxed event/jitter matching:

```powershell
& "$tools/Invoke-WaterTemporalTwins.ps1" -InstallRoot $install `
 -OutputDirectory $freshRoot -AdapterUuid $adapter -StartTick 600 `
 -CaptureCount 48 -MinimumRelativeWaterTick 80 -MaximumRelativeWaterTick 200 `
 -SettledCaptureCount 16 -SettledMinimumRelativeWaterTick 1864 `
 -SettledMaximumRelativeWaterTick 1896 -Run
```

The explicit native opt-in and existing owned-host prerequisites still apply.
The managed route ends at relative tick1800. With late captures requested, its
same owned world remains running after the create-once controller terminal;
only genuine submitted/fenced late-window color receipts end that additional
wait. No provider tick is synthesized and no scene/settings request is changed.
Failure or incomplete watcher receipts fail the wrapper before reference success.
The two child monitors invoke an absolute script path inside their job, and must
publish checked readiness before either native host is launched.

Use the Candidate lane itself as the later same-mode settled source:

```powershell
& "$tools/Invoke-WaterTemporalReplay.ps1" -CandidateLaneRoot $candidateLane `
 -CurrentOnlyLaneRoot $referenceLane -SettledLaneRoot $candidateLane `
 -SettledMinimumWaterTick 2464 -EventKind Wake `
 -SourceId e3000000000000000000000000000002 -OutputDirectory $freshAnalysis
```

Candidate/current-only pairs retain exact full event-set, Water phase and raster
jitter equality. A later settled reference instead requires identical pinned
authored input closure, actual camera/mode/extents/transfer/jitter, the unchanged
physical view/settings lifetime, a later actual Water tick, completed exhaustive
selected-event elision and native contact absence. Three distinct late images
must have exactly stationary decoded luminance in the tested revealed ROI; the
reported maximum variation exposes this deliberately strict sufficient rest
condition. Transient tessellation equality is not required. A later image alone,
a controller terminal alone or an arbitrary quiet-looking screenshot establishes
none of those claims. Missing comparability/rest proof remains Unverified.
