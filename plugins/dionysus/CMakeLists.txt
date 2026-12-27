# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors

cmake_minimum_required(VERSION 3.22)

# Universal binary so the plugin loads whether the host runs natively or under Rosetta.
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

project(Dionysus VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(DIONYSUS_INSTALL_AFTER_BUILD "Copy the plugin into the user plugin folders after building (macOS)" OFF)

# JUCE is not vendored: cmake/Juce.cmake fetches it (and owns the version).
include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/Juce.cmake) # JUCE, one version for the repository

# The interface kit and the DSP shared by the plugins of this repository.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../shared/ui ${CMAKE_BINARY_DIR}/shared/ui)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../shared/dsp ${CMAKE_BINARY_DIR}/shared/dsp)

# ---------------------------------------------------------------------------------------
# Plugin
# ---------------------------------------------------------------------------------------
# The plugin's name, written once. JUCE turns PLUGIN_NAME into JucePlugin_Name, which the processor reports to the host;
# the check targets that compile the processor are not plugin targets, so they get the same value as a definition.
set(DIONYSUS_PLUGIN_NAME "Dionysus Warmth")

juce_add_plugin(Dionysus
    COMPANY_NAME "Dionysus Audio"
    BUNDLE_ID com.dionysusaudio.dionysus
    PLUGIN_MANUFACTURER_CODE Dion
    PLUGIN_CODE Dnwr
    FORMATS VST3 AU Standalone
    PRODUCT_NAME "${DIONYSUS_PLUGIN_NAME}"
    PLUGIN_NAME "${DIONYSUS_PLUGIN_NAME}"
    DESCRIPTION "Saturator: tape, tube, transformer, diode, fold and clip curves, bias, tone, parallel mix, auto gain, 1x to 8x oversampling"
    VST3_CATEGORIES Fx Distortion
    AU_MAIN_TYPE kAudioUnitType_Effect
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD ${DIONYSUS_INSTALL_AFTER_BUILD})

target_sources(Dionysus PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(Dionysus PUBLIC ${PANTHEON_JUCE_DEFINITIONS})

target_link_libraries(Dionysus
    PRIVATE
        pantheon_ui
        pantheon_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# ---------------------------------------------------------------------------------------
# Headless DSP tests (no plugin, no GUI):  cmake --build build --target DionysusTests
# ---------------------------------------------------------------------------------------
juce_add_console_app(DionysusTests PRODUCT_NAME "DionysusTests")
target_sources(DionysusTests PRIVATE Tests/Tests.cpp)
target_include_directories(DionysusTests PRIVATE Source Tests)
target_link_libraries(DionysusTests
    PRIVATE
        pantheon_dsp
        juce::juce_dsp
        juce::juce_audio_basics
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
set_target_properties(DionysusTests PROPERTIES EXCLUDE_FROM_ALL TRUE OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")

# ---------------------------------------------------------------------------------------
# Snapshot: renders the real editor component to a PNG (for design review / documentation).
#   cmake --build build --target DionysusSnapshot
# ---------------------------------------------------------------------------------------
juce_add_console_app(DionysusSnapshot PRODUCT_NAME "DionysusSnapshot")
target_sources(DionysusSnapshot PRIVATE Tests/Snapshot.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(DionysusSnapshot PRIVATE Source Tests)
target_compile_definitions(DionysusSnapshot PRIVATE JucePlugin_Name="${DIONYSUS_PLUGIN_NAME}" JUCE_MODAL_LOOPS_PERMITTED=1 ${PANTHEON_JUCE_DEFINITIONS})
target_link_libraries(DionysusSnapshot
    PRIVATE
        pantheon_ui
        pantheon_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags)
set_target_properties(DionysusSnapshot PROPERTIES EXCLUDE_FROM_ALL TRUE OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")

# ---------------------------------------------------------------------------------------
# UI check: the editor built on the real processor (parameters, solo and delta buttons).
#   cmake --build build --target DionysusUiCheck
# ---------------------------------------------------------------------------------------
juce_add_console_app(DionysusUiCheck PRODUCT_NAME "DionysusUiCheck")
target_sources(DionysusUiCheck PRIVATE Tests/UiCheck.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(DionysusUiCheck PRIVATE Source Tests)
target_compile_definitions(DionysusUiCheck PRIVATE JucePlugin_Name="${DIONYSUS_PLUGIN_NAME}" JUCE_MODAL_LOOPS_PERMITTED=1 ${PANTHEON_JUCE_DEFINITIONS})
target_link_libraries(DionysusUiCheck
    PRIVATE
        pantheon_ui
        pantheon_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags)
set_target_properties(DionysusUiCheck PROPERTIES EXCLUDE_FROM_ALL TRUE OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")

# ---------------------------------------------------------------------------------------
# The MCP server: the plugin's own processor without a host, for an agent (stdin and stdout). It checks itself with --selftest.
#   cmake --build build --target DionysusMcp
# ---------------------------------------------------------------------------------------
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../shared/mcp ${CMAKE_BINARY_DIR}/shared/mcp)
pantheon_add_plugin_mcp(Dionysus Source/McpMain.cpp)

# Host check: loads the built VST3 like a DAW would (shared/ui/Tests/HostCheck.cpp): scripts/build.sh dionysus vst3 host
pantheon_add_host_check(Dionysus)
