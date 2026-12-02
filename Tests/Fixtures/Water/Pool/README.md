# Original Pool fixture and acceptance protocol draft

Everything here is ignored. Nothing is promoted until the foundation retirement
gate completes and the parent approves integration. No production source, CMake,
install, task artifact, native process or GPU workload was changed/run.

The final candidate is `Pool/`; `materialized-*`, `Pool-repeat` and `Pool-cold`
are scratch verification copies, not promotion inputs. `promotion-candidates.json`
lists exact raw hashes and proposed destinations for33 source/protocol files plus
this README. Parent owns actual copy/registration/build/install and acceptance.
Optional standard-library validation tools belong under Tests/Tools/Water, not
engine utilities. No external demo material or volume accumulation is used.

## Source fixtures

| Shared acceptance ID | Source scene | Water size / level / depth |
| --- | --- | --- |
| pool-plunge | project/Assets/Scenes/Plunge.tescene |2×3m /0m /1.5m |
| pool-swimming | project/Assets/Scenes/Swimming.tescene |25×10m /0.75m /2m |
| pool-concave-cutout | project/Assets/Scenes/ConcaveCutout.tescene |8×6m bounds /0.25m /1.8m |

The concave six-corner ring has a strictly interior1.5×1.5m dry hole and raised
opaque island. Each scene has an authored floor matching bottom depth, perimeter
walls whose inside faces meet the footprint, a foreground occluder, submerged
contrast witnesses and a reflection-reference post. One new original unit-box OBJ
uses8 vertices/12triangles with ordinary source import. Four existing first-party
early-fixture material source bytes are reused under new stable asset GUIDs and
pinned by hash; no cooked mesh or invented binary artifact is supplied.

Each scene has a matched Disabled reference differing only in the authored Water
active flag and scene name. Scenes use only the real WaterBodyComponent fields:
`schemaVersion`, `active`, Pool enum0, `priority`, and boundary size/yaw/waterline/
depth/outer/cutouts. Default rectangle outer is empty; the concave case explicitly
overrides it. Width/length are metadata bounds for that explicit footprint.
No unsupported still/optics/disturbance setting is hidden in a scene component.

Stable authored Water IDs are c2...001/002/003; corresponding cameras c3...001/002/003.
The native scene/object/component generations are assigned at real load and must
be recorded later, never guessed from these UUIDs. The source game identity is
stable for deterministic regeneration. Isolate run-specific persistent data and
session prefs externally; do not silently rewrite fixture bytes per run.

## Camera, pick and behavior inputs

Each source has20 distinct pick targets and safe query marks. Static ray/box and
planar-footprint lint checks the expected first geometry, including foreground
wins, Water before subsurface endpoints and opaque dry-hole/side targets. This
calculation does not certify Vulkan coverage/picking. Use the actual returned
native domain/object/body/frame/pose/extent for every advertised Scene AA mode.
World targets are input coordinates only; do not call an input projection consumed
native matrices. A subsurface ray endpoint is not claimed to be an actual floor
hit. Dry sample sites and ray endpoints are separately labelled.

The `Plunge`, `Swimming` and `ConcaveCutout` metadata directories each contain an
exact1801-record30-second/60Hz input route through above, below, side exit,
bottom exit, and dry hole/notch where present. `expectedFootprintWet` and
`expectedGeometricVolumeClass` are geometric input expectations only. Generic
surface sampling can correctly resolve the horizontal footprint at any Y; that
is not underwater-volume eligibility. The actual underwater effect must clear
above the waterline, outside a side/cutout and below authored bottom. Camera
travel through an opaque shell can obscure the image; a dark frame is not proof
that an underwater effect was absent. Require its actual native stage/owner.

The near-surface1cm band is separately attributed so native transition policy can
be examined without weakening the independent>=10cm safe query requirements.
Replay must drive actual protected pose publications and real Water ticks; a
relative input sample index is never a physical tick. If a driver cannot preserve
the intended pose/phase under readback, keep replay Unverified instead of skipping
or relabelling accepted simulation states.

`still-disturbance-reference.json` predeclares ambient waves/wind/current disabled,
local interactions and optics retained,30 seconds with every designated height
within1mm and zero actual ambient ripple/foam events. These are requested controls,
not implemented API or codec fields. Missing controls/providers remain Unverified.
A single one-tick near-wall impulse is requested at32s with15cm radius/3cm amplitude.
The reference observation x=0.2m has center path0.4m directly and1.2m through the
right wall x=1m. These are geometric reference distances, not invented propagation
speed/timing tolerances. Use actual accepted input values and effective solver
speed/footprint/configuration before comparing outgoing and wall-reflected packets.
After the actual source stop, a later peak must be lower and all designated heights
must return to the1mm band within the predeclared10s settlingTimeSeconds. The
waterline stays authored; the impulse never adds fill volume.

## Runner and exact evidence boundary

`pool-runner-input.json`, `behavior-protocol.json`, `authoring-protocol.json` and
`pool-evidence.schema.json` define the parent integration cut. Current installed
Invoke-WaterAcceptance supports Foundation/Commissioning/ScenePicking only; Pool
is NOT a valid current Lane. Existing early wrappers also assume early names/IDs.
Do not call them unchanged with this project or advertise a running Pool lane.
The ordinary editor can load a disposable copy; ordinary export uses the source
`BuildProfiles/pool-validation.json` after actual asset import settlement. The
profile disables managed compilation because this pure authored project attaches
no script. Actual package/export/shader closure remains untested here.

The evidence schema is supporting behavioral data, not a replacement for the
shared acceptance summary schema. Parent later aggregates genuine files into
`out/validation/water/pool/summary.json`. `unverified-result-template.json` has null
adapter/install and empty frames/samples/events; it never supplies fake zero IDs,
receipts, frames or counts. All uint64 identity/tick values use decimal strings.

Join exact run/host/deviceUUID/install, immutable camera pose and body lifetime,
Water publication/epoch/tick/phase, view origin, actual settings/targets/extents/
samples and accepted source command to its real covering fence completion/readback.
Scene poseSequence is optional for normal authored Game/Export cameras; exact
canonical pose/transform revision and consumed view/projection must then prove the
match. Never fabricate a positive automation sequence for another host.

Separate CPU geometric expectations, successful surface queries, volume state,
actual underwater effect, visible height/normal witness and real disturbance event
telemetry. Require GPU/visible-surface evidence appropriate to1mm/5cm precision;
a blue color pixel or copied CPU state cannot certify visible displacement. No
opaque-rate witness is labelled Water-sensitive execution. AA-Off baseline is
only a requested control;24Game+24Export and advertised Scene AA qualification
remain separate required coverage. Unsupported native routes retain actual
qualified fallback evidence/reason or remain Unverified, never auto-pass.

Human authoring evidence needs five actual first-time participants, timing and
saved projects. A preauthored scene or automated edit cannot satisfy that criterion.
Typed candidate rejection, protected visibility and undo/redo must use actual
receipts and prior-root invariance, not an expected candidate JSON.

## Reproduction and static verification

Python3 standard library only; no editor/GPU/compiler invocation:

```
python out/validation/water/sol-2-pool-fixture/GeneratePoolFixture.py --output <fresh-source-A>
python out/validation/water/sol-2-pool-fixture/GeneratePoolFixture.py --output <fresh-source-B>
python out/validation/water/sol-2-pool-fixture/LintPoolFixture.py --fixture <fresh-source-A> --repeat <fresh-source-B> --protocol-root out/validation/water/sol-2-pool-fixture --report <owned-report.json>
```

The generator defaults to the committed original EarlyRendererProbe source and
supports explicit `--seed-project`. It pins material/seed dependencies and creates
byte-identical outputs. Current static lint passed398 checks across28 generated
files: JSON/schema-root consistency, actual codec key forms, positive dimensions,
simple rings/strict hole containment, safe wet-volume sites,20 first geometric
pick targets/scene, source closure, finite transforms,30s routes, exact hashes and
independent byte equality. Schema syntax/root consistency was checked; no claim
of native codec roundtrip, a full JSON-Schema meta-validator, import/render/export,
solver behavior, GPU or final acceptance is made. Parent owns those checks.
