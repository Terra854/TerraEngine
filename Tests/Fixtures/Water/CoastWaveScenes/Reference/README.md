# Original Coast depth/wave references

Status: **authored source asset and exact pending codec payloads only**. No scene import, registry generation, prepared wave owner, native camera, crest, foam or GPU observation is generated.

`Assets/ShoreCrossX.tewaterdepth` uses the parent's exact seven-key JSON decoder envelope: schemaVersion, assetId, width, height, canonical origin, sampleSpacingMetres and row-major depthMetres. The241x161 grid spans worldX -200..40 and worldZ -80..80 at1m spacing. Every value is strictly positive; each integer profile knot is represented exactly. Depth decreases toward world+X through25m/20m/5m/1.2m/0.2m and remains0.2m in the inland padding. Z rows are identical. The grid is world-axis X/Z, not camera or incident-wave rotated coordinates. The prepared body is explicitly identity rotation/yaw, origin zero. Inland geometry is an independent Ocean dry exclusion; positive depth padding does not create wet land.

`Components/*.WaterBodyComponent.json` are actual authored payload shapes matching Sol6's frozen `waves` codec proposal, not metadata-filled pretend scenes. The nested waves object has exactly its nine required fields, with band implied by swell/wind arrays and no invented native phase/generation. These payloads require parent promotion of that codec. `shoreDepthAsset` remains null in every payload. `asset-link-after-import.recipe.json` is the only requested link: real typed importer registration must provide the matching source UUID, real content generation and actual prepared field. There is no fake `.meta`, cached asset, ResourceManager entry or guessed generation. Until link admission succeeds, shore scenes use explicit uniform fallback and are **ineligible for depth-transformation acceptance**.

The independent deep controls each contain one +X harmonic source, depth80m, zero mean current and no wind. Angular frequency is derived as authored input from requested wavelength24m or6m using omega²=gk*tanh(kh), with g9.80665 and k2π/wavelength. This is an input conversion, not an observed dispersion result. Current codec has harmonic components but no packet envelope; compare actual crest phase speed, and keep envelope/group speed Unverified unless a genuine supported envelope producer exists.

The shore test uses the same24m reference wavelength at25m reference depth and a +X-positive oblique direction(cos30°,sin30°), so refraction toward the world+X contour normal is meaningful. The separate normal-incidence control uses(1,0). Calm/windy share identical swell, dormant wind rows, depth and camera; only windEnabled changes. An additional ambient-still control retains dormant rows with still=true. No wind-speed field exists in this codec: the15m/s vector is an unbound recipe intention and must never be reported as applied by these settings.

`camera-references.json` supplies fixed canonical near-shore, crest-close, wide-shore and independent deep views. Declared resolution/FOV/far plane are input controls, not consumed viewport facts. `five-crest-marks.json` supplies five repeated phase ordinals, with fixed deep/shallow cross-sections and alongshore marks. Actual native crest IDs, ticks, frames and gradients remain null. Bind each ordinal to the actual immutable source phase anchor/unwrapped component phase; frame proximity or successive image peaks cannot establish the same crest. At least4of5 must independently show slower/shorter/steeper/turned progression and actual spill/foam. None is asserted by these authored marks.

Native acceptance still needs exact body/component/authored/resource generation, effective waves+depth and Water epoch/tick, actual current/accepted previous owner, canonical camera pose and normal output frame/target/settings, queue acceptance+covering completion and image/query sampling at matching time. Missing field coverage/asset input must report actual fallback diagnostics. GPU/query parity, horizon/clip continuity, crest transformation, breaking/foam, wind whitecaps and phase/group propagation remain Unverified until measured.

Reproduce and lint from repository root:

```powershell
python out/validation/water/sol-2-coast-wave-fixture-draft/prepare.py
python out/validation/water/sol-2-coast-wave-fixture-draft/check.py
```

These commands only write ignored fixture data. Static lint mirrors checked schema/range rules and verifies deterministic bytes; it is **not execution of the C++ decoder, cooker, wave kernel or renderer**. Source pins record precisely which current decoder and draft codec were inspected. Parent owns promotion, actual parser/cooker tests, install, registration and native launches. No planning artifacts or tracked sources were edited.
