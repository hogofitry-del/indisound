cmake_minimum_required(VERSION 3.22)
project(IndiSound VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>") # no VC++ redist needed

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
                     GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(IndiSound
    PRODUCT_NAME "IndiSound"
    COMPANY_NAME "IndiSound"
    PLUGIN_MANUFACTURER_CODE Inds
    PLUGIN_CODE Ind1
    FORMATS VST3 Standalone
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    VST3_CATEGORIES Instrument Synth)

target_sources(IndiSound PRIVATE Source/Plugin.cpp)
target_compile_definitions(IndiSound PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(IndiSound
    PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
if(MSVC)
    target_compile_options(IndiSound PUBLIC $<$<CONFIG:Release>:/O2>)
    target_link_options(IndiSound PUBLIC $<$<CONFIG:Release>:/OPT:REF /OPT:ICF /DEBUG:NONE>)
endif()
