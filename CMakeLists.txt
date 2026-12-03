# dark-common on its own: builds and runs its tests (the apps use dark-common.cmake instead).
#
#     cmake -B build -DCMAKE_BUILD_TYPE=Release        # fetches JUCE and Catch2 (the apps' pinned versions)
#     cmake --build build -j8 && ./build/DarkCommonTests
#
# Already have them? -DDARK_JUCE_DIR=/path/to/JUCE -DDARK_CATCH2_DIR=/path/to/Catch2 skips the download.

cmake_minimum_required(VERSION 3.25)
project(DarkCommon VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(DARK_JUCE_DIR "" CACHE PATH "A JUCE checkout (empty: fetch it)")
set(DARK_CATCH2_DIR "" CACHE PATH "A Catch2 checkout (empty: fetch it)")

include(FetchContent)

if(DARK_JUCE_DIR)
    add_subdirectory("${DARK_JUCE_DIR}" juce EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
                              GIT_TAG d60b7a78030661574a615b586d9325ba7a7fa7dd GIT_SHALLOW FALSE)  # 9.0.5
    FetchContent_MakeAvailable(juce)
endif()

if(DARK_CATCH2_DIR)
    add_subdirectory("${DARK_CATCH2_DIR}" catch2 EXCLUDE_FROM_ALL)
else()
    FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.7.1 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(Catch2)
endif()

# Signalsmith Stretch and Linear, at Dark Prowler's pinned commits (the pedals' Savanna reverb uses Stretch).
FetchContent_Declare(signalsmith-linear GIT_REPOSITORY https://github.com/Signalsmith-Audio/linear.git
                                        GIT_TAG 7bb1c8f36794d6980080ce817c91f8da8fe56a66)   # 0.6.6
FetchContent_MakeAvailable(signalsmith-linear)
FetchContent_Declare(signalsmith-stretch GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
                                         GIT_TAG 88061fd4eda56a2353c5d65c74aa3f4ccf76f9da)  # 1.4.0 + Linear 0.6.6
FetchContent_MakeAvailable(signalsmith-stretch)

include(dark-common.cmake)

juce_add_console_app(DarkCommonTests PRODUCT_NAME "DarkCommonTests")
dark_common_add_to(DarkCommonTests)
dark_common_add_pedals_to(DarkCommonTests)
target_sources(DarkCommonTests PRIVATE ${DARK_COMMON_TESTS} ${DARK_COMMON_PEDAL_TESTS})
target_compile_definitions(DarkCommonTests PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1)
target_link_libraries(DarkCommonTests PRIVATE juce::juce_core juce::juce_audio_basics juce::juce_dsp Catch2::Catch2WithMain
                      juce::juce_recommended_config_flags)

enable_testing()
add_test(NAME DarkCommonTests COMMAND DarkCommonTests)

# The test program where CI and the README expect it.
set_target_properties(DarkCommonTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
