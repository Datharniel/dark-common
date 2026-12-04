# Code shared by the Dark apps (Dark Prowler, Dark Pride, Dark Growl, and the newer ones).
#
# In an app (this repo as a submodule, e.g. at libs/dark-common):
#
#     include(libs/dark-common/dark-common.cmake)
#     dark_common_add_to(MyTarget)                         # the shared sources, and #include "dark/..."
#     target_sources(MyTests PRIVATE ${DARK_COMMON_TESTS}) # its tests, in the app's own Catch2 test program
#
# The target must already have juce_core, juce_audio_basics and juce_dsp (every app has JUCE); the tests need Catch2 v3.

set(DARK_COMMON_DIR "${CMAKE_CURRENT_LIST_DIR}")

set(DARK_COMMON_SOURCES
    "${DARK_COMMON_DIR}/src/dark/dsp/PitchDetector.cpp"
    "${DARK_COMMON_DIR}/src/dark/dsp/Tuner.cpp"
    "${DARK_COMMON_DIR}/src/dark/midi/MidiEvent.cpp"
    "${DARK_COMMON_DIR}/src/dark/midi/Footswitch.cpp"
    "${DARK_COMMON_DIR}/src/dark/midi/ProwlerFootswitches.cpp")

set(DARK_COMMON_TESTS
    "${DARK_COMMON_DIR}/tests/PitchDetectorTests.cpp"
    "${DARK_COMMON_DIR}/tests/TunerTests.cpp"
    "${DARK_COMMON_DIR}/tests/MidiTests.cpp"
    "${DARK_COMMON_DIR}/tests/SafeAudioTests.cpp"
    "${DARK_COMMON_DIR}/tests/UtilTests.cpp")

function(dark_common_add_to target)
    target_sources(${target} PRIVATE ${DARK_COMMON_SOURCES})
    target_include_directories(${target} PRIVATE "${DARK_COMMON_DIR}/src")
endfunction()

# ------------------------------------------------------------------------------
# Optional: Dark Prowler's pedals (dark/pedals). They need Signalsmith Stretch (the Savanna reverb's Shimmer): the app
# links its pinned `signalsmith-stretch` target (Dark Prowler's commit) before calling this.
#
#     dark_common_add_pedals_to(MyApp)
#     target_sources(MyTests PRIVATE ${DARK_COMMON_PEDAL_TESTS})
# ------------------------------------------------------------------------------
set(DARK_COMMON_PEDAL_SOURCES
    "${DARK_COMMON_DIR}/src/dark/pedals/AttackDecay.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Delays.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Drive.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Dynamics.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/EnvelopeFilters.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Keys.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Looper.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Modulation.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/PedalCatalog.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Pedalboard.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Pitch.cpp"
    "${DARK_COMMON_DIR}/src/dark/pedals/Reverb.cpp")

set(DARK_COMMON_PEDAL_TESTS
    "${DARK_COMMON_DIR}/tests/PedalTests.cpp"
    "${DARK_COMMON_DIR}/tests/PedalboardTests.cpp"
    "${DARK_COMMON_DIR}/tests/KeysPedalTests.cpp")

function(dark_common_add_pedals_to target)
    if(NOT TARGET signalsmith-stretch)
        message(FATAL_ERROR "dark-common's pedals need the signalsmith-stretch target (add the pinned submodule first)")
    endif()

    target_sources(${target} PRIVATE ${DARK_COMMON_PEDAL_SOURCES})
    target_include_directories(${target} PRIVATE "${DARK_COMMON_DIR}/src")
    target_link_libraries(${target} PRIVATE signalsmith-stretch)
endfunction()
