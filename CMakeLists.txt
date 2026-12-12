cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version")
endif()

project(AquaGrain VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JUCE: use a local copy in ./JUCE if present, otherwise download it.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/JUCE/CMakeLists.txt")
    add_subdirectory(JUCE)
else()
    include(FetchContent)
    FetchContent_Declare(juce
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.4
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(juce)
endif()

juce_add_plugin(AquaGrain
    COMPANY_NAME "Shohei"
    BUNDLE_ID "com.shohei.aquagrain"
    PLUGIN_MANUFACTURER_CODE Shsg
    PLUGIN_CODE Aqgr
    FORMATS AU VST3 Standalone
    PRODUCT_NAME "AquaGrain"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    NEEDS_WEB_BROWSER TRUE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    VST3_CATEGORIES Instrument Sampler)

juce_add_binary_data(AquaGrainData SOURCES Resources/web/index.html)
set_target_properties(AquaGrainData PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_sources(AquaGrain PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp)

# Signalsmith Stretch + Linear (MIT) – pitch shifting with formant preservation
target_include_directories(AquaGrain PRIVATE ThirdParty Source)

target_compile_definitions(AquaGrain PUBLIC
    JUCE_WEB_BROWSER=1
    JUCE_USE_CURL=0
    JUCE_USE_FLAC=1
    JUCE_USE_MP3AUDIOFORMAT=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(AquaGrain
    PRIVATE
        AquaGrainData
        juce::juce_audio_utils
        juce::juce_gui_extra
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# Offline test: block-size independence + level check + audio renders.
option(AQUAGRAIN_TESTS "Build the render test" OFF)
if(AQUAGRAIN_TESTS)
    add_executable(RenderTest tests/RenderTest.cpp)
    target_include_directories(RenderTest PRIVATE $<TARGET_PROPERTY:AquaGrain,INCLUDE_DIRECTORIES>)
    target_compile_definitions(RenderTest PRIVATE $<TARGET_PROPERTY:AquaGrain,COMPILE_DEFINITIONS>)
    target_link_libraries(RenderTest PRIVATE AquaGrain AquaGrainData)
endif()
