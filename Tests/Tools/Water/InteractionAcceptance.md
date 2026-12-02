# Original Interaction evidence

These helpers collect or join observations; they do not run the complete Water acceptance suite.
Native launches, compile/install, and acceptance remain the orchestrator's responsibility.

## Original managed sampling

In a fresh disposable copy of `Tests/Fixtures/Water/Interaction/project`, use the original
`sampling-still.tescene` or `sampling-cutout.tescene`. Add the ordinary Script binding for
`WaterInteractionSamplingFixture` and copy
`Tests/Fixtures/Water/Interaction/WaterInteractionSamplingFixture.cs` into its Assets/Scripts.
Use the ordinary managed import/export preparation and installed facade/analyzer, as in
`WaterManagedSampling.psm1`; do not replace a Water component or synthesize Water state.

Before the owned host starts, create an absolute empty evidence directory. Copy the exact
original `sampling-100.json` (100 points) or `sampling-negative.json` (6 points) to
`sampling-points.json` there and pin both source and copied hashes. Set:

- `TERRAENGINE_WATER_INTERACTION_SAMPLE_ROOT`: that existing absolute directory.
- `TERRAENGINE_WATER_INTERACTION_SAMPLE_RUN_NONCE`: fresh 32 lower-case hex nonce.
- `TERRAENGINE_WATER_INTERACTION_SAMPLE_HOST_TYPE`: `EditorGameView` or `ExportedRuntime`.

Run each original scene in an independent host boot. Preserve installed engine/facade,
project, scene, points, controller, build profile, and package hashes with the existing owned
host manifest. The fixture writes one create-once terminal
`water-interaction-sampling-<boot>.json`, never a mutable checkpoint. It collects coherent
native query cohorts at the first valid tick, at least 900 ticks later, and at least 1800
ticks later, all in one actual scene/epoch. A 90-second wall deadline and 128 sampled-cohort
bound retain an honest Unverified result. Startup absence and early ticks are not cohorts.
The original body identity and finite 4m bottom depth are checked; each point's original
Surface/Volume domain and wet expectation is retained. No callbacks write scene state.

Score the terminal bytes without trusting their embedded grade labels:

```powershell
python Tests/Tools/Water/score_water_interaction.py --sampling <water-interaction-sampling-boot.json> --points <exact-original-sampling.json> --output <fresh-sampling-summary.json>
```

This proves copied native classification and a native clock span only. Independent
same-frame visible height/normal comparison, a choppy authored sampling input, retirement
races, and GPU completion remain separate requirements. Never call an analytic still
reference an independently measured visible surface.

## Exact native optical joins

```powershell
python Tests/Tools/Water/score_water_interaction.py --log <owned-stderr.log> --control <water-kinematic-control-boot.json> --output <fresh-summary.json>
python Tests/Tools/Water/test_score_water_interaction.py
```

`--control` is optional. Supply only the checkpoint from the same manifest-owned process
boot as the log, retaining both original hashes. The join binds the source object and
interaction generations, actual world/frame, provider tick and sequence, Water epoch and
exact CPU publication revision/tick, then admitted/submitted/completed native frame,
renderer/backend, view, targets and frame slot with a completed fence epoch. Repeated
retained rows are deduplicated; conflicting immutable marks or ambiguous scene owners fail.
Managed admissions additionally match actual nonzero command ID, requested/effective tick,
scene/object/component and provider world identity. Continuation samples without an exact
same-tick managed command remain native-only observations. Missing rows remain missing.

Output labels remain optical observations. It does not infer physical impulse application,
displayed wake height, or a retirement-race pass. Keep each independent run's output; do not
pool slow/fast repeats or replace a failing run with a favorable historical replay.

## Installed retirement

Use `-Lane InteractionRetirement` with the installed acceptance runner. The runner
opens the original slow-dive scene once per case and binds the mutation to a real
completed Water candidate using the current source, body, and provider generations.
For the scene lifetime case, it uses the installed editor to replace and reopen the scene.

```powershell
$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE = '1'
$install = 'out/build/Testing/Build'
& "$install/Tests/Tools/Water/Invoke-WaterAcceptance.ps1" -InstallRoot $install -OutputDirectory 'out/validation/water/interaction/retirement-01' -Lane InteractionRetirement -AdapterUuid '<Vulkan device UUID>'
```

Read the arm, held candidate, and terminal receipt for each case. The terminal receipt
describes the protected CPU outcome. Native rendering and later force application are
independent observations.
