# Verified bring-up result

- Host: Apple Silicon macOS, AppleClang 17.
- Upstream base: `91146ff6e2a218b19c1109dc665d06020472ab57`.
- Built native ARM64 scanner, recompiler, 64-partition guest library and headless host.
- Game: title `4541008B`, XDK 5849, entry `0016073E`.
- Signature scan: 173/243 functions, 11/12 data symbols.
- Analysis after startup correction: 21,067 functions, 689 jump tables;
  unsupported instructions and 249 overlapping decodes remain unvalidated.
- Memory smoke test passed: physical alias coherence, adjacent 4 KB guest-page
  preservation, zeroing on recommit, complete host-page decommit and recommit.
- First boot: unknown indirect function `001FC738`.
- Added that actual startup target to `config/fixes.toml`, regenerated and rebuilt.
- Implemented kernel export 232 (`NtUserIoApcDispatcher`); success, failure,
  informational status, register preservation and stack cleanup tests pass.
- Added native SDL window, keyboard/controller polling and audio output.
- Corrected the reference renderer's P8 palette handling; title, loading screens,
  startup dialogs and prologue movie visibly render in color.
- Keyboard Start/A confirmations advance Autosave and New Game dialogs.
- Identified graphics Reset at `002AF020`; host Reset avoids a crash in the
  original Xbox GPU implementation during track loading.
- Reached the Daytona prologue driving sequence. HUD and game timer run, but
  world geometry is black/missing; this is not playable yet.
- Added guest device index-buffer/base-vertex synchronization, right-stick
  keyboard controls and on-demand draw-state dumps. Index synchronization alone
  did not restore the world. `build/run/cap/draws_03492.txt` captures a race frame
  with populated shaders, constants and vertex data.
- Reproduced suspended waiters consuming an event token in a failing test;
  corrected the wait loop to defer consumption until resumed.
- Corrected exclusive scissor clipping and added a pixel-level regression test.
  All four runtime tests (memory, APC completion, suspended waiter, scissors)
  pass in `build/mac-host`. Race validation of clipping is in progress.
- Guest optimization is now `-O1`; movie presentation improved from roughly
  18 FPS to 30 FPS. The incomplete race scene runs roughly 5 FPS.
- App bundle includes SDL3 and licenses; ad-hoc signature verifies. Finder
  launch with the native game-folder picker reaches the title and prologue.
- Full homogeneous clipping restored grandstands, the mirror and cars. Scalar
  vertex-fog output now matches the SDK shader translator; its pixel test passes.
- Added an opt-in Metal renderer (`NASCAR_METAL=1`) using CPU vertex decoding
  and SDK HLSL pixel shaders translated with glslang and SPIRV-Cross. GPU pixel
  tests pass for inclusive/exclusive scissors, fog, texture sampling and stencil
  comparisons. Full-game Metal menus render correctly.
- In the first Metal race build, selecting car 24 with I and swapping with K
  works. Throttle E reached a visible 174 MPH. Race performance was about 4 FPS;
  a profile identified repeated texture hashing as a major cost. The optimization
  and stencil implementation are awaiting full-game validation. Asphalt remains
  black in the first build, so this is still not a playable port.
- Caching texture hashes improved the same scene to about 8–9 FPS. Batching
  draws into one Metal render pass improved it to roughly 12 FPS.
- Added optional GPU vertex-program translation (`NASCAR_METAL_VERTEX=1`).
  Rendering regression checks now pass with both vertex and pixel programs on
  Metal, including alpha rejection and disabled texture stages.
- Reproduced a disabled-texture bug on CPU and GPU: a NONE stage returned alpha
  one and overwrote the track shader's preceding layers with black. Corrected
  NONE to RGBA zero, matching section 3.8.13.1.1 of the NVIDIA
  [texture shader specification](https://registry.khronos.org/OpenGL/extensions/NV/NV_texture_shader.txt).
  Failing before-fix logs are `disabled-texture-before.log` and
  `metal-disabled-texture-before.log`. Full-game validation confirms asphalt,
  lane markings, grass, fences and cars are restored.

- Enabled Metal vertex and pixel programs by default for normal app launches.
- Persistent decoded textures and cached RGBA hashes reduce repeated decoding.
  Texture mutation between frames is covered by CPU and Metal pixel checks.
  Log `nascar06-mac_005.log` in normal app data shows successive 60-frame
  intervals of about 2.4–2.7 seconds in the Daytona scene (roughly 23–25 FPS).
  This includes an idle/lost-race scene and is not a full-race benchmark.
- Navigated from prologue loss through the main menu into Race Now, selected
  Jeff Gordon and Daytona, and reached the pre-race menu.
- Fixed XInput packet comparison to compare controller fields rather than
  struct padding. A focused check reproduced unequal padding for equal reports
  and verified genuine button/trigger/stick differences still compare unequal.
- Latest four CTest checks pass; full Metal vertex/pixel regression passes;
  the bundled app's ad-hoc signature verifies.

The app is a local experimental build. Shader translation requires Homebrew
`glslang` and `spirv-cross` at `/opt/homebrew/bin`; new shaders can pause gameplay.
Normal-launch data is under
`~/Library/Application Support/Nascar06/TotalTeamControl/`; explicit diagnostic
launches use their working directory (usually `build/run`).

Latest build also verified swapping, throttle, steering away from the wall, and
pause/resume. Moving scenes in `mac-final-console.log` took roughly 2.7–3.5
seconds per 60 frames (17–22 FPS); one busier interval took 4.5 seconds.
Input trace records both stick and trigger press/release transitions.

Remaining validation: sustained race completion, reliable menu behavior,
audio fidelity, save/load round trips, other tracks/modes, physical gamepads.
Known renderer limitations include CPU/GPU copy synchronization, partial clears,
depth-memory synchronization and full-race memory behavior (see subsequent fixes below).
No complete-game compatibility claim is made.


### Audio buffering and PS5/Xbox controllers (2026-10-31)

- Mac audio now prefills six 10 ms blocks before resuming the output device,
  refills the full deficit, and requests high output-thread priority. An empty
  queue increases buffering by 20 ms, capped at 120 ms. Queue errors are logged.
  Queue depth is checked after mixing too, catching stalls while acquiring the
  guest mixer lock. This addresses scheduling-related choppiness; it does not
  establish that every in-game audio artifact is fixed.
- Enabled SDL HIDAPI PS5/Xbox drivers and enhanced reports before initialization.
  Added reconnect/fallback selection, rescaled stick dead zones, clamped analog
  triggers, and a DualSense touchpad Back alias. Idle sticks preserve keyboard
  controls. Existing standard face/shoulder buttons and rumble remain supported.
- `mac_controls` uses SDL virtual DualSense/Xbox devices to verify input mapping,
  trigger/stick ranges, dead zones, keyboard coexistence, second-device takeover,
  disconnection, and reconnection. These are simulated devices, not physical
  USB/Bluetooth validation.
- `mac_audio` uses the actual output worker with SDL dummy audio and injects a
  100 ms mixer stall. It verifies continued rendering, the 60 ms prefill, and
  detection/recovery with an 80 ms target. Evidence is in
  `build/mac-host/test-logs/mac-audio_001.log`; the stall was detected at 0.169 s.
- All six CTest checks passed. Build/test output is in
  `reports/audio-controller-build.log`. Real-device listening and controller
  hardware testing remain pending.


### Menu direction conflict fix (2026-10-31)

- D-pad presses now replace conflicting keyboard directions and neutralize the
  left-stick axis while the digital direction is held. This prevents analog Up
  defeating D-pad Down. Added symmetric Up/Down regression coverage.
- Increased the rescaled stick dead zone to 7849 and require each axis to
  center once after connection/reconnection before sending analog input. A
  virtual-controller test verifies stuck initial Up is blocked, D-pad Down
  works, and normal stick input resumes after centering.
- Reset keyboard state on focus loss and log digital/vertical direction
  transitions with the keyboard's contribution, even without input tracing.
- A read-only live probe of the connected DualSense, with the game's SDL hints,
  reported a neutral D-pad and left stick; right Y was 899 (inside the dead
  zone). The reported continuous in-game Up was not reproduced on hardware.
  Regression coverage addresses conflicting input and startup stick deflection;
  confirmation in the user's menu remains necessary.
- Six CTest checks pass; see `reports/dpad-fix-build.log`.


### Ghost menu input: disconnected ports (2026-10-31)

The initial D-pad-priority change did not resolve the reported scrolling.
A live trace of the title input conversion at 00187570 showed both clean reports
and garbage stick values on absent devices. `XInputOpen` was returning non-null
handles for disconnected ports 2–4. The title subsequently ignored failed
`XInputGetState` reads and converted stale stack bytes into menu input.

`XInputOpen` now returns null when `input::Poll(port).connected` is false.
The new `game_input` test reproduced the defect before the fix:
`Disconnected controller port 2 incorrectly opened: B0010000` (see
`reports/disconnected-pad-before.log`). It verifies all absent ports reject
opening, then runs the real guest input routine with neutral/Down/Up/release
reports and checks the resulting digital masks and neutral stick values. It
uses the title's actual digital-byte offset 16 and report size 28.
All seven checks pass (`reports/disconnected-pad-tests.log`).

The missing loading-bar fill was observed on title and prologue loading screens.
A bounded draw capture is in the normal runtime data directory's `cap` folder.
This rendering issue is still under investigation.

The loading-bar fill is absent with both the CPU reference renderer and Metal
in a title-loading-screen comparison. No rendering fix has been applied for it.
The temporary CPU diagnostic bundle is not the normal game app.

## Graphics correctness: depth surface ownership

Metal now keys depth/stencil attachments by the guest depth surface address,
independently of the color render target, and restarts the render encoder when
that attachment changes. Added pixel regressions for sharing stencil between
color targets, isolating distinct depth surfaces on one color target, and
switching attachments while draw commands are pending. Existing partial/masked
clear checks cover explicit rectangles and viewport-limited clears.

The host build and all eight CTest checks passed. Metal pixel checks also passed
on Apple M3 with GPU access outside the sandbox. Full-race validation remains
outstanding. CPU/GPU copy synchronization, guest depth-memory readback/upload,
and missing or mismatched depth-surface behavior still need work; this does not
complete the rendering-correctness milestone.


## Graphics memory: bounded Metal texture cache

Decoded GPU images now use least-recently-used eviction with a 256 MiB
allocated-texture budget and a 2,048-entry limit. Hits refresh recency; textures
larger than the budget can be drawn without cache retention. Accounting uses
Metal allocatedSize, including cube texture storage. Pending command buffers
retain their encoded resources until completion, independently of cache eviction.

The GPU diagnostic checks byte-driven eviction, recency, duplicate replacement,
entry-count limits, oversized bypass and 10,000 simulated texture-key updates.
These are cache-policy checks, not a full-race memory benchmark. Render targets,
depth surfaces, shader/pipeline caches, CPU decoded images, and in-flight resources
are outside this budget. Long-race process/GPU memory measurement remains pending.

Validation: host build and all eight runtime checks passed; updated cache-policy
and Metal pixel regressions passed on Apple M3. App bundle not rebuilt.

## Graphics performance: reusable Metal uploads

The saved race profile (`reports/metal-full-performance.txt`) includes repeated
Metal buffer allocations. Draws previously allocated vertex, index, draw-constant
and optional guest vertex-constant buffers individually. They now use aligned
slices of reusable 4 MiB shared-buffer pages, retaining at most 16 pages (64 MiB).
Offsets reset only after command-buffer completion. Oversized uploads and pool
overflow use temporary command-retained buffers rather than growing the pool.

On Apple M3, a focused 5,000 x 4 KiB upload benchmark measured 14.812 ms for
individual allocations versus 3.038 ms pooled, with 5,000 versus 5 allocations.
This measures CPU upload preparation, not whole-race FPS. Checks cover payload
preservation, GPU copies from nonzero offsets, reuse after completion, oversized
bypass and pool overflow. All eight runtime checks and Metal rendering checks
with GPU and CPU vertex paths passed. The app bundle has not been rebuilt.

Set `NASCAR_METAL_PERF=1` for shader compilation duration, per-flush GPU wait
and upload allocation counts, and 120-frame median/p95/max presentation intervals.
Logging is opt-in because it can affect timing. First-use shader translation is
still synchronous. Full-race before/after FPS and frame-time measurements,
shader prewarming and remaining draw/texture processing bottlenecks are pending;
the consistent-performance milestone is not yet complete.


## Broader graphics validation: first live pass

Rebuilt/ad-hoc signed the normal app bundle from the latest host (depth-surface,
texture-cache and upload-pool changes). Strict/deep signature verification,
all eight runtime checks and Metal GPU diagnostics passed. Normal launch and
unsaved navigation reached the Daytona prologue and then Race Now Dover daytime
practice. Team swapping, throttle, pause/resume, mirrors, traffic, smoke, wall
sparks and multiple camera views were exercised.

Visual acceptance failed: missing loading fill, dark rectangular spark backing,
intermittently black pause background, and black daytime sky/large black scene
shapes at Dover. Roots and regression status are not yet established. Evidence,
build hashes, screenshots, copied log and explicit untested scope are recorded in
`reports/GRAPHICS_VALIDATION.md`. The app was left paused in Dover practice.
Full-race completion/results, remaining tracks, qualifying and complete modes
are still unverified. This is not completion of roadmap item 4.


## Visual enhancements: optional presentation FXAA

Added `NASCAR_FXAA=1` (default off). A Metal compute pass filters the final display
image after raw guest readback, before handing it to SDL. Guest surface writes,
render-target sampling, copies and raw diagnostic captures stay unfiltered.
Filter textures are reused until output dimensions change. Allocation or GPU
failure falls back to the original display image. This is edge smoothing at the
existing resolution; internal resolution scaling and replacement textures are
not implemented. HUD text may soften because the filter covers the full image.

All eight runtime checks passed. Apple M3 GPU checks verify diagonal edge
smoothing, exact flat-color/alpha preservation, unchanged default output, the
explicit enabled path, odd dimensions, resize handling, and existing Metal pixel
regressions with GPU and CPU vertex programs. Warm 640x480 flat-frame filtering
(upload, compute, wait and readback) measured 0.512–0.555 ms/frame over 10 frames;
this is not whole-race performance. Logs: `graphics-fxaa-build.log`,
`graphics-fxaa-enabled.log`, `graphics-fxaa-disabled.log`.

Updated the normal app bundle and verified its strict/deep ad-hoc signature.
In-game FXAA appearance and frame times remain unvalidated. The known Dover
black sky/scene shapes, loading fill, particle backing and pause-background
issues remain unresolved; the visual-enhancement roadmap item is only started.
