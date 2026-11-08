# NASCAR 06 for macOS — experimental native port

An Apple Silicon port of NASCAR 06: Total Team Control using
[XboxXBERecomp](https://github.com/TGP482/XboxXBERecomp), the supplied Xbox game
files, a native SDL3 host, and a Metal renderer. The game code is recompiled to
ARM64; the original game assets remain in `game/`.

## Run

Open `build/NASCAR 06.app` and select this project's `game` folder in the picker.
The app is ad-hoc signed and includes SDL3. Shader translation currently uses
Homebrew `glslang` and `spirv-cross` at `/opt/homebrew/bin` (installed on this Mac).
This is a local development build, not a portable or notarized release.
New shaders compile on first use and can cause pauses; later launches reuse the
shader cache.

Normal app launches store logs, saves and cache in
`~/Library/Application Support/Nascar06/TotalTeamControl/`.
Explicit game-folder launches use their current working directory instead.

| Action | Keyboard |
| --- | --- |
| Start / pause | Enter |
| Menu directions | Arrow keys; T/G/F/H also map to up/down/left/right |
| Xbox A / B / X / Y | Z / X / C / V |
| Accelerate / brake | E / Q |
| Steer | A / D (left stick), or left/right arrows |
| Left stick | W A S D |
| Right stick / team communicator | I J K L |
| Back / black / white | Backspace / B / N |
| Stick clicks | 1 / 2 |
| Quit app | Escape |

PS5 DualSense and Xbox controllers use SDL's gamepad drivers on controller port 1.
Connect by USB or pair in macOS Bluetooth settings before or during play. The
first available controller takes player 1; unplugging it selects another connected
controller automatically. Physical USB/Bluetooth hardware still needs validation.

| Action | Xbox controller | PS5 DualSense |
| --- | --- | --- |
| Start / pause | Menu | Options |
| Back | View | Create or touchpad click |
| Xbox A / B / X / Y | A / B / X / Y | Cross / Circle / Square / Triangle |
| Accelerate / brake | RT / LT | R2 / L2 |
| Steer | Left stick | Left stick |
| Team communicator | Right stick | Right stick |
| Xbox black / white | RB / LB | R1 / L1 |
| Stick clicks | LS / RS | L3 / R3 |
| Menu directions | D-pad | D-pad |

Sticks have a rescaled dead zone to suppress drift and must center once after
connection before their input is accepted. D-pad directions override the left
stick on the corresponding axis to prevent conflicting menu navigation.
Keyboard controls remain
available while a controller is connected. In the opening prologue, I selects
car 24 and K initiates the team swap.

Audio now starts with 60 ms buffered and grows to at most 120 ms after underruns
to tolerate brief scheduling stalls. It logs underruns as `mac audio: underrun`
in the normal game log. Sustained stalls can still cause gaps.

## Verified and remaining work

The native app reaches menus, the prologue movie and Daytona driving. Cars,
asphalt, lane markings, grass, fences, grandstands, mirror and HUD render through
Metal. Team swapping, throttle, left steering, pause and resume have been exercised.
Moving race scenes measured roughly 17–22 FPS. The latest decoded-texture
cache improves the measured Daytona scene to about 23–25 FPS, compared with
roughly 4 FPS in the initial Metal implementation. This is scene-dependent and
not a sustained whole-game benchmark.

Click inside the game window before using the keyboard. Short taps can be missed;
use a slightly longer press if needed. This remains experimental. Audio fidelity,
save/load round trips, physical controllers, other tracks and complete game modes
are not yet validated. First-use shader compilation and remaining runtime or
rendering defects can interrupt play. See `reports/STATUS.md` for evidence and
known limitations.

## Build

Requirements: Apple command line developer tools, CMake, Ninja, Git, Python 3,
SDL3, glslang and SPIRV-Cross. Initial configure downloads Zydis and toml++.

```sh
bash scripts/analyze.sh
bash scripts/build-mac.sh
```

For host/runtime-only changes, reuse the existing generated guest archive:

```sh
bash scripts/build-mac-host.sh
NASCAR_MAC_BINARY=build/mac-host/nascar06_mac bash scripts/bundle-mac.sh
ctest --test-dir build/mac-host --output-on-failure
NASCAR_METAL=1 NASCAR_METAL_VERTEX=1 build/mac-host/nascar06_mac --test-scissors
```

Rebuild the guest after changes to game configuration, CPU headers or recompiler.
The generated guest contains 21,067 functions in 64 partitions, compiled with
`-O1`. Unsupported instructions and overlapping decodes remain unvalidated.

`config/game.toml` includes scanner output and hand-maintained fixes. The supplied
XBE has title ID `4541008B`, entry `0016073E` and XDK build 5849; signatures identify
173/243 functions and 11/12 data symbols. Missing signatures are not proof of use.

Local SDK changes cover macOS memory aliases/page granularity, thread and kernel
compatibility, I/O APC dispatch, suspended waits, graphics Reset, deferred device
state, palettes, clipping, fog, disabled texture stages and texture caching.
`patches/macos-headless.patch` contains the SDK diff; `sdk-revision.txt` records
its base revision. The Metal backend is in `src/mac/metal_renderer.mm`.

For an explicit diagnostic launch:

```sh
cd build/run
NASCAR_INPUT_TRACE=1 '../NASCAR 06.app/Contents/MacOS/nascar06_mac' ../../game
```

Set `NASCAR_METAL=0` for the slower software reference renderer, or
`NASCAR_METAL_VERTEX=0` to decode/shade vertices on CPU. Create `dump` or `snap`
in the runtime data directory for draw-state dumps or TGA snapshots.

### Optional edge smoothing

Set `NASCAR_FXAA=1` before launch to enable presentation-only FXAA on Metal:

```sh
cd build/run
NASCAR_FXAA=1 '../NASCAR 06.app/Contents/MacOS/nascar06_mac' ../../game
```

Omit the variable or set it to `0` for unfiltered output (the default).
FXAA smooths contrast edges in the displayed frame, including the HUD, so small
text can soften. It does not increase the game's internal resolution or replace
textures. Guest surface memory and raw diagnostic captures remain unfiltered.
It adds a GPU upload/filter/readback pass; a 640x480 flat-image check measured
about 0.5 ms per frame on Apple M3, not a race benchmark. In-game quality and
performance validation remain pending. `NASCAR_METAL_PERF=1` logs filter cost.
The known Dover sky/scene and particle defects remain unresolved.

Upstream licensing is in `sdk/LICENSE` and `sdk/THIRD_PARTY.txt`; bundled licenses
are included in the app. Game files and generated game code are local inputs,
not redistribution artifacts.
