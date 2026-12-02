# Water acceptance fixtures and evidence

[The acceptance manifest](../../Fixtures/Water/acceptance-manifest.json) defines fixture IDs, native qualification inputs and the evidence format. The Testing install includes the original Early Renderer Probe project and the installed foundation runner. The manifest expresses acceptance requirements. A run's summary records the observations collected and leaves missing native proof **Unverified**.

Use disposable projects and fresh evidence under `out/validation/water/`. Test utilities and authored fixtures belong under `Tests/` and must be installed only in Testing. Water uses authored waterlines: pours cause contact disturbances and trailing stream impacts, then settle to the configured level. They do not accumulate a fill volume. Use original pool/coastal geometry and resources; keep third-party demo content out of these fixtures.

## Existing prerequisites and baseline commands

Run from the repository root in an x64 Visual Studio developer shell with PowerShell 7.4 or newer, an unlocked Windows desktop and the supported Vulkan device active.

```powershell
cmake --preset Testing
cmake --build out/build/Testing --config RelWithDebInfo --target install
$install = (Resolve-Path out/build/Testing/Build).Path
$baseline = Join-Path (Get-Location) ('out/validation/water/baseline-' + (Get-Date -Format yyyyMMdd-HHmmss))
pwsh -File Tests/Tools/PostProcessing/TestInstalledGraphicsSettings.ps1 -InstallRoot $install -OutputDirectory "$baseline/settings"
pwsh -File Tests/Tools/ShaderAuthoring/TestInstalledMeshMsaaPicking.ps1 -InstallRoot $install -WorkRoot "$baseline/picking" -IncludePostProcessModes
```

These existing scripts target installed binaries and disposable projects. The picking helper currently uses repository-relative source fixtures, so keep the repository root as the working directory. Do not describe these pre-water graphics checks as Water acceptance. Preserve their logs, actual export result, driver/device capability facts and capture hashes; the baseline evidence owner records `out/validation/water/baseline/summary.json`. Ordinary exported behavior must also be inspected with production defaults; an explicitly requested validation-layer inspection is separately attributed.

Run the registered CPU foundation tests with:

```powershell
ctest --test-dir out/build/Testing -C RelWithDebInfo -L '^Water$' --no-tests=error --output-on-failure
```

Final integration runs the complete Testing preset and the normal RelWithDebInfo editor install. Normal installs contain production Water resources and exclude validation fixtures.

## Explicit native opt-in and adapter choice

For the foundation runner, read the desired adapter's `deviceUUID` from `vulkaninfo --summary` and remove the hyphens. The Testing device selector verifies the UUID against the same suitability checks used by the normal renderer. Pure manifest and CPU contract validation requires no desktop or GPU opt-in.

```powershell
$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE = '1'
$deviceUuid = '<32 hexadecimal digits from the selected deviceUUID>'
$run = Join-Path (Get-Location) ('out/validation/water/foundation-' + (Get-Date -Format yyyyMMdd-HHmmss))
& "$install/Tests/Tools/Water/Invoke-WaterAcceptance.ps1" -InstallRoot $install `
	-OutputDirectory $run -Lane Foundation -AdapterUuid $deviceUuid
```

The runner makes disposable copies of its source project and captures the installed editor and ordinary export separately. It records the selected Vulkan UUID, completed native Water frames, ordinary runtime presentation and color readback, decoded Scene View RGB differences, and typed 4× MSAA picking. The combined probe uses Python 3 to correlate the observed coarse opaque and fine Water fragment rates and valid sample-zero Water motion with the same accepted frame in Game View and the packaged launcher. The retirement probe checks both release orders for an old frame held by the editor descriptor and by a native readback through offscreen resize. Inspect `summary.json` and the per-probe evidence directories for the result of each check.

The Pool lane opens the original plunge pool, records the authored component and exact composited Scene View captures, and exports enabled and disabled variants through the ordinary launcher. It records each supporting observation separately. A completed color capture alone leaves stillness, underwater exits, and disturbance behavior Unverified.

```powershell
$run = Join-Path (Get-Location) ('out/validation/water/pool-' + (Get-Date -Format yyyyMMdd-HHmmss))
& "$install/Tests/Tools/Water/Invoke-WaterAcceptance.ps1" -InstallRoot $install `
	-OutputDirectory $run -Lane Pool -PoolFixture pool-plunge -AdapterUuid $deviceUuid
```

To replay one real editor-preview impulse and the 4× underwater-only resolve, use fresh output directories and a free local port. The preview correlates the request and sampled Water tick with completed native frames. The underwater test looks downward inside the authored Pool and requires an exact UI and readback join with zero surface draws.

```powershell
& "$install/Tests/Tools/Water/Invoke-WaterAcceptance.ps1" -InstallRoot $install `
	-OutputDirectory "$run-preview" -Lane PoolPreview -PoolFixture pool-plunge -AdapterUuid $deviceUuid
& "$install/Tests/Tools/Water/Test-WaterVolumeOnly4x.ps1" -InstallRoot $install `
	-OutputDirectory "$run-volume-4x" -AdapterUuid $deviceUuid
```

The mixed-coverage probe reads the physical HDR, depth, and identity samples and their resolves from the same accepted command. It checks that the final HDR is within one format ULP of the sample average, and that final depth and identity match sample zero. A qualified pixel needs Water and opaque owners plus measurable HDR and depth contrast. Its original candidate pixels target the reference 711 × 303 Scene View. If the actual extent differs, provide a matching candidate object with `extent` and `pixels` in `TERRAENGINE_WATER_EDGE_PIXELS`.

Run the combined perspective camera probe with PowerShell and Python 3 available. The runner collects actual ordinary Game View and packaged runtime output, managed graphics receipts, and separate opaque and Water rate histograms.

```powershell
& "$install/Tests/Tools/Water/Invoke-WaterCombinedProbe.ps1" -InstallRoot $install `
	-OutputDirectory "$run-combined" -AdapterUuid $deviceUuid
```

The editor uses a fixed 640 × 360 test extent inside the ordinary Game View. The package uses its own native output extent. The joined evidence is in `combined-rate-proof.json`.

The runner enumerates actual devices and records UUID, vendor/device IDs, device type, Vulkan API/driver versions and OS build before launch. A selected-device mismatch must fail admission rather than silently use another device. Qualify the actual view's target formats/usages, mesh/compute features, sample counts, motion resources and supported fragment-rate/sample pairs. A marketing name, settings receipt or CPU support flag cannot prove native execution.

The reference laptop is an Intel Core i9-14900HX, NVIDIA GeForce RTX 4080 Laptop GPU and 32 GiB memory. Driver 595.97 is a planning observation; record the actual driver rather than asserting that version is installed. Preserve an unsupported or missing-evidence result from the first device. A required row still lacking native proof must be exercised on an explicitly selected qualifying second device, with its own adapter identity and evidence; never overwrite the first outcome or reduce the requested matrix.

## Frozen fixture inventory

The manifest owns stable IDs, not paths to scenes that already exist. Later fixture authors register actual scene, pose, event, ROI and quality hashes before capture. Any change to scored inputs requires a new revision and new evidence. `group` is an acceptance lane family, not an implemented command enum.

| Family | Fixture IDs |
| --- | --- |
| Foundation | `native-export-aa-off`, `scene-msaa4-foreground-picking`, `camera-msaa4-temporal-vrs`, `no-water-elision`, `independent-retirement` |
| Pool | `pool-plunge`, `pool-swimming`, `pool-concave-cutout`, `pool-underwater-exits`, `pool-still-reflection` |
| Coast | `lake-island`, `river-curved`, `ocean-horizon-exclusion`, `swell-deep-dispersion`, `shore-oblique-breakers` |
| Graphics | `scene-aa-route-picks`, `camera-graphics-matrix`, `graphics-managed-precedence` |
| Replay | `temporal-crest`, `temporal-wake`, `temporal-pour`, `temporal-splash`, `temporal-reset` |
| Interaction | `samples-calm-choppy`, `float-drift`, `wake-turn-stop`, `dive-slow-fast` |
| Pour | `pour-five-marks`, `pour-dry-blocked-disabled` |
| Lifecycle | `threaded-lifecycle` |
| Performance | `pool-performance-route`, `coast-performance-route` |

The three early native probes are required before wider scene work: real exported AA Off output with water-demand staging; Scene View native four-sample foreground/water picking; and an actually qualified four-sample camera with temporal reconstruction and VRS. The dry control proves unchanged dry output and zero Water passes/targets. Independent retirement proves completion of native submissions and editor/readback borrowing across resize, changes and close. An opaque-only Hi-Z seed must remain separate from final water-visible depth. Average final coverage color; retain coherent ordered sample-zero depth, identity and motion. Do not average motion, substitute inferred depth or let spray/foam/streams acquire water selection identities.

Pool fixtures cover both 2 x 3 m and 25 x 10 m sizes, a concave footprint with dry hole, underwater surface/side/bottom exits, a still surface and a reflected disturbance. Coast fixtures cover lake islands, varying river width/elevation, horizon coverage/exclusions, overlapping-body priority, independent wind/swell, deep dispersion and tracked shallow spilling crests. Gameplay covers exact primary/secondary physics substeps, opt-in forces, dry-force exclusion, calm/choppy query parity, drift, turning wake, fast swept dives and continuous skimming. Sources cover moving/tipped outlets, five wet hit marks, blockers, misses, disabled receivers and source retirement. Do not replace real interaction events in the final replay with synthetic velocity/mask textures.

The usability run requires five first-time authors and at least four successful visible plunge-pool fits/saves within 120 seconds. Preserve anonymized participant timings and saved-project evidence. CPU automation cannot substitute for that observation.

## Graphics and image rules

Run all 24 requested tuples independently on **each** of Editor Game View and the normal exported standalone camera: six AA choices (`Off`, `FXAA`, `SMAA`, `CMAA2`, `MSAA4`, `TAA`) x upscaling (`Off`, `Temporal`) x VRS (Off, On). Keep Scene View independent and exercise every AA mode it actually advertises, with one 30-second above/below route and an exact 20-point foreground/water selection sweep per mode. Use the production mesh route; diagnostic or dedicated offscreen output cannot masquerade as normal camera presentation.

Temporal upscaling uses half the output width/height, each floored and clamped to at least one pixel. TAA plus reconstruction has one temporal accumulation. Spatial filters run after reconstruction at output extent. Evidence must identify actual filter/resolve execution, extent, samples and effective settings from the same completed frame. A spatial filter additionally needs a same-pose/history/tick AA Off pair with at least one qualifying edge changing by one quantized output code, holding optics/tone/exposure and other settings fixed.

A supported VRS On row requires actual coarse-shaded fragments on eligible scene geometry: `observedEligibleFragments > 0` and `observedCoarseFragments > 0`, joined to the exact accepted frame and native witness artifact. Rate tiles and requested flags are insufficient. Sensitive water boundaries, motion, HUD and other declared fine work use 1 x 1; record sensitive-region observations separately. A legitimately unsupported row needs the exact native capability/request reason and a correlated usable retained or qualified fallback image. Missing either proof is Unverified.

For crest, wake, pour and splash, predeclare nonzero-luminance ROIs and eroded visibility masks. Record actual current and reprojected previous transient coverage. Grade every scored revealed pixel against a matching current-only reference and require its difference from the same-mode settled luminance to be at most 10% within three frames after vacating. Do not average away failing pixels or select a favorable crop after capture. References share the exact phase, pose, extent, settings and event owners. After a cut or odd-sized resize, compare the first resolved frame to a fresh reference at that same phase/pose; maximum normalized linear BT.709 luminance difference is at most 1/255. Fixed and moving cameras are both required.

Stillness is a 30-second observation within 1 mm of the authored level and zero ambient ripple/foam events. Predeclare a positive `settlingTimeSeconds` in each disturbance fixture before measurement; missing settling metadata is Unverified. Surface parity uses at least 95 of 100 aligned calm samples and 95 of 100 choppy samples within 5 cm and 10 degrees; all wet/dry marks at least 10 cm from boundaries classify correctly. Contact accuracy uses the actual connected surface, excluding detached spray. Four of five shore crests must slow, shorten, steepen and turn before spilling; a calm/high-wind whitecap pair shares the same 30-second route.

C# precedence evidence joins the terminal request, exact affected published camera frame and the first subsequent Game View panel update, including source and affected override IDs. Preserve compatible untouched overrides, rejection/pending values, Scene View's independent settings and saved authored export startup. Mode changes must preserve authored water properties, wave phase and active interactions.

## Paired performance reference

`water-native-paired-performance-v1` in the manifest freezes the comparison procedure. Use the plugged-in reference laptop, fixed recorded performance power profile/GPU mode/driver overrides and actual unchanged driver/OS. Run the foreground **normal exported** 1920 x 1080 camera, native rendering, AA Off, upscaling Off, VRS Off, stock Water quality and an uncapped loop. Freeze exact installed binary/shader, scene, camera-route, initial water state, event script, quality and lighting/optics hashes. Use a deterministic 60 Hz water timeline and identical starting phase, camera script and event seed in both members. Stock quality means the exact serialized defaults and their hash, not an unspecified label.

Measure default pool and coast separately. After a complete asset/pipeline residency check on each member, warm for 30 seconds and capture 60 seconds. Reset to the same initial state between members. Three pair orders are Enabled/Disabled, Disabled/Enabled, Enabled/Disabled. Disable Water only at its authored feature boundary, leaving the rest of the project active. Do not hide a quality reduction in the enabled run.

Retain raw presented frame intervals, each member's p95, CPU water preparation/command cost, exact GPU stage timings and disabled Water pass/target counters. For each pair subtract **disabled p95 from enabled p95**, then grade the median of all three deltas against <= 1 ms pool and <= 3 ms coast. Do not subtract pooled percentiles, omit an unfavorable pair or use average FPS. Configuration drift invalidates that pair; retain it and collect a fresh run. Missing residency, foreground/presentation completion or resource-elision proof is Unverified.

## Evidence interchange and grading

The manifest embeds a draft-2020-12 JSON Schema at `evidenceProtocol.schema`. This is an interchange definition; a future collector/scorer must enforce both its syntax and the semantic rules above. Merely parsing or schema-validating JSON is not native acceptance.

Each summary has version, fixture family, fresh run nonce, host, installation hashes, actual adapter facts and fixture results. Each result has status/reason, explicit named checks, exact frame records and immutable artifacts. Use `Passed`, `Failed`, `Unsupported` or `Unverified` consistently; `Planned` describes fixture delivery only. Never turn missing fields into a passing zero, infer a capability from absence or grade a preflight as native output. Unavailable frame evidence is an empty frame list with the missing required check Unverified. A genuinely dry control may explicitly carry null Water publication/body fields; that cannot qualify a required visible-water observation.

Store all 64-bit IDs, ticks, revisions and serials as decimal strings, without leading zeros; canonical world cells use signed decimal strings and retain their local offsets separately. A frame records camera scene/object/component/binding and view lifetimes, project/Play/renderer/backend generations, output identity, publication/frame, accepted settings revision, Water tick/time/body generation, requested/effective graphics, raster/output extent, samples, actual image stage/format/transfer, target ownership and accepted submission/readback completion. Add previous Water and event/surface identities where applicable. GPU timings must join their actual target owner, not merely a neighboring frame.

Artifacts use forward-slash paths strictly below their lane, exact bytes and SHA-256. Reject absolute paths, traversal and symlink escape. Keep decoded capture transfer and pixel extent honest; preserve native image bytes or declare the exact lossless conversion. No exposure/tone adjustment may be silently applied for comparison. Retain request failures and validation logs, including whether layers were enabled. Ordinary production export and explicitly validation-enabled inspection are separate observations.

The JSON schema includes strict three-pair `performance` records, per-frame `timings` and actual `coverageProof` counters. Recompute p95/deltas/median from the retained interval artifacts and check distinct pair indices, declared order, enabled/disabled flags and identical comparison configuration; schema shape alone cannot establish those relationships. Its optional `measurements` object holds additional story-specific records until their collectors define narrower payloads. Native qualification still requires evidence artifacts for queried rate/sample support, actual attachment/resolve behavior, observed coarse/sensitive fragments, timings, semantic masks, current-only/settled/reset references, exact managed receipts and panel presentation. An empty object or a frame's existence cannot satisfy those checks. Schema identity types deliberately do not manufacture missing proof.

The future installed interface follows the established quickstart shape (not runnable until the Water runner is implemented and installed):

```powershell
$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE = '1'
$runner = Join-Path $install 'Tests/Tools/Water/Invoke-WaterAcceptance.ps1'
# Planned arguments; replace the UUID with the explicitly enumerated device.
& $runner -InstallRoot $install -OutputDirectory 'out/validation/water/new-run/qualification' -Lane Qualification -AdapterUuid '<device-uuid>'
& $runner -InstallRoot $install -OutputDirectory 'out/validation/water/new-run/replay' -Lane Replay -AdapterUuid '<device-uuid>'
# Performance requires pinned prepared-plan arguments; see Performance/README.md.
```

Do not reuse or overwrite an evidence directory. Later collectors must also produce the foundation, pool, coast, interaction, pour, lifecycle and human-authoring observations named in the inventory; the three example lane names do not waive them.

## Local definition checks

These commands only parse the definition and check inventory/matrix consistency; they neither open a desktop nor claim an installed Water test:

```powershell
$m = Get-Content Tests/Fixtures/Water/acceptance-manifest.json -Raw | ConvertFrom-Json -Depth 100
if ($m.schemaVersion -ne 1 -or $m.status -cne 'DefinitionOnly') { throw 'Unexpected definition' }
if (@($m.fixtures.id | Select-Object -Unique).Count -ne 32) { throw 'Fixture inventory drift' }
if ($m.graphicsMatrix.aa.Count * $m.graphicsMatrix.upscaling.Count * $m.graphicsMatrix.vrs.Count -ne 24) { throw 'Matrix cardinality drift' }
foreach ($id in $m.earlyProbeIds) { if ($id -cnotin $m.fixtures.id) { throw "Unknown probe: $id" } }
```

## Paired native performance lane

`-Lane Performance` now delegates to WaterPerformanceReplay.psm1 and the ordinary paired exporter/recorder under Performance/. It requires SHA-pinned genuinely imported Pool and CoastWave plans; see [performance commands and readiness contract](Performance/README.md). Default coastal input is the unchanged original oblique calm scene, with breaker acceptance independently Unverified. Missing native completed residency/warmup, actual display CSV, foreground or resource/stage evidence never becomes a performance pass.
