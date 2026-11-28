# Game View graphics matrix fixture

## Purpose and frozen inputs

`game-view-graphics-matrix-v1` is the disposable fixture and evidence protocol for independently selected upscaling, AA, and VRS. It is a new manifest family; it does not reinterpret or overwrite archived moving-edge captures or their standalone-mode scores. This document defines required inputs and acceptance evidence, not a claim that the collector or a requested GPU combination already works.

Reuse [MovingEdgesPoses.json](MovingEdgesPoses.json), [MovingEdgesFixture.md](MovingEdgesFixture.md), and the [native capture guide](../../Tools/PostProcessing/MovingEdgesCaptureHost.md). The frozen pose file has schema version 1, fixture ID `moving-edges-v1`, SHA-256 `2ab4d4557f4f9a38069d21dfc314388248c153580bbd7d5662e32190caf60787`, and archived controls hash `accb2c06ee36ef9be41698252b2d3e744a89b7dd6828d38cd303be68ab055936`. These bytes and hashes identify the canonical archived poses and comparison controls only; their indexed route is not the required current renderer route. Verify the archive before deriving the current profile below. A changed fixture requires a new declared fixture revision and new evidence, not a relaxed hash check.

The scene contains the slanted panel, thin rigid foreground, genuinely deforming two-joint ribbon, and the sequence-specific occluder. Use the production mesh-only raster path, with opaque emissive materials, orthographic projection, simulation at 60 Hz, fixed exposure zero, Legacy tone mode, BT.709 comparison signal, and disabled grading, bloom, grain, picking overlays, and editor overlays. All controls other than the renderer route remain equivalent to the archived controls. Retain actual current and previous canonical object/animation owners. Never replace missing deformation or motion with fabricated velocity images. Keep the independent HUD probe described below out of scored image crops.


### Current mesh graphics profile

Register `game-view-mesh-controls-v1` as the required graphics profile for every new matrix capture, paired control and fresh/oversampled reference. Its controls are exactly the following JSON object. `renderRoute` is this fixture's route requirement, not a new graphics setting ID or wire enum:

```json
{"bloom":false,"colorSpace":"BT709","domain":"display-referred","doubleSided":true,"fixedExposureEV":0,"grading":false,"grain":false,"material":"opaque-emissive","overlays":false,"pickingOverlays":false,"renderRoute":"mesh-only","simulationHz":60,"toneMode":"Legacy"}
```

Canonicalize this object as UTF-8 JSON with lexicographically sorted keys, compact separators and no trailing newline. Its SHA-256 is `1abdc2f497c0473fc69ce1b5beccd499c161b1d5a1907f5a15d99e0642fc5c4b`. Store `graphicsProfileId` and `graphicsProfileSha256` separately from `archiveControlsSha256` and the archived pose-file hash. AA/upscaling/VRS/sharpening vary only through each row's explicit requested tuple and are not silently baked into this common profile.

Prove actual mesh task/mesh draws for the captured camera, including the deforming ribbon and four-sample combinations. An indexed fallback is a failed route qualification for this matrix; successful archived indexed evidence cannot substitute for mesh color, coverage, motion or VRS proof. The collector must verify the current mesh commands and immutable object/deformation owners against the canonical poses before attaching a pose hash. Supporting HUD and diagnostic observations remain separately attributed to their actual pipelines.

Store each run under a fresh `out/validation/game-view-graphics/<runNonce>/` directory. Keep disposable project/import/build/export files there. Record installed binary and shader hashes; do not load shaders from a source tree to repair an incomplete install. The first reference adapter is the RTX 4080, subject to actual capability qualification. If a required tuple cannot be exercised there, retain that outcome and collect it on a second qualifying adapter.

## Frozen requested matrix

The Cartesian product has exactly 24 requested cases. Run every case in both `EditorGameView` and `ExportedRuntime`, giving 48 host/case attempts before scenario and sample expansion. Editor evidence must come from the actual Game View; runtime evidence must come from the normal packaged game output. A dedicated test texture or Scene View capture does not replace either output.

| Case ID | Upscaling | AA | VRS | Raster samples | Initial internal extent | Output extent |
| --- | --- | --- | --- | --- | --- | --- |
| native-off-rate-off | Off | Off | Off | 1 | 640×360 | 640×360 |
| native-off-rate-on | Off | Off | On | 1 | 640×360 | 640×360 |
| native-fxaa-rate-off | Off | FXAA | Off | 1 | 640×360 | 640×360 |
| native-fxaa-rate-on | Off | FXAA | On | 1 | 640×360 | 640×360 |
| native-smaa-rate-off | Off | SMAA | Off | 1 | 640×360 | 640×360 |
| native-smaa-rate-on | Off | SMAA | On | 1 | 640×360 | 640×360 |
| native-cmaa2-rate-off | Off | CMAA2 | Off | 1 | 640×360 | 640×360 |
| native-cmaa2-rate-on | Off | CMAA2 | On | 1 | 640×360 | 640×360 |
| native-msaa4-rate-off | Off | 4× MSAA | Off | 4 | 640×360 | 640×360 |
| native-msaa4-rate-on | Off | 4× MSAA | On | 4 | 640×360 | 640×360 |
| native-taa-rate-off | Off | TAA | Off | 1 | 640×360 | 640×360 |
| native-taa-rate-on | Off | TAA | On | 1 | 640×360 | 640×360 |
| temporal-off-rate-off | Temporal | Off | Off | 1 | 320×180 | 640×360 |
| temporal-off-rate-on | Temporal | Off | On | 1 | 320×180 | 640×360 |
| temporal-fxaa-rate-off | Temporal | FXAA | Off | 1 | 320×180 | 640×360 |
| temporal-fxaa-rate-on | Temporal | FXAA | On | 1 | 320×180 | 640×360 |
| temporal-smaa-rate-off | Temporal | SMAA | Off | 1 | 320×180 | 640×360 |
| temporal-smaa-rate-on | Temporal | SMAA | On | 1 | 320×180 | 640×360 |
| temporal-cmaa2-rate-off | Temporal | CMAA2 | Off | 1 | 320×180 | 640×360 |
| temporal-cmaa2-rate-on | Temporal | CMAA2 | On | 1 | 320×180 | 640×360 |
| temporal-msaa4-rate-off | Temporal | 4× MSAA | Off | 4 | 320×180 | 640×360 |
| temporal-msaa4-rate-on | Temporal | 4× MSAA | On | 4 | 320×180 | 640×360 |
| temporal-taa-rate-off | Temporal | TAA | Off | 1 | 320×180 | 640×360 |
| temporal-taa-rate-on | Temporal | TAA | On | 1 | 320×180 | 640×360 |

Off is an explicit request; inherited settings are tested separately. Default upscaling is Off. Temporal uses half resolution per axis: `max(1, floor(outputDimension / 2))`. Keep sharpening at the same explicitly recorded value within paired comparisons. Record its exact value instead of introducing an undocumented quality preset.

## Collection sequence

| Sequence | Frozen operation and required observations |
| --- | --- |
| Capability and baseline | Capture actual device features, formats, usages, supported shading-rate/sample pairs and validation configuration before choosing expected outcomes. Render a known usable native baseline before a live change. |
| Activation | Submit the requested tuple, retain its terminal receipt, and wait for a fully qualified published view. Pending work keeps the prior working image and state. Do not count preparation or request acceptance as rendered activation. |
| Continuous | Consume all 184 `poses` records exactly once in order. The first 64 samples warm the same real history; score the following 120 samples, indices 64–183. For each sample after the first, previous state is the immediately preceding accepted frozen pose. Readback may be slow but must not advance simulation. |
| Cut | Reuse `separateSequences.cut`, four samples starting at its reset sample. Compare the first resolved result to `cut-fresh` at the identical pose, tuple, extent and first jitter state. Preserve declared logical generations 1 and 1001 separately from actual native lifetimes. |
| Archived resize | Reuse `separateSequences.resize`, four samples at 800×450 with crop `[60,40,740,410)`. Temporal internal extent is 400×225. Compare to `resize-fresh`, logical generation 1002. Preserve this existing sequence unchanged. |
| Odd resize | Add a separately named `odd-resize` sequence with output 641×361 and Temporal internal extent 320×180; native internal extent is 641×361. Freeze a derived pose record before capture using the first continuous sample's world geometry, camera and vertical span, changing only output extent. Hash that complete derived record. Use crop `[48,32,592,328)` and a separately reset `odd-resize-fresh` view at the identical record. Record the derived record and actual projection; never label it with the archived resize pose hash. |
| Disocclusion | Reuse all 33 `separateSequences.disocclusion` records. The occluder moves at sample index 16. Compare newly revealed pixels independently against a fresh current-only view at the same pose. |
| Invalid previous owner | Reuse all 40 `separateSequences.invalid-motion` records. The replacement ribbon at sample index 32 has no previous owner. Verify invalid previous motion and current-only behavior, then genuine recovery on subsequent accepted samples. |
| Eligible coarse shading | Replay the same broad slanted-panel interior at a fixed saved pose and normal target extent. Use the predeclared interior mask below and capture actual coarse fragment observations for the exact tuple, including four-sample rows. Keep sensitive edges, motion and HUD at 1×1. |
| HUD and picking | In a supporting capture, draw a fixed high-contrast HUD marker at output resolution outside the scored crop. Verify its output pixel bounds and 1×1 shading. Preserve the existing native-resolution four-sample picking regression as a separate required check. |

Run fresh references with independent native history owners; logical fixture names are labels, not permission to reuse another camera's history. Camera replacement and incompatible mode/extent changes must reset their real history. Keep a supporting camera-switch record with the old/new native camera and view lifetimes. A missing camera records a pending-camera state rather than fabricated active output.

## Native behavior required per mode

AA Off plus Temporal performs one reconstruction without an additional selected AA filter. FXAA, SMAA and CMAA2 run their actual filter at output resolution after reconstruction; native rows run the selected filter at native resolution. Pair each spatial result with AA Off at the same upscaling/VRS tuple, saved pose, controls and independently matched history. Capture the corresponding native AA-Off reference with the same current mesh graphics profile too; retain the old reference as an archive only. Correlate the filter draw/dispatch with the capture and require at least one eligible edge pixel to change by a quantized output code. A settings enum or pipeline preparation does not demonstrate filtering.

Four-sample rows require actual four-sample color/depth attachments and native color/depth resolves. Show sample-aligned motion/depth for the same coverage, including thin geometry and the custom deforming ribbon. Record any conservative history invalidation and score its output under the same image rules; an unproven sample association is not valid motion. Preserve identity resolve and conservative Hi-Z behavior, plus the separate existing picking check.

TAA plus Temporal uses one coherent output-resolution temporal accumulation/history. Native TAA remains native temporal AA. Record the real history owner, predecessor and accumulation path; two independent temporal accumulations or a requested TAA name without the operation fail the case.

### Observed coarse shading

Declare an eligible scene mask from the frozen slanted-panel interior before examining any VRS result. Start with projected visible panel coverage, exclude overlapping foreground/occluder coverage, erode by two output pixels, and exclude reference-edge dilation by two pixels. Map this mask to the internal raster grid using the recorded extent/projection. Keep mask bytes, hash and derivation inputs in evidence. Do not select a favorable mask after seeing rates or images.

For VRS On, require at least one actual eligible fragment observation with a rate coarser than 1×1. An actual shader fragment-rate observation, correlated GPU capture, or equivalent shader-invocation evidence is admissible. Record coarse rate values, eligible observation count and coarse observation count, method, artifacts and exact frame/command owner. A populated rate image, coarse tile count, capability bit, CPU request or reduced GPU duration alone is insufficient. If no eligible scene fragment can be proven coarse, the row cannot pass. A completed observation with eligible fragments but zero coarse fragments fails an accepted VRS-On case; an absent observation remains Unverified. An empty eligible mask is an invalid fixture input, never evidence of successful coarse shading.

Generate rate tiles from this view's resolved pre-AA color at its internal extent. Record the qualified rate/sample pair and native attachment dimensions/texel size. Verify motion/depth correctness and a 1×1 HUD/sensitive pipeline independently. VRS Off must not silently inherit a backend startup flag. Four-sample VRS requires proof for the actual four-sample pair, not an unrelated single-sample capability query.

## Image comparison rules

Validate provenance and decode transfer before any scoring. Compare finite normalized linear BT.709 luminance; normalize and convert according to the recorded source/delivered encoding. Do not guess gamma, warp, align or shift images to conceal a pose or jitter mismatch. Preserve alpha and record the image stage. Raw, Processed and Composited have different meanings and must not be mixed in a score.

For first-frame cut, archived resize and odd resize, the maximum absolute normalized linear BT.709 luminance delta against the matching fresh reference is at most `1/255` over the designated half-open crop. The first frame must have no incompatible history contribution, proven by its native predecessor/history validity and the independent fresh result.

For disocclusion, derive the visibility mask from previous occluder coverage minus current coverage. Erode by two output pixels and exclude reference edges dilated by two pixels, before inspecting candidate images. Compare the reveal against a current-only reference and record maximum/mean luminance errors and pixel count separately from edge/shimmer scoring. Apply the existing frozen temporal validity rules from [MovingEdgesFixture.md](MovingEdgesFixture.md); do not invent a new tolerance or mark the check passed from the continuous edge score. Use the current visible replacement-ribbon interior with the same erosion/exclusion for invalid previous motion.

Preserve the existing standalone moving-edge scorer, archived reference/control hashes, edge/shimmer mask derivations and thresholds. For new matrix scores, render new four-times oversampled native AA-Off references through the current mesh graphics profile, with the same canonical pose and unchanged other controls. Reject a candidate/reference route or graphics-profile hash mismatch rather than scoring against an archived indexed image. Combined modes use separately attributed results. Report their metrics without silently reclassifying them as archived standalone modes or lowering thresholds. The spatial-filter changed-code check and reset maximum-delta gate remain mandatory independent checks. Timings, throughput and memory are reported alongside correctness; none substitutes for image, sample or coarse-shading proof.

## Versioned matrix manifest and row protocol

Keep a `manifest.json` describing requests and expected outcomes separate from `evidence.json` containing observed receipts and artifacts. Use top-level `schemaVersion: 1`, `fixtureId: "game-view-graphics-matrix-v1"`, `runNonce`, `poseFileSha256`, `archiveControlsSha256`, `graphicsProfileId`, `graphicsProfileSha256`, install identities and `cases`. Evidence repeats that identity and references the manifest SHA-256. Archive immutable completed run directories; a retry gets a new nonce.

A manifest case is keyed by `caseId` and `hostType`. Its required fields are `requested` (upscaling, AA, VRS, scale and sharpening), expected internal/output extents, sample count, `expectedOutcome` (`Supported` or `CapabilityLimited`), the capability-record reference, and required sequence names. Expectation is determined from qualified native capabilities before scoring, not rewritten after a failed capture. Keep unknown capability as an unresolved expectation and report `Unverified` rather than pretending it is supported or unsupported.

Every evidence attempt has a unique `attemptId` and the following groups. Preserve 64-bit identifiers losslessly, using decimal strings in JSON whenever the consumer cannot guarantee exact integer storage. A hash never replaces its underlying native owner tuple.

| Group | Required content |
| --- | --- |
| Run and artifacts | `schemaVersion`, `fixtureId`, `runNonce`, `caseId`, `hostType`, `attemptId`, installed binary/shader/asset identities, archived pose/control hashes, current graphics-profile ID/hash, manifest hash and capture paths with file hashes. |
| Device and validation | Adapter identity, driver, Vulkan API, enabled features, target formats and usages, supported rate/sample pairs, validation requested/actually enabled, validation messages and terminal validation result. |
| Request | Requested fields and source, target camera/scope, request ID, origin, expected revision/lifecycle, terminal disposition and native reason. Keep pending/rejected/cancelled separate from active. |
| Accepted owner | Effective tuple and accepted settings revision, project/play lifecycle, renderer session/backend generation, publication frame and index, camera identity/lifetime, output kind/ID, view lifetime, raster/processing/display target generations and physical pass signature. |
| Content and history | Sequence, sample index, frozen/derived pose hash, actual camera/object/deformation owner proof, current and accepted previous frame/recording IDs, history owner/reset reason, jitter and actual mesh raster/motion, filter and resolve path; reject indexed fallback. |
| Raster and rates | Internal/output extents, actual coverage samples/attachments/resolves, sample-aligned motion/depth evidence, VRS attachment identity/rate/sample qualification, and observed coarse/sensitive-fragment proof. |
| Capture and completion | Requested/actual image stage, source/delivered encoding and extent, accepted submission/command identity, readback ID and native target, successful completion, exact captured frame/revision and fallback flags. Record the actual processing generation separately when it differs from the displayed/raw attachment generation. |
| Quality and costs | Paired/fresh/reference artifact identities, immutable crop/mask hashes, scorer version/results, changed-code count, reset maximum error, separate visibility-mask metrics, CPU/GPU costs and target memory with exact timing-owner joins. |
| Outcome | `status` (`Passed`, `Failed`, `Unsupported`, or `Unverified`), concise reason and references to retained/fallback output when applicable. |

Join request → accepted revision/publication → recorded native commands → accepted submission/completion → exact stage readback. GPU samples additionally join the actual processing target generation, stage, frame, settings revision and view/lifecycle. Editor Game View evidence also names the displayed sampled image generation/content serial and actual editor submission; a backend frame that was never displayed cannot prove the editor preview. Do not join by nearby timestamps, latest camera state, or a script enqueue response.

`Passed` requires the requested qualified tuple and all required native/image proofs. `Failed` means observed behavior contradicts the contract, a supported operation is rejected, validation reports an error, or a quality gate fails. `Unsupported` requires an actual native capability reason and correlated evidence that the previous live configuration was retained or a usable startup fallback rendered; it is not positive coverage of that requested tuple. Missing receipts, blocked collection, absent coarse observations, missing reference images or unknown support remain `Unverified`. A required positive combination not exercised on one adapter needs a qualifying second adapter before overall coverage can be complete.

## Preview and C# handoff records

Keep UI checks as supporting records, not extra requested matrix tuples. Join the terminal accepted C# request, its actual affected IDs, the published game frame and the first subsequent panel update. Record requested/effective values, Game versus preview source, prior/surviving/cleared override IDs, reasons and lifecycle. Cover explicit same-value writes, unrelated camera scope, coupled override clears, simultaneous managed/editor writes, incompatible rejection, pending/cancelled requests, later editor reclaim, reset and a panel closed during a change. A reopened panel reads the latest publication rather than replaying old local choices.

Also record default native startup, authored Temporal inheritance versus explicit preview Off, Edit/Play transitions, resize/tab reopen, camera replacement and project switch. Session overrides survive the former transitions; a project switch clears them. Confirm that Scene View, canonical managed reads, saved project/camera values and normal exports retain their independent owners and values. The packaged game starts from authored/runtime settings, never editor preview overrides.

## Execution and reporting

Use the build/install and CTest workflow in [Docs/Testing.md](../../../Docs/Testing.md). The installed graphics-settings collector is [TestInstalledGraphicsSettings.ps1](../../Tools/PostProcessing/TestInstalledGraphicsSettings.ps1); matrix collection belongs to its Game View matrix lane once available. An absent lane or unavailable native observation is `Unverified`, not an instruction to modify archived evidence or install artifacts by hand. Use the existing image scorer self-tests before processing collected images.

Report all 24 requests for each host, including limitations and failed attempts. Keep native evidence, visual quality, UI precedence and performance summaries distinct. Completion requires supported rows to carry actual output proof and capability-limited rows to explain and prove their usable outcome; an empty or partially collected matrix is never a successful run.
