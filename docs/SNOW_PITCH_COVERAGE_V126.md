# Snow pitch coverage v126

The reported remnants appearing on only one pitch half have a reproducible
shader admission defect. The Low left receiver was covered by the weather
allowlist, but both native Low right-half instances were not. This is compiled
material/source evidence, not a Switch render observation.

## Evidence

The retained, legally supplied `MI_Pitch_Low_R` and
`MI_Pitch_Default_night_Low_R` export payloads share SHA-256
`902e2ab6768804d805fd477a9083780c48214f16a454ccf1ca74924b9aa4da41`.
The members in the retained v125 pitch PAK verification tree are byte-identical.
Their diffuse UV includes a negative-U mirror; changing the texture binding in
the earlier phase correction did not change these shader bodies.

Before v126, the production material policy admitted 18 screen-colour variants
of the left Low material and zero of the right Low material. Every right-half
variant therefore bypassed `nxPitchWeather`. Earlier weather tests exercised
the parent Low material only, missing the overridden instance shader maps.

The emitted world-space noise itself has coverage on both halves. Sampling
85,470 points per half at 20 cm spacing gives 22.38% left and 27.20% right above
the existing snow mask threshold of 0.12. The missing half is not explained by
the fixed precipitation mesh, its camera anchor, or a one-sided noise field.

Local aggregate receipts are retained under `local-debug/snow-pitch-v126/`.
Cooked shader text and game payloads remain ignored and are not public fixtures.

## Correction

Seventeen exact normalized body fingerprints admit the 18 screen-colour
permutations shared by the two right-half instances. The same two non-screen
variants excluded on the left remain excluded on the right. Unreviewed shaders,
including a modified body with the same sampler names, remain outside the gate.

The new scope adds only the existing final Rainy surface colour and mist route,
using the same cached climate/light uniforms and reconstructed world position as
the left Low receiver. Rainy + Winter receives remnants; Rainy + Summer receives
wet patches. Fine and Cloudy keep their exact native right-half output. It does
not enable the broader mowing, cloud-shadow or roof-light rewrite for that
material. Existing Day and standard Night paths remain unchanged.

The native mirrored UV, diffuse/detail texture reads, line paint, alpha/depth,
and existing material lighting operations stay intact. No PAK, material cook,
particle mesh, texture, new render pass or runtime API changes are needed.
The correction ships in the NRO.

## Verification boundary

`tests/test_snow_pitch_coverage_v126.py` executes the actual `glShaderSource_pitch`
hook against both right instances and the existing Day/Night/Low parents. It
reverses the permitted inserts back to the complete original right-half body,
checks repeated/segmented/unreviewed source passthrough, and compiles original
and patched right variants in both clip spaces. The host math test exercises
each field half, camera rebasing, Summer/Winter, Day/Night, Fine/Cloudy identity,
paint preservation and out-of-pitch rejection. Proprietary fixtures and the
local GLSL compiler are optional and reported unavailable when missing.

The available local run passed all 29 distinct focused tests plus 628 existing
material subtests, with no missing-fixture skips. The new regression file passed
all five cases; its compile case checked 72 original/patched GLSL combinations.
The broader weather, mowing, lighting and uniform tests also passed. No native
or cooked material payload changed during this verification.

Switch acceptance still needs Rainy + Winter on both halves at the user's
selected graphics quality, including a replay/camera change, then a subsequent
Fine match. These host checks establish material reachability and source/math
correctness, not final driver appearance or frame time.
