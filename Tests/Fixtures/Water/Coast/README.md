# Original Coast source and recipe draft

Only ignored files are created. No fixture, production source, CMake, installed
binary, task artifact or Git index is changed. This is partial source preparation,
not a completed outdoor fixture or native capability result.

`Coast/project` contains the actual currently representable Lake-with-island scene,
its independent neighboring Lake and matched disabled reference. The original
irregular seven-corner lake spans64×48m bounds at waterline2m/depth4m, with an11×9m
dry island. Its neighbor has independent16×10m boundary/level1.5m/depth3m. Both use
actual preset enum1 and the current explicit WaterBodyComponent boundary keys.
There is no serialized River or Ocean, no giant finite Lake labelled Ocean, and
no invented wave/depth/mask asset type. Appearance defaults are not claimed to be
stillness, whitecap or underwater controls.

All source geometry is first-party: ordinary unit box, lake shore ring and a
sloped beach reference OBJ, with copied/pinned original material source bytes
under new stable GUIDs. Only the lake floor/island/shore/reflection reference are
in the source scene; the beach is a source reference for the later coast fixture,
not evidence that a wave renderer used it. Ordinary source import remains untested.

The separate recipes freeze what the later authored codec must express:

- `river-input-recipe.json`: six curved downstream XZ knots, positive varying
  widths/elevations/speeds/depths, explicit miter bound. Names match the reviewed
  detached WaterRiverInput/WaterRiverKnot units; that kernel is not an asset codec.
- `ocean-input-recipe.json`: authored mean waterline, real inland exclusion and
  a world-anchored stitched clip-level requirement. Finite substitute coverage
  cannot satisfy horizon/rebase acceptance. Independent lake/river ownership
  remains separate from ocean exclusions.
- `wave-reference-recipes.json`: isolated long24m versus short6m groups at80m
  depth, fixed oblique incoming swell and no mean current; five tracked shore
  crests between deep/shallow stations, at least four slowing/shortening/steepening/
  turning and then visibly spilling/producing foam; fixed30s calm/high-wind pair
  with swell unchanged; explicit missing-depth fallback/diagnostic requirement.
  These are intended inputs, not current APIs or loaded assets. Track an actual
  crest/phase owner and compare like definitions; group-envelope velocity must
  not be silently compared with phase/crest velocity. No new tolerances replace
  the shared criteria.
- `camera-routes.json`:30s shore-to-wide lake and ocean input routes plus exact
  canonical1m motion across a cell carry. Declared10Hz input points are not native
  render/tick evidence. The future driver must retain actual consumed pose,
  interpolation, canonical origin and phase; never flatten huge world locations
  to float or call requested time the completed Water tick.
- `lake-marks.json`: known wet, island and exterior input sites. Future gameplay,
  picking, visible boundary and underwater classification must share the actual
  prepared root, with at least10cm safe margins. No sampler result is fabricated.

## Blocking authoring schema

Sol5 confirmed that outdoor probes bind detached boundary/depth/wave kernels only.
No approved authored River/Ocean component or wave/depth/mask asset codec is
available. Sol3 owns that integration. Therefore full outdoor fixture completion
is blocked on those schemas. Finalize the declared recipe-to-codec mapping, produce
real combined outdoor scenes and asset dependencies, regenerate all pins, then
run actual codec/import/save/reopen/export. Do not promote these recipes as a
renderable River/Ocean project or mark the outdoor task complete from static lint.
The lake source can be reviewed independently but has not run natively here.

`candidate-files.json` proposes exact paths/hashes below Tests/Fixtures/Water/Coast
for parent review. All are held, not promoted. Generator/linter are optional test
utilities under Tests/Tools/Water. Parent owns install, native replay and acceptance.

## Reproduction and validation

Python3 standard library only, repository root:

```
python out/validation/water/sol-2-coast-fixture/GenerateCoastFixture.py --output <fresh-A>
python out/validation/water/sol-2-coast-fixture/GenerateCoastFixture.py --output <fresh-B>
python out/validation/water/sol-2-coast-fixture/LintCoastFixture.py --source <fresh-A> --repeat <fresh-B> --report <owned-report.json>
```

Static lint passed309 checks across26 generated files: exact independent bytes,
JSON, actual Lake enum/key shapes, hole containment, source OBJ indices/normals,
known wet/dry inputs, positive curved knot and conservative miter inputs, ocean
exclusion, wave direction/wavelength ordering, unchanged-swell/4of5 requirements,
route duration, exact canonical rebase delta and source hashes. This is neither
native codec/kernel execution nor shader/capability/image/export/solver proof.
All runtime behavior and full outdoor acceptance remain Unverified.
