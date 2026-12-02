The optional `WaterPourCameraReplayFixture.cs` is added only to a disposable
Pour camera by `Invoke-WaterPourTemporalReplay.ps1 -MovingCamera`. The original
source controller, flow/speed, physics, Water geometry, graphics profile and
camera rotation/FOV are preserved. The plan archives the scene before adding
the binding, the derived scene, controller bytes and external camera input.

After installing the matching Testing build, the parent can run:

```powershell
$env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE='1'
& "$tools/Invoke-WaterPourTemporalReplay.ps1" -InstallRoot $install `
  -OutputDirectory $fresh -AdapterUuid $adapter -MovingCamera -EndBurst `
  -MinimumWaterTick 80 -MaximumWaterTick 220 -CaptureCount 3 `
  -SettledMinimumWaterTick 300 -SettledMaximumWaterTick 420 -SettledCaptureCount 9
```

Without `-Run` this only prepares inputs. Add `-Run` for the parent-owned normal
export. The existing fixed-camera mode remains the default. The new controller
must be installed beside the existing PourControl script; alternatively pass
an explicit `-MovingCameraControllerPath` to the workspace source.

The three camera positions are the pinned origin and world-X offsets +0.10 m
and -0.10 m. `ManagedPoseObservation` is the default new schedule: it queues an
ordinary deferred canonical Transform write, waits until that exact pose is
readable, brackets camera/settings with matching Water publication reads, then
advances to the next position. This can move multiple times in one Water tick;
it does not pretend a managed callback is an accepted renderer frame. Optional
`-CameraSchedule WaterTick -CameraHoldWaterTicks 4` repeats the same three
positions on actual provider-tick windows. Both schedules repeat in the later
settled interval. `-CameraDisplacementMetres` is explicit and bounded to .25 m.

The runner scopes and restores the external input path/hash and native
`TERRAENGINE_WATER_TEMPORAL_ANCHOR_SOURCE_ID` (the original Pour source UUID)
and `TERRAENGINE_WATER_SOURCE_LIFETIME_WITNESS=1`. Moving mode defaults to exactly three recovery and nine settled captures,
implies EndBurst and passes the native HDR observer `-Anchored`. Explicit
incompatible counts are rejected. The HDR ring owns the exact accepted permits;
a singleton normal color readback is not substituted. Existing HDR/end-burst gates
are reused; changing camera control never changes the effect-end predicate.

Create-once `PourCamera/water-pour-camera-<boot>-observation-<sequence>.json`
receipts contain the actual copied position, pose index, transform/coordinate
revisions, full graphics target/lifecycle, settings revision/publication frame,
extents/samples, and Water scene/revision/epoch/tick/seconds. The input SHA and
run/boot/host identities are explicit. `nativeConsumedFrame` and `gpuCompletion`
are null. Skipped ticks/poses are never backfilled. The route ends on an actual
tick or bounded deadline; failures retain an explicit terminal receipt.

Native scoring must independently join the actual camera/raster, Water stamp,
settings and exact accepted frame/fence to these inputs. Require at least three
genuinely distinct consumed poses in the scoring window; fewer is weaker
evidence. Settled references require the identical actual camera/jitter and
three stationary same-phase observations. The old fixed-camera recovery scorer
correctly rejects changed cameras: moving recovery additionally needs the native
retained frozen-anchor mask, not a new per-frame vacated region. This controller
does not implement or claim that native witness or optical acceptance.

After compiling the copied project against the installed facade, run the pure
schedule/source-preservation/reflection-disabled writer checks:

```powershell
& "$tools/Test-WaterPourCameraReplay.ps1" -PlanPath "$fresh/pour-control-plan.json"
```

These checks invoke no native callbacks or hosts and cannot replace the parent
build, install, native renderer and optical qualification.
