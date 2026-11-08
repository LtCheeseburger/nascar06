# Graphics validation matrix

This matrix separates current-build observations from prior evidence. A rendered
menu or a short drive does not establish full-race or whole-mode compatibility.

## Build under test

- Apple Silicon Mac, Metal renderer with GPU vertex/pixel programs enabled by default.
- Host binary SHA-256: `aa670333ffc2a2a8e0289be8bb5b14db2f5197c0d3de2d060b7bbe0d12735dc4`.
- Bundled executable SHA-256 (after library-path rewrite/signing):
  `a7dcc4bd49d1748f5f8d00aa522b3b0c12ab40b4a05a92c1d4bc25bbf370ef68`.
- Current host copied into `build/NASCAR 06.app`; strict/deep signature check passed.
- Normal app launch; project `game` selected in native picker. Autosave declined.
- Normal runtime log: `nascar06-mac_018.log`; snapshot copied to `graphics-validation/live-session.log`.

## Results

This is a first validation pass, not a completed compatibility milestone. The
current build fails visual acceptance at Dover. Remaining rows are explicitly
unverified; the session was left paused in Dover practice.


| Area | Current result | Evidence / limit |
| --- | --- | --- |
| Runtime regressions | Pass, 8/8; Metal GPU checks pass | `graphics-validation-tests.log`, `graphics-validation-metal.log` |
| Native launch / folder picker | Pass | Current bundle reached startup |
| Autosave / new-game dialogs | Pass for navigation/rendering | No save round trip tested |
| Prologue loading UI | Defect | Loading-bar frame renders; fill missing; `graphics-validation/prologue-loading.png` |
| Prologue movie | Renders and advances | Multiple distinct movie frames observed; not evidence of live-world rendering |
| Daytona live driving | Reached; defects observed | Team swap to 24, throttle, traffic, HUD, textured world and mirror; `graphics-validation/daytona-driving.png` |
| Daytona full race / results | Not tested | Requires finish and return to menu |
| Dover daytime | Reached practice; visual failure | Jeff Gordon, NEXTEL Cup, Rookie, Dash 4%, unlimited fuel/tires on, visual-only damage, yellows off. Black sky and large black scene shapes; `graphics-validation/dover-practice.png` |
| Remaining tracks | Not tested | Short oval, intermediate, road course and a second superspeedway remain |
| Camera changes / mirror | Several views reached; visual failure remains | Black-button cycling changed chase distance and switched to car-hidden forward views; Dover screenshots 1–3. Mirror updates. Cockpit/rear-view coverage not established |
| Pit lane / collisions / smoke / shadows | Smoke and wall sparks observed; defect | Dark rectangular backing around some sparks. Pit lane and shadows not assessed |
| Race Now / practice | Reached and drove Dover practice | Pre-race, practice, camera changes and pause observed |
| Qualifying / full Race Now race | Not tested | No completed race/results claim |
| Career / season / challenges | Not tested | Include transitions and finish/results |
| Save/load round trip | Not tested | Separate from graphics compatibility |
| Physical controller / audio fidelity | Not assessed | Separate device/listening checks |

## Acceptance procedure for each track

Record track, mode, driver, settings, renderer flags and executable hash. Load the
track, start driving, inspect track/car textures, fences, grass, stands, HUD,
mirror, shadows and transparent effects. Cycle supported cameras; pause/resume;
enter pit lane; exercise traffic/collisions. Finish a short race, inspect results,
and return to the main menu. Retest after changing track to catch reused surface
and texture allocations. Attach screenshots and logs for failures.

For timing runs use `NASCAR_METAL_PERF=1`, record cold/warm shader-cache state,
and report frame-time median/p95/max separately from screenshots and FPS estimates.
Do not label a benchmark without timing logs as a performance pass.


## Defects observed in this run

- Loading-bar fill remains missing on title/prologue loading screens.
- Some wall-contact spark sprites show dark rectangular backing. Visible in
  `graphics-validation/daytona-driving.png`; root cause not established.
- Pause background alternated between the frozen world and black while moving
  through pause menu entries. `graphics-validation/pause-background-black.png`.
  The dialog itself stayed readable, and resume returned to live rendering.
  Do not assume this is caused by the recent changes without a comparison run.

- Dover was selected as a daytime MBNA RacePoints 400 event. Pre-race and
  practice nevertheless show a black sky and large black shapes intruding over
  the stands/scene. This persists across several camera views. See
  `graphics-validation/dover-prerace.png`, `dover-practice.png`, and camera 1–3.
- Return to Pit was selected in practice and a transition occurred; subsequent
  observation returned to driving rather than a stable pit menu. Pit-service
  correctness is unverified (`dover-after-return-to-pit.png`).

## Next validation gate

Reproduce the Dover black sky/scene shapes and particle backing in a CPU-vertex
comparison and collect draw-state captures. Fix the confirmed renderer defects,
then rerun this matrix before claiming wider track compatibility. Finish/results,
long-session memory and the remaining tracks/modes still require validation.
No FPS improvement claim is made from this normal-launch session; timing
instrumentation was not enabled for it.
