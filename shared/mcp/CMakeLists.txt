# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors

# What the MCP servers of the plugins and apps share: the protocol, the harness that holds an agent to what was measured, the checks of
# stems and MIDI files, and the server of a plugin. Header-only, namespace `pmcp`, and nothing from any plugin.
add_library(pantheon_mcp INTERFACE)
target_include_directories(pantheon_mcp INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../dsp/include) # TruePeak.h, KWeighting.h and Fft.h, which are plain C++: no need of the dsp module pantheon_dsp links
target_compile_features(pantheon_mcp INTERFACE cxx_std_17)

# pantheon_add_plugin_mcp(<Plugin> <main.cpp>): the program <Plugin>Mcp. It links the library juce_add_plugin already makes of the plugin, so neither
# the plugin nor JUCE is compiled again; the library keeps its include folders and definitions to itself, so they are read off it here.
function(pantheon_add_plugin_mcp plugin main)
    juce_add_console_app(${plugin}Mcp PRODUCT_NAME "${plugin}Mcp")
    target_sources(${plugin}Mcp PRIVATE ${main})
    target_include_directories(${plugin}Mcp PRIVATE $<TARGET_PROPERTY:${plugin},INCLUDE_DIRECTORIES>)
    target_compile_definitions(${plugin}Mcp PRIVATE $<TARGET_PROPERTY:${plugin},COMPILE_DEFINITIONS>)
    target_link_libraries(${plugin}Mcp PRIVATE ${plugin} pantheon_mcp)
    set_target_properties(${plugin}Mcp PROPERTIES EXCLUDE_FROM_ALL TRUE)
endfunction()
