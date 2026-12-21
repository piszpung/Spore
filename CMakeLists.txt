cmake_minimum_required(VERSION 3.22)

# static MSVC runtime -> the .vst3 does not need the Visual C++ Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# macOS: universal binary (Apple Silicon + Intel), minimum macOS 10.13
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.13" CACHE STRING "")

project(Spore VERSION 2.0.0)

# formats: VST3 everywhere, plus Audio Unit on macOS
if(APPLE)
    set(PLUGIN_FORMATS VST3 AU)
else()
    set(PLUGIN_FORMATS VST3)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE is expected in ./JUCE (the GitHub workflow clones it; locally: git clone --branch 8.0.12 https://github.com/juce-framework/JUCE.git)
# or anywhere else: -DSPORE_JUCE_DIR=<path>
set(SPORE_JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/JUCE" CACHE PATH "JUCE 8 source folder")
add_subdirectory(${SPORE_JUCE_DIR} JUCE)

juce_add_binary_data(SporeAssets SOURCES Assets/mushroom_dim.jpg Assets/mushroom_lit.jpg)
set_target_properties(SporeAssets PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(SPORE_SOURCES
    Source/PluginProcessor.cpp Source/PluginProcessor.h
    Source/PluginEditor.cpp Source/PluginEditor.h
    Source/Hardware.cpp Source/Hardware.h
    Source/GrainEngine.h)
set(SPORE_DEFS JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)

# The same code twice:
#   Spore       audio effect with a MIDI input (the plug-in code of v1, so old projects load it)
#   Spore Keys  instrument with an optional audio input, for hosts that do not send notes to effects
function(spore_plugin target name code synth categories)
    juce_add_plugin(${target}
        COMPANY_NAME "Spore"
        PLUGIN_MANUFACTURER_CODE Sprx
        PLUGIN_CODE ${code}
        FORMATS ${PLUGIN_FORMATS}
        PRODUCT_NAME "${name}"
        IS_SYNTH ${synth}
        NEEDS_MIDI_INPUT TRUE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        VST3_CATEGORIES ${categories}
        ${ARGN}
        COPY_PLUGIN_AFTER_BUILD FALSE)
    target_sources(${target} PRIVATE ${SPORE_SOURCES})
    target_compile_definitions(${target} PUBLIC ${SPORE_DEFS})
    target_link_libraries(${target}
        PRIVATE SporeAssets juce::juce_audio_processors juce::juce_audio_formats
        PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)
endfunction()

# v1 was an AU of type aufx; keep that although the plug-in accepts MIDI now, or hosts would not find it in old projects
spore_plugin(Spore "Spore" Spor FALSE Fx AU_MAIN_TYPE kAudioUnitType_Effect)
spore_plugin(SporeKeys "Spore Keys" Spok TRUE "Instrument;Sampler")

# Optional headless tests (no host needed): cmake -DSPORE_BUILD_TESTS=ON ..
option(SPORE_BUILD_TESTS "Build engine, processor and editor tests" OFF)
if(SPORE_BUILD_TESTS)
    add_executable(test_engine tests/test_engine.cpp)
    foreach(t proc_test render_editor)
        add_executable(${t} tests/${t}.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp Source/Hardware.cpp)
        target_compile_definitions(${t} PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_STANDALONE_APPLICATION=1 JucePlugin_Name="Spore" JucePlugin_IsSynth=0)
        target_link_libraries(${t} PRIVATE SporeAssets juce::juce_audio_processors juce::juce_audio_formats juce::juce_recommended_config_flags)
    endforeach()
endif()
