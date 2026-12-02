# T057 native-authored Interaction inputs (ignored draft)

This is a fixture-only **InputOnly / Unverified** generation. It contains actual
serialized WaterInteraction, RigidBody, ColliderSet, WaterBody and canonical root
Transform payloads, fixed-step input trajectories and observation requirements.
It contains no fabricated provider contact, force, sampling or rendering result.
The scenes are not yet a complete launchable project: normal camera, genuine
imported visible geometry, host controller/export setup and native evidence
collector remain parent integration work. A primitive collider is not a rendered
mesh. No invented mesh/material GUID, managed Water ABI or MCP operation is used.

## Authoring and quantities

- Pool: 40 x 24 m, authored Y=0, fixed bottom -4 m, zero ambient waves using the
  real missing-legacy-waves decoder default. Local disturbance/displacement flags
  are enabled, but no first interaction/result is premanufactured.
- Dynamic prop: 1 kg, box half extents (.05,.1,.05) m, actual collider volume
  .002 m^3, unit Transform scale, eight local points at (+/-.04,+/-.08,+/-.04).
  Geometry/mass do **not** configure the pending represented-fluid-volume law.
  No unsupported density, buoyancy, drag, force clamp or hysteresis fields are
  written into WaterInteractionComponent (its decoder rejects unknown fields).
- WaterInteraction has active, surfaceContactEnabled, physicsForcesEnabled and
  samplePointsMetres only. Actual live guard: 1..256 points, each finite local
  coordinate within +/-1,000,000 m. Scene providers still need exact lifetime,
  attachment, world/frame/body and captured/protected generation admission.
- Rigid authoring uses explicit mass, gravity -9.81 m/s^2 where enabled, no linear
  damping, .05 angular damping, no sleeping, all 63 DOF, Interpolation None,
  LinearCast and project CCD enabled. Caps 128 m/s and 100 rad/s remain within
  native validation. The fastest authored substep displacement is about 90 m/s;
  that is an input, not a sweep-completeness certificate.
- Physics fixedTimeStep is exact binary32 conversion of 1/60
  (0.01666666753590107 s), maxSubsteps=4, maxAccumulatedTime=.25 s,
  velocityIterations=10, positionIterations=2. Water logical quantum is exact
  double 1/60. Existing coordinator checks their float conversion and actual
  fixed-plan request equality; do not label them as identical doubles.
- Current WaterSystem coordinator caps are {8 logical ticks,32 consumers,
  256 participants,2048 force terms}. Fixtures have at most two opted-in Dynamic
  actors with eight points each. This does not authorize a future per-point
  force-count assumption or a numeric force clamp absent from the live schema.

## Scenarios

| Input | Authored lane | What must be independently observed |
|---|---|---|
| float-still | Dynamic, gravity enabled, initially straddles still surface; no commands after release | 30 s real free flotation, height/slope response, finite submergence-scaled force; matched dry prop has zero Water forces |
| drift-river | Same Dynamic prop at x=-15; real River knots x=-45..45, width12, depth4, speed1 m/s | Actual downstream current and drift versus matched dry prop; current distinct from crest/vertical velocity |
| sampling-still | 100 world query sites on 10x10 interior grid, y=1, >=3 m from boundary | 1,800 real fixed ticks /30s, actual same-time Surface queries within1mm of authored level, no ambient events; rendered parity requires real images |
| sampling-cutout | Separate pool with real [-2,2]^2 hole; typed Surface/Volume negatives | Island/outside dry, below fixed bottom and above-top Volume dry, genuine inside Volume wet |
| turning-wake-slow / fast | Kinematic contact-only, identical path, speeds1 /3 m/s | Provider-authorized straight/turn/brake/rest path; faster stronger, wakes follow turn, no new wake at rest and real decay |
| slow-dive / fast-dive | Same Kinematic contact-only box; 2.5 m descent over5 /.5s, 4s submerged travel, matching exit | Exactly one source-level transition per deliberate entry/exit; faster peak splash; actual full swept coverage, not endpoints |
| continuous-contact | Kinematic contact-only, 16m skim; y=.02 +/- .0005 m | Lower four samples always submerged >=.0595m; no extra enter/exit after initial continuous-contact state |
| fast-substep-crossing | Kinematic contact-only y=.75 -> -.75 -> .75 across two actual fixed steps | One entry/exit on actual provider substeps even if a render-frame observer misses both; no same-step curved-path claim |
| dive-force-release-slow / fast | Dynamic, initial -0.5 /-6 m/s, gravity disabled to isolate Water response | Actual pre/post velocities, drag/submergence/forces; no imposed pose or velocity correction that could hide response |

The Dynamic release lane cannot promise a prescribed exit, exact crossing count,
or a particular equilibrium before the real force law and trajectory authority
qualify. Kinematic routes are **contact-only**: enabling Water forces on a
non-Dynamic body is UnsupportedMotion. They do not prove Dynamic buoyancy/drag.
Animation or direct Scene Transform writes are not a qualified rigid-provider
trajectory. Full rotations/curved motion within one substep remain undefined
without real bounded provider trajectory evidence; a start/end chord is not it.

## Route execution and pending admission

`relativeTick=0` is authored initial pose; k>0 supplies a
`PhysicsCommand::MakeKinematicTarget` intent with fixedDuration equal to the
actual provider float delta. Resolve the actual PhysicsBodyCommandTarget and
canonical-to-current-frame pose at the protected boundary. Submit through the
existing typed Physics command queue; do not write live transforms from workers.
Record real command receipts, actual fixed plan, provider pre/post states and
Water dispatch/publication. Relative indices are never claimed completed ticks.

At this pinned generation, WaterSystem passes EMPTY actor/source intent lists to
PrepareWaterRuntimeOwner. WaterRuntimeKernel::CreateObserver returns null;
PhysicsSystem rejects needsForces with NotReady when that factory is absent.
Thus an empty force list or clock-only Water publication cannot pass these tests.
Sol5 also reports its interaction reducer and provider observer remain detached
proposals, with continuous trajectory authority pending. No draft scalar force
limits were copied into scene authoring as if promoted.

`admission.json` records these gaps; `observation-requirements.json` defines the
actual identity joins required for later editor/export/managed/native comparison.
Host timestamps, request admission, directory presence or input rows are not
native completion. All missing observation groups remain Unverified.

## Reproduce and inspect

From repo root (Python standard library only; launches nothing):

```
python out/validation/water/sol-3-water-interaction-fixture-draft/generate.py
python out/validation/water/sol-3-water-interaction-fixture-draft/validate.py --require-live
```

Generation is explicit and repins the inspected live schema; review any source
changes before rerunning it. `input-manifest.json` pins all25 authored input files;
`schema-pins.json` pins source snapshots. `validate.py` verifies exact field sets
against actual serializer source, live guards, finite canonical values, IDs,
fixed-step settings, route/quaternion/velocity bounds, sample clearances and
immutable hashes. It is **not** an engine DeserializeScene roundtrip, force test
or GPU validation. validation.json preserves that limitation. Parent owns actual
installed parser/materializer, provider, graphics, managed and export acceptance.

`fixture-cases.json` links the twelve independent scene lifetimes to their route
or query files. Authored IDs intentionally match across comparative cases;
actual scene/object/component/provider generations must differ and be observed.
Never join slow/fast runs or accepted histories using authored UUID alone.
