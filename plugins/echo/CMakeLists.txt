# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors

cmake_minimum_required(VERSION 3.22)

# Universal binary so the plugin loads whether the host runs natively or under Rosetta.
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

project(Echo VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(ECHO_INSTALL_AFTER_BUILD "Copy the plugin into the user plugin folders after building (macOS)" OFF)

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
set(ECHO_PLUGIN_NAME "Echo Repeat")

juce_add_plugin(Echo
    COMPANY_NAME "Pantheon Echo"
    BUNDLE_ID com.pantheonecho.echo
    PLUGIN_MANUFACTURER_CODE Echo
    PLUGIN_CODE Ecrp
    FORMATS VST3 AU Standalone
    PRODUCT_NAME "${ECHO_PLUGIN_NAME}"
    PLUGIN_NAME "${ECHO_PLUGIN_NAME}"
    DESCRIPTION "Delay: free or tempo time, stereo, ping-pong or mono, filters and drive in the loop, modulation, ducking, width"
    VST3_CATEGORIES Fx Delay
    AU_MAIN_TYPE kAudioUnitType_Effect
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    COPY_PLUGIN_AFTER_BUILD ${ECHO_INSTALL_AFTER_BUILD})

target_sources(Echo PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

target_compile_definitions(Echo PUBLIC ${PANTHEON_JUCE_DEFINITIONS})

target_link_libraries(Echo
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
# Headless DSP tests (no plugin, no GUI):  cmake --build build --target EchoTests
# ---------------------------------------------------------------------------------------
juce_add_console_app(EchoTests PRODUCT_NAME "EchoTests")
target_sources(EchoTests PRIVATE Tests/Tests.cpp)
target_include_directories(EchoTests PRIVATE Source Tests)
target_link_libraries(EchoTests
    PRIVATE
        pantheon_dsp
        juce::juce_dsp
        juce::juce_audio_basics
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
set_target_properties(EchoTests PROPERTIES EXCLUDE_FROM_ALL TRUE OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")

# ---------------------------------------------------------------------------------------
# Snapshot: renders the real editor component to a PNG (for design review / documentation).
#   cmake --build build --target EchoSnapshot
# ---------------------------------------------------------------------------------------
juce_add_console_app(EchoSnapshot PRODUCT_NAME "EchoSnapshot")
target_sources(EchoSnapshot PRIVATE Tests/Snapshot.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(EchoSnapshot PRIVATE Source Tests)
target_compile_definitions(EchoSnapshot PRIVATE JucePlugin_Name="${ECHO_PLUGIN_NAME}" JUCE_MODAL_LOOPS_PERMITTED=1 ${PANTHEON_JUCE_DEFINITIONS})
target_link_libraries(EchoSnapshot
    PRIVATE
        pantheon_ui
        pantheon_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags)
set_target_properties(EchoSnapshot PROPERTIES EXCLUDE_FROM_ALL TRUE OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")

# ---------------------------------------------------------------------------------------
# UI check: the editor built on the real processor (parameters, solo and delta buttons).
#   cmake --build build --target EchoUiCheck
# ---------------------------------------------------------------------------------------
juce_add_console_app(EchoUiCheck PRODUCT_NAME "EchoUiCheck")
target_sources(EchoUiCheck PRIVATE Tests/UiCheck.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(EchoUiCheck PRIVATE Source Tests)
target_compile_definitions(EchoUiCheck PRIVATE JucePlugin_Name="${ECHO_PLUGIN_NAME}" JUCE_MODAL_LOOPS_PERMITTED=1 ${PANTHEON_JUCE_DEFINITIONS})
target_link_libraries(EchoUiCheck
    PRIVATE
        pantheon_ui
        pantheon_dsp
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags)
set_target_properties(EchoUiCheck PROPERTIES EXCLUDE_FROM_ALL TRUE OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")

# ---------------------------------------------------------------------------------------
# The MCP server: the plugin's own processor without a host, for an agent (stdin and stdout). It checks itself with --selftest.
#   cmake --build build --target EchoMcp
# ---------------------------------------------------------------------------------------
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../shared/mcp ${CMAKE_BINARY_DIR}/shared/mcp)
pantheon_add_plugin_mcp(Echo Source/McpMain.cpp)

# Host check: loads the built VST3 like a DAW would (shared/ui/Tests/HostCheck.cpp): scripts/build.sh echo vst3 host
pantheon_add_host_check(Echo)
