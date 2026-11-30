cmake_minimum_required(VERSION 3.22)

# Mac settings must come before project() to take effect:
# one universal plugin that runs on both Apple Silicon and Intel Macs (and in Rosetta).
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Universal binary")

project(LivePlanet VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Signalsmith Stretch (MIT): clean time-stretching and pitch-shifting
include_directories(libs/signalsmith-stretch/include libs/signalsmith-linear/include)

add_subdirectory(libs/JUCE)
add_subdirectory(libs/clap-juce-extensions EXCLUDE_FROM_ALL)

set(LP_FORMATS VST3 Standalone)
if(APPLE)
    list(APPEND LP_FORMATS AU)
endif()

set(LP_ENGINE_SOURCES
    Source/engine/Engine.cpp
    Source/song/Analysis.cpp
    Source/song/Generator.cpp
    Source/song/Render.cpp
    Source/song/Library.cpp
)

option(LP_BUILD_PLUGIN "Build the plugin" ON)
if(LP_BUILD_PLUGIN)
juce_add_plugin(LivePlanet
    PRODUCT_NAME "Loopwright"
    COMPANY_NAME "Loopwright"
    ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icon/icon-1024.png"
    ICON_SMALL "${CMAKE_CURRENT_SOURCE_DIR}/Resources/icon/icon-256.png"
    BUNDLE_ID "com.loopwright.loopwright"
    PLUGIN_MANUFACTURER_CODE Lpwt
    PLUGIN_CODE Lpw1
    FORMATS ${LP_FORMATS}
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT TRUE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Instrument Synth Generator
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Loopwright records your voice or an instrument to chop into the song, only when you press Record.")

juce_add_binary_data(LivePlanetAssets SOURCES
    Resources/fonts/SpaceGrotesk-Light.ttf
    Resources/fonts/SpaceGrotesk-Medium.ttf
    Resources/fonts/SpaceGrotesk-Bold.ttf
    Resources/fonts/SpaceMono-Regular.ttf
    Resources/fonts/SpaceMono-Bold.ttf
    Resources/voices/jordan.jpg
    Resources/voices/tag.wav)

target_sources(LivePlanet PRIVATE
    ${LP_ENGINE_SOURCES}
    Source/plugin/PluginProcessor.cpp
    Source/plugin/PluginEditor.cpp
    Source/plugin/StudioView.cpp
    Source/plugin/TrackEditor.cpp
    Source/plugin/DrumGrid.cpp
    Source/plugin/NoteGrid.cpp
    Source/plugin/Help.cpp
    Source/plugin/Export.cpp
    Source/plugin/VocalPanel.cpp
    Source/plugin/ChopPanel.cpp
    Source/plugin/TunePanel.cpp
    Source/plugin/DrumPadPanel.cpp
    Source/plugin/VoicePage.cpp
    Source/plugin/VocalsHub.cpp
    Source/plugin/AiTools.cpp
    Source/plugin/VoiceCards.cpp
    Source/plugin/GrainsPage.cpp
    Source/plugin/Effects.cpp
    Source/plugin/Automation.cpp
    Source/plugin/DrawSing.cpp
    Source/plugin/GrainView.cpp
    Source/plugin/SourcesPanel.cpp
    Source/plugin/WeatherService.cpp)

target_compile_definitions(LivePlanet PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=1
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

target_link_libraries(LivePlanet
    PRIVATE
        juce::juce_cryptography
        juce::juce_audio_utils
        juce::juce_dsp
        juce::juce_audio_formats
        juce::juce_opengl
        LivePlanetAssets
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

if(UNIX AND NOT APPLE)
    find_package(CURL REQUIRED)
    target_link_libraries(LivePlanet PRIVATE CURL::libcurl)
    # lets the standalone app talk to JACK audio on Linux (no extra library needed at build time)
    target_compile_definitions(LivePlanet PUBLIC JUCE_JACK=1)
endif()

clap_juce_extensions_plugin(TARGET LivePlanet
    CLAP_ID "com.liveplanetaudio.liveplanet"
    CLAP_FEATURES instrument synthesizer ambient)
endif()

# Command-line tool that renders example skies to WAV files (for testing the sound)
# selling: build with -DLOOPWRIGHT_PUBLIC_KEY="$(cat public.key)" to require a license (7-day trial).
# left empty (the default), every build is fully unlocked.
set(LOOPWRIGHT_PUBLIC_KEY "" CACHE STRING "public key for license codes (empty = no licensing)")
if(LOOPWRIGHT_PUBLIC_KEY)
    target_compile_definitions(LivePlanet PRIVATE LOOPWRIGHT_PUBLIC_KEY="${LOOPWRIGHT_PUBLIC_KEY}")
endif()
# which build this is (the release number, 0.9.<build>): the app says when a newer one is out (0 = a test build: it doesn't ask)
set(LOOPWRIGHT_BUILD "0" CACHE STRING "build number (the release's run number)")
target_compile_definitions(LivePlanet PRIVATE LOOPWRIGHT_BUILD=${LOOPWRIGHT_BUILD})
# where "Buy" in the license window goes (your store's checkout page)
set(LOOPWRIGHT_BUY_URL "" CACHE STRING "checkout page for the Buy button (empty = no Buy button)")
if(LOOPWRIGHT_BUY_URL)
    target_compile_definitions(LivePlanet PRIVATE LOOPWRIGHT_BUY_URL="${LOOPWRIGHT_BUY_URL}")
endif()

# makes license codes (for you, the seller; not shipped)
juce_add_console_app(Keygen PRODUCT_NAME "Keygen")
target_sources(Keygen PRIVATE tools/Keygen.cpp)
target_compile_definitions(Keygen PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(Keygen PRIVATE juce::juce_core juce::juce_cryptography PUBLIC juce::juce_recommended_config_flags)

# finds the hidden tag in a song's vocal (for you, the seller; not shipped)
juce_add_console_app(Watermark PRODUCT_NAME "Watermark")
target_sources(Watermark PRIVATE tools/WatermarkTool.cpp)
target_compile_definitions(Watermark PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(Watermark PRIVATE juce::juce_audio_formats juce::juce_audio_basics juce::juce_cryptography
    PUBLIC juce::juce_recommended_config_flags)

# makes a choir (or a double, a harmony) from a vocal wav, to listen to while working on it (not shipped)
juce_add_console_app(ChoirTest PRODUCT_NAME "ChoirTest")
target_sources(ChoirTest PRIVATE tools/ChoirTest.cpp)
target_compile_definitions(ChoirTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(ChoirTest PRIVATE juce::juce_audio_formats juce::juce_audio_basics
    PUBLIC juce::juce_recommended_config_flags)

juce_add_console_app(RenderDemo PRODUCT_NAME "RenderDemo")
target_sources(RenderDemo PRIVATE tools/RenderDemo.cpp ${LP_ENGINE_SOURCES})
target_compile_definitions(RenderDemo PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(RenderDemo PRIVATE juce::juce_audio_formats juce::juce_audio_basics
    PUBLIC juce::juce_recommended_config_flags)

# loads the built VST3 like a DAW and checks its automation both ways (not shipped)
juce_add_console_app(HostTest PRODUCT_NAME "HostTest")
target_sources(HostTest PRIVATE tools/HostTest.cpp)
target_compile_definitions(HostTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(HostTest PRIVATE juce::juce_audio_processors juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags)
