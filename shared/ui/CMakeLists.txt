# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors

# The hardware-style interface kit shared by the plugins: brushed-metal modules, glass displays, lamps, knobs, the look and
# feel and the meter cell. Header-only; it needs JUCE's GUI and audio-processor modules (for the parameter-bound controls) and nothing from any plugin.
add_library(pantheon_ui INTERFACE)
target_include_directories(pantheon_ui INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(pantheon_ui INTERFACE cxx_std_17)
target_link_libraries(pantheon_ui INTERFACE juce::juce_gui_basics juce::juce_audio_processors)

# pantheon_add_host_check(<Plugin> [PASS_THROUGH]): the program <Plugin>HostCheck, which loads the plugin's built VST3 as a host does (Tests/HostCheck.cpp).
# A plugin with more to check has a HostCheck.cpp of its own instead. PASS_THROUGH is for one that promises not to change the audio.
function(pantheon_add_host_check plugin)
    juce_add_console_app(${plugin}HostCheck PRODUCT_NAME "${plugin}HostCheck")
    target_sources(${plugin}HostCheck PRIVATE ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Tests/HostCheck.cpp)
    target_compile_definitions(${plugin}HostCheck PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0 JUCE_MODAL_LOOPS_PERMITTED=1 ${PANTHEON_JUCE_DEFINITIONS})
    if("PASS_THROUGH" IN_LIST ARGN)
        target_compile_definitions(${plugin}HostCheck PRIVATE PANTHEON_HOST_CHECK_PASS_THROUGH=1)
    endif()
    target_link_libraries(${plugin}HostCheck
        PRIVATE juce::juce_audio_processors juce::juce_gui_basics
        PUBLIC juce::juce_recommended_config_flags)
    set_target_properties(${plugin}HostCheck PROPERTIES EXCLUDE_FROM_ALL TRUE OSX_ARCHITECTURES "${CMAKE_HOST_SYSTEM_PROCESSOR}")
endfunction()
