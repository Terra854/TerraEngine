The optional `WaterGraphicsReplayFixture.cs` records fixed and moving camera
observations separately from the pinned 48-request graphics matrix. Its default
input is `water-graphics-replay-input.json`. The original source inventory and
matrix are unchanged; the preparation plan pins the additional controller,
derived scene, input and actual managed references independently.

Prepare an isolated project from a Testing install:

```powershell
& "$install/Tests/Tools/Water/Initialize-WaterGraphicsReplay.ps1" `
  -InstallRoot $install `
  -FixtureRoot "$install/Tests/Fixtures/Water/Graphics" `
  -OutputDirectory 'C:/Temp/WaterReplayFresh' -HostType EditorGameView
```

This command copies sources only. The parent must normally import, compile, open
the derived scene and enter Play, or export the derived build profile. Apply the
plan's three environment variables to that owned host. Configure graphics through
the existing typed settings interface before collecting references; this recorder
does not change rendering settings or substitute a dedicated output.

Each boot publishes one ready checkpoint and one create-once checkpoint per
step. An actual camera transaction must become readable before observation.
Water publication reads bracket the sample and camera/graphics reads; inconsistent
owners are retried. Later steps require increasing provider ticks in the same
scene and epoch. The output includes resolved camera and view lifetimes, transform
revision, exact copied Water phase/body identity and graphics revision/extents.
`nativeConsumedFrame` and `gpuCompletion` remain null: these copies alone cannot
prove a renderer consumed the pose or Water state.

The external collector holds each step until it has collected or explicitly
classified the required native evidence. It then creates
`water-graphics-replay-advance-<bootId>-<stepIndex>.json` with the exact `runNonce`,
`bootId` and numeric `stepIndex`. An advance is control flow, not acceptance.
Missing advances end with an Unverified checkpoint after 180 seconds.

Native frames must independently match the consumed camera pose/projection,
graphics view lifetime, extent/mode, Water body/phase, submitted command and
covering fence. Moving the camera never proves a crest, wake, pour or splash.
Same-mode settled and revealed references must additionally match the actual
event, phase and coverage mask. Existing `Measure-WaterReplayPixels` keeps its
strict positive settled luminance, three-frame recovery and full-frame reset
rules; this recorder grants no exception to them.

For panel precedence, `Test-WaterPanelPublication` reads the nested first drawn
update, affected source/value fields, exact retained CPU owner, independently
supplied native Water admission/completion and optional accepted Scene reference.
Pending observations qualify sampled UI updates only. Retained Scene settings
do not claim a current displayed Scene image. Run the offline contract checks:

```powershell
& "$install/Tests/Tools/Water/Test-WaterPanelPublication.ps1"
```

These synthetic contract checks reject mismatched inputs; they are not native
rendering, visual quality, lifetime or complete pending-interval acceptance.
