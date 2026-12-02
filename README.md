# dark-common

Code shared by Datharniel's audio apps, so a fix in one is a fix in all:

| App | Repository | Uses |
| --- | --- | --- |
| Dark Prowler | `guitar-gear` | the tuner (and its pitch detector), Biquad |
| Dark Pride | `dark-pride` | the tuner (and its pitch detector) |
| Dark Growl | `dark-growl` | the pitch detector (auto-tune) |

## What's here

| File | What it is |
| --- | --- |
| `src/dark/dsp/PitchDetector.h`, `.cpp` | The pitch of one voice or string: YIN by FFT, a refinement in double precision, an octave check (a fundamental weaker than its 2nd harmonic isn't taken an octave up). Real-time safe. Settings for the tuner (30 Hz to 1.5 kHz; low notes measured again over four periods) and for a singing voice (the auto-tune: 20 ms windows, lenient on a voice's shallower dips). |
| `src/dark/dsp/Tuner.h`, `.cpp` | The tuner: `TunerInput` (audio thread: filter, decimate to about 24 kHz, a lock-free ring), `TunerReading` (note and cents against A4), `TunerReader` (what a screen shows: steady, never a wrong note: mains hum isn't a note, a string fading into the hum or noise lets go, a peg turned while it rings is followed into the next note). |
| `src/dark/dsp/Biquad.h` | RBJ filters in double precision (shelves, peak, high/low-pass), updatable on the audio thread. |
| `tests/` | Their tests, in Catch2. Each app runs them in its own test program. |
| `tools/voice-bench.cpp` | Measures the pitch detector with the voice's settings on synthetic singing (vowels, vibrato) and unvoiced sounds, with the time per call. |
| `tools/tuner-bench.cpp` | Measures the tuner's needle on guitar-like plucks (hum, quiet notes, stretched strings...): run it before and after changing the tuner. How to build it is at its top. |

Everything is in `namespace dark` and included as `#include "dark/dsp/Tuner.h"`. It needs `juce_core` and `juce_dsp` (each app has JUCE).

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

## Fixing something here

1. Fix it here, with a test in `tests/`, and push.
2. In each app: `git -C libs/dark-common pull origin main`, then commit the submodule (`git add libs/dark-common`). Its tests run in that app's test program, so a fix that breaks an app shows up there.

The apps pin a commit of this repo (that's what a submodule is), so nothing changes in an app until it's updated on purpose.

## Licence

GNU Affero General Public License v3.0, like Dark Prowler (see `LICENSE.md`). An app that includes this code is under the AGPL too when it's distributed.
