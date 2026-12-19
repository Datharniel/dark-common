# dark-common

By **Daniel Andrade** ([Datharniel](https://github.com/Datharniel)).

Code shared by Datharniel's audio apps, so a fix in one is a fix in all:

| App | Repository | Uses |
| --- | --- | --- |
| Dark Prowler | `guitar-gear` | its pedals and pedalboard (`dark/pedals`, all but Copycat and Alley), the tuner, Biquad, MIDI footswitches (MidiEvent, MidiSource, switch modes, expression pedal), its shared footswitch names (`dark::prowler`), OutputGuard, TapTempo, SpscQueue, supportFolder |
| Dark Pride | `dark-pride` | the tuner, MIDI footswitches, Dark Prowler's footswitches (`dark::prowler`), TapTempo, SpscQueue, isFinite; the web interface's hardware (`ui/`) |
| Dark Growl | `dark-growl` | the pitch detector (auto-tune), sanitise, supportFolder; the web interface's hardware (`ui/`) |

## What's here

| File | What it is |
| --- | --- |
| `src/dark/dsp/PitchDetector.h`, `.cpp` | The pitch of one voice or string: YIN by FFT, a refinement in double precision, an octave check (a fundamental weaker than its 2nd harmonic isn't taken an octave up). Real-time safe. Settings for the tuner (30 Hz to 1.5 kHz; low notes measured again over four periods) and for a singing voice (the auto-tune: 20 ms windows, lenient on a voice's shallower dips). |
| `src/dark/dsp/Tuner.h`, `.cpp` | The tuner: `TunerInput` (audio thread: filter, decimate to about 24 kHz, a lock-free ring), `TunerReading` (note and cents against A4), `TunerReader` (what a screen shows: steady, never a wrong note: mains hum isn't a note, a string fading into the hum or noise lets go, a peg turned while it rings is followed into the next note). |
| `src/dark/dsp/Biquad.h` | RBJ filters in double precision (shelves, peak, high/low-pass), updatable on the audio thread. |
| `src/dark/midi/MidiEvent.h`, `.cpp` | One MIDI message as plain data (from a `juce::MidiMessage` or raw bytes), as a footswitch reads it (press, release), and as a MIDI monitor shows it. |
| `src/dark/midi/Footswitch.h`, `.cpp` | MIDI control: `MidiSource` (which PC, CC or note, on which channel: match, learn, save as JSON), the four switch modes (*Every message*, *Above 0 = on*, *Toggle on every message*, *Toggle on press*) and what each does to a one-shot or an on/off target, the mode a newly learned button gets, the expression pedal's calibrated position, and the filter for controllers that send each press twice. |
| `src/dark/midi/ProwlerFootswitches.h`, `.cpp` | `dark::prowler`: Dark Prowler's footswitches that other apps take over (Tap, the looper's four, the drums' two). Dark Prowler writes their target names from here into its Settings.json, and Dark Pride reads them back with `readFootswitches`, so neither can rename one alone. |
| `src/dark/dsp/SafeAudio.h` | `isFinite` (safe under fast-math), `sanitise` (NaN and infinity become silence) and `OutputGuard` (the last protection before the output: a bad block is silenced, every sample is clamped just under 0 dBFS). |
| `src/dark/util/SupportFolder.h` | `supportFolder("DarkPride")`: an app's folder for presets and settings (`~/Library/Application Support/<name>`, `%APPDATA%\<name>` on Windows). |
| `src/dark/util/TapTempo.h` | Taps to BPM (the last four intervals; each app sets its range and the pause that starts again). |
| `src/dark/util/SpscQueue.h` | A lock-free queue between two threads (audio and message), fixed size, never allocates. |
| `src/dark/pedals/` (optional, see below) | Dark Prowler's pedals, for every app: `Pedal.h` (the interface: prepare, parameters in a fixed order, process in place on one or two channels, latency, tail, trails, the looper's calls), `PedalDsp.h` and `ReverbBlocks.h` (smoothing, TPT filters, cubic delay lines, LFO, 4x oversampling, trails, the reverb tanks), the 25 pedals (`Pedals.h`: compressor, boost, overdrive, distortion, fuzz, wah, gate, chorus, phaser, flanger, tremolo, vibrato, digital, tape and analog delays, reverb, graphic EQ, volume, octaver, pitch shifter, looper, transparent drive, envelope and opto filters, attack-decay) and `PedalCatalog.h` (each pedal's key, names, switch, controls with Dark Prowler's IDs, and its factory). Every pedal works in mono or stereo. An app builds its own catalog from these and adds its own pedals; Dark Prowler's Copycat (NAM) and Alley (IR) stay in Dark Prowler until the amp engine moves here. |
| `src/dark/pedals/Pedalboard.h`, `.cpp` (optional, with the pedals) | The pedalboard that runs them, for any app: `BoardLayout` (which units are on the board, in which of two zones and order: plain data for the audio thread) and `Pedalboard` (the app numbers its units, up to 120, and gives a factory for each; 10 ms bypass crossfades with the dry path delayed by the pedal's latency, trails, latency reported only for the units in use, layout changes faded out and in over 5 ms). An app with one zone uses `post` only. Dark Prowler derives its own from these (pedal types and copies, preset keys). |
| `src/dark/drums/` | Dark Prowler's synthesized drum kit (Purrcussion): `DrumPattern.h` (a groove bar and a fill bar on a grid of up to 8 beats x 6 steps, four hit strengths, swing; plain data for the audio thread) and `DrumKit` (kick, snare, hats, ride, crash, china, three toms from sines, noise, six-square metal and a click, in a small room). No allocation after `prepare`. Dark Prowler still has its own copy; Dark Familiar plays these. |
| `src/dark/dsp/SmallBlocks.h`, `NoiseGate.h` | Small blocks the pedals use (DC blocker, `sameFloat`...) and Dark Prowler's fast noise gate (detects on any signal, hysteresis, a hold for low notes). |
| `ui/` | The web interface shared by Dark Growl and Dark Pride (React + TypeScript): `hardware.css` (the case, brushed plates and screws, keycaps, LEDs, 3D knobs, LED meters, switches, dropdowns), its textures and font in `assets/`, `Knob.tsx` (the knob's drawing and feel), `Meter.tsx`, `Segmented.tsx` and `bridge.ts` (talking to JUCE). Each app sets its colours in `:root` and imports these as `@dark/ui/...` (see below). |
| `tests/` | Their tests, in Catch2. Each app runs them in its own test program, and `CMakeLists.txt` runs them on their own. |
| `tools/voice-bench.cpp` | Measures the pitch detector with the voice's settings on synthetic singing (vowels, vibrato) and unvoiced sounds, with the time per call. |
| `tools/tuner-bench.cpp` | Measures the tuner's needle on guitar-like plucks (hum, quiet notes, stretched strings...): run it before and after changing the tuner. How to build it is at its top. |

Everything is in `namespace dark` and included as `#include "dark/dsp/Tuner.h"`. It needs `juce_core`, `juce_audio_basics` and `juce_dsp` (each app has JUCE).

## Running the tests on their own

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release   # fetches JUCE and Catch2 (the apps' versions)
cmake --build build -j8 && ./build/DarkCommonTests
```

With JUCE and Catch2 already on disk: add `-DDARK_JUCE_DIR=... -DDARK_CATCH2_DIR=...`.

On GitHub they run on every push and pull request (`.github/workflows/tests.yml`).

`tools/ui-smoke.mjs` is the apps' UI smoke test: it opens a built `ui/dist/index.html` in Chromium and checks it draws, with no errors (their CI runs it after the UI build).

## In an app

Added as a git submodule:

```bash
git submodule add https://github.com/Datharniel/dark-common.git libs/dark-common
```

In the app's `CMakeLists.txt`:

```cmake
include(libs/dark-common/dark-common.cmake)
dark_common_add_to(MyApp)                              # the shared sources and the include path
target_sources(MyAppTests PRIVATE ${DARK_COMMON_TESTS}) # the shared tests, with the app's own
```

The pedals are optional, because they need [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) (MIT; the Savanna reverb's Shimmer). Add Stretch and its Linear library as pinned submodules (Dark Prowler's commits: Stretch `88061fd`, Linear `7bb1c8f`), `add_subdirectory` them (Linear first), then:

```cmake
dark_common_add_pedals_to(MyApp)                              # the pedals' sources; links signalsmith-stretch
target_sources(MyAppTests PRIVATE ${DARK_COMMON_PEDAL_TESTS}) # their tests
```

A change to a pedal changes the sound in every app that uses it, and Dark Prowler's saved projects: keep the parameter IDs, their order and their ranges, and check the sound before and after (Dark Prowler's `dsg_render`).

In the app's web interface (`ui/`), `vite.config.ts` points `@dark/ui` at `../libs/dark-common/ui` (and dedupes React, so the shared files use the app's copy), and `tsconfig.json` has the same path. `bridge.ts` imports JUCE's own page library, `@juce-framework/webview` (JUCE 9: `libs/JUCE/modules/juce_gui_extra/native/typescript/webview-interop`, a `file:` dependency of the app's `ui/package.json`); the app's `vite.config.ts` dedupes it and its `tsconfig.json` maps it to `./node_modules/@juce-framework/webview`, so the shared file uses the app's copy. Then:

```ts
import { ValueKnob } from "@dark/ui/Knob";
```

```css
@import "@dark/ui/hardware.css"; /* first, then the app's :root colours and layout */
```

## Fixing something here

1. Fix it here, with a test in `tests/`, and push.
2. In each app: `git -C libs/dark-common pull origin main`, then commit the submodule (`git add libs/dark-common`). Its tests run in that app's test program, so a fix that breaks an app shows up there.

The apps pin a commit of this repo (that's what a submodule is), so nothing changes in an app until it's updated on purpose.

## Licence

Copyright © 2026 Daniel Andrade (Datharniel). GNU Affero General Public License v3.0, like Dark Prowler (see `LICENSE.md`). An app that includes this code is under the AGPL too when it's distributed.

[NOTICE.md](NOTICE.md) adds two terms: software that includes this code must keep the credit "Includes dark-common by Daniel Andrade (Datharniel)" with a link to this repository, and modified versions must say that they are modified. To use the code in a closed-source or commercial product, ask for a commercial licence (see [NOTICE.md](NOTICE.md)).
