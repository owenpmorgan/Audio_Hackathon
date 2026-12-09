cmake_minimum_required(VERSION 3.22)

# Must be set before project() to take effect.
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS version")

project(Overgrow VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(OVERGROW_BUILD_TESTS "Build the core unit tests and the offline render test" ON)
option(OVERGROW_BUILD_STANDALONE "Also build a Standalone app (handy for quick tests with an audio interface)" OFF)
option(OVERGROW_COPY_PLUGINS "Copy the built VST3/AU into ~/Library/Audio/Plug-Ins after building" OFF)

#==============================================================================
# JUCE (fetched at configure time; set FETCHCONTENT_SOURCE_DIR_JUCE to use a local checkout)
include(FetchContent)
FetchContent_Declare(
    JUCE
    URL https://github.com/juce-framework/JUCE/archive/refs/tags/9.0.6.tar.gz
    URL_HASH SHA256=103e6c9d5f17f19bc7b5485a890573609d326513aad4db6b045181f4936ef424
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(JUCE)

#==============================================================================
# Portable DSP core: plain C++17, no JUCE. Builds for desktop or embedded.
add_library(overgrow_core STATIC
    Source/core/BedPlayer.cpp
    Source/core/OvergrowEngine.cpp
    Source/core/CounterMelody.cpp
    Source/core/EnvelopeFollower.cpp
    Source/core/Fft.cpp
    Source/core/GrainCloud.cpp
    Source/core/KeyEstimator.cpp
    Source/core/KeyResonator.cpp
    Source/core/OneShotPool.cpp
    Source/core/OnsetDetector.cpp
    Source/core/PitchTracker.cpp
    Source/core/ReverseSwell.cpp
    Source/core/SampleConditioner.cpp
    Source/core/SampleEq.cpp
    Source/core/SamplePool.cpp
    Source/core/SpaceReverb.cpp
    Source/core/SpectralBloom.cpp
    Source/core/TapeWear.cpp
)
target_include_directories(overgrow_core PUBLIC Source/core)
target_compile_features(overgrow_core PUBLIC cxx_std_17)
set_target_properties(overgrow_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(overgrow_core PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion)
endif()

#==============================================================================
# JUCE-side sources shared by the plugin and the render test.
set(OVERGROW_PLUGIN_SOURCES
    Source/plugin/PluginProcessor.cpp
    Source/plugin/PluginEditor.cpp
    Source/plugin/Doodle.cpp
    Source/plugin/GardenScene.cpp
    Source/sources/EmbeddedSoundSource.cpp
    Source/sources/FolderSoundSource.cpp
    Source/sources/GeneratorSource.cpp
    Source/sources/SampleLibrary.cpp
)

# The starter kit compiled into the plugin (see generator/make_starter_kit.sh).
file(GLOB OVERGROW_STARTER_SOUNDS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Starter/*.m4a")
if(NOT OVERGROW_STARTER_SOUNDS)
    message(FATAL_ERROR "Resources/Starter is empty: run generator/make_starter_kit.sh")
endif()
juce_add_binary_data(OvergrowStarterData
    NAMESPACE StarterData
    HEADER_NAME StarterData.h
    SOURCES ${OVERGROW_STARTER_SOUNDS})
set_target_properties(OvergrowStarterData PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(OVERGROW_JUCE_MODULES
    juce::juce_audio_utils
    juce::juce_audio_formats
    juce::juce_dsp
)

set(OVERGROW_JUCE_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_MODAL_LOOPS_PERMITTED=0
)

#==============================================================================
# The plugin
set(OVERGROW_FORMATS AU VST3)
if(OVERGROW_BUILD_STANDALONE)
    list(APPEND OVERGROW_FORMATS Standalone)
endif()

juce_add_plugin(Overgrow
    COMPANY_NAME "Overgrow"
    BUNDLE_ID "com.overgrow.plugin"
    PLUGIN_MANUFACTURER_CODE Ovgr
    PLUGIN_CODE Ogrw
    FORMATS ${OVERGROW_FORMATS}
    PRODUCT_NAME "Overgrow"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Overgrow listens to your guitar input."
    VST3_CATEGORIES Fx Reverb
    AU_MAIN_TYPE kAudioUnitType_Effect
    COPY_PLUGIN_AFTER_BUILD ${OVERGROW_COPY_PLUGINS}
)

target_sources(Overgrow PRIVATE ${OVERGROW_PLUGIN_SOURCES})
target_include_directories(Overgrow PRIVATE Source/plugin Source/sources)
target_compile_definitions(Overgrow PUBLIC ${OVERGROW_JUCE_DEFINITIONS})
target_link_libraries(Overgrow
    PRIVATE
        overgrow_core
        OvergrowStarterData
        ${OVERGROW_JUCE_MODULES}
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

# JUCE only repairs bundle signatures inside its optional copy step, and signs the
# VST3 before regenerating moduleinfo.json. Re-sign every bundle (ad-hoc) as the
# last build step so the artefacts in build/ are valid to install by hand.
if(APPLE)
    foreach(format IN LISTS OVERGROW_FORMATS)
        add_custom_command(TARGET Overgrow_${format} POST_BUILD
            COMMAND xcrun codesign --force --sign - "$<TARGET_BUNDLE_DIR:Overgrow_${format}>"
            COMMENT "Ad-hoc signing Overgrow ${format}"
            VERBATIM)
    endforeach()
endif()

#==============================================================================
if(OVERGROW_BUILD_TESTS)
    enable_testing()

    # Core unit tests: no JUCE at all, proving the DSP core stands alone.
    add_executable(overgrow_core_tests tests/CoreTests.cpp)
    target_link_libraries(overgrow_core_tests PRIVATE overgrow_core)
    add_test(NAME core_tests COMMAND overgrow_core_tests)

    # Offline render through the real processor + loader thread, with an
    # allocation tripwire around processBlock().
    juce_add_console_app(overgrow_render_test PRODUCT_NAME "overgrow_render_test")
    target_sources(overgrow_render_test PRIVATE tests/RenderTest.cpp ${OVERGROW_PLUGIN_SOURCES})
    target_include_directories(overgrow_render_test PRIVATE Source/plugin Source/sources)
    target_compile_definitions(overgrow_render_test PRIVATE ${OVERGROW_JUCE_DEFINITIONS})
    target_link_libraries(overgrow_render_test
        PRIVATE
            overgrow_core
            OvergrowStarterData
            ${OVERGROW_JUCE_MODULES}
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags
    )
    add_test(NAME render_test COMMAND overgrow_render_test "${CMAKE_CURRENT_SOURCE_DIR}/Sounds" "${CMAKE_CURRENT_BINARY_DIR}")
endif()

#==============================================================================
# UI screenshots and paint timings (run by hand: overgrow_garden_shots <output dir>).
if(OVERGROW_BUILD_TESTS)
    juce_add_console_app(overgrow_garden_shots PRODUCT_NAME "overgrow_garden_shots")
    target_sources(overgrow_garden_shots PRIVATE tools/GardenShots.cpp ${OVERGROW_PLUGIN_SOURCES})
    target_include_directories(overgrow_garden_shots PRIVATE Source/plugin Source/sources)
    target_compile_definitions(overgrow_garden_shots PRIVATE ${OVERGROW_JUCE_DEFINITIONS})
    target_link_libraries(overgrow_garden_shots
        PRIVATE
            overgrow_core
            OvergrowStarterData
            ${OVERGROW_JUCE_MODULES}
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags
    )
endif()
