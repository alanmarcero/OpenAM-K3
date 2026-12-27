# OpenAM-K3: Hardware-Level 1986 K3 / K3m Hybrid Digital Wave & SSM2044 Analog Synthesizer Emulator
cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS deployment target")
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS Universal architectures")
    endif()
endif()
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8)
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" OPENAM_K3_VERSION LIMIT_COUNT 1)
string(STRIP "${OPENAM_K3_VERSION}" OPENAM_K3_VERSION)

project(OpenAM-K3 VERSION ${OPENAM_K3_VERSION} LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(
        $<$<COMPILE_LANGUAGE:CXX>:/clang:-fdelayed-template-parsing>
        $<$<COMPILE_LANGUAGE:CXX>:/clang:-Wno-delayed-template-parsing-in-cxx20>)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OpenAMSuite)
include(CTest)

option(OPENAM_K3_BUILD_PLUGIN "Build JUCE VST3 / AU / LV2 / CLAP / Standalone plugin" ON)
option(OPENAM_K3_BUILD_TESTS "Build CTest unit and UI test suites" ON)
option(OPENAM_K3_BUILD_SHOT "Build headless OpenAMK3Shot screenshot tool" ON)
set(OPENAM_K3_JUCE_DIR "" CACHE PATH "Optional local JUCE 8.0.9 source directory")

function(openam_k3_apply_flags TARGET_NAME)
    if(MSVC)
        target_compile_options(${TARGET_NAME} PRIVATE /O2 /fp:precise /W3 /wd4244 /wd4267)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(${TARGET_NAME} PRIVATE /clang:-O3)
        endif()
    else()
        # Use -iquote so root VERSION never shadows libc++ <version> on case-insensitive APFS.
        target_compile_options(${TARGET_NAME} PRIVATE
            -iquote "${CMAKE_CURRENT_SOURCE_DIR}"
            -ffp-contract=off
            -Wall -Wextra)
    endif()
endfunction()

# Pure C++20 hardware & DSP core (zero JUCE dependency).
add_library(k3_core STATIC
    src/hw/Cpu8051.cpp
    src/hw/K3Rom.cpp
    src/hw/K3Board.cpp
    src/sysex/K3Patch.cpp
    src/dsp/K3StandaloneEngine.cpp
)
set_target_properties(k3_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(k3_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(NOT MSVC)
    target_compile_options(k3_core PUBLIC -iquote "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
openam_k3_apply_flags(k3_core)

if(OPENAM_K3_BUILD_TESTS)
    foreach(t IN ITEMS test_8051 test_k3_rom_and_sysex test_k3_hw_board test_k3_standalone_dsp)
        add_executable(${t} "tests/${t}.cpp")
        target_link_libraries(${t} PRIVATE k3_core)
        target_compile_definitions(${t} PRIVATE K3_PRESETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/presets")
        openam_k3_apply_flags(${t})
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
endif()

if(OPENAM_K3_BUILD_PLUGIN OR OPENAM_K3_BUILD_SHOT)
    if(OPENAM_K3_JUCE_DIR AND EXISTS "${OPENAM_K3_JUCE_DIR}/CMakeLists.txt")
        message(STATUS "[OpenAM-K3] Using local JUCE at: ${OPENAM_K3_JUCE_DIR}")
        add_subdirectory("${OPENAM_K3_JUCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)
    else()
        include(FetchContent)
        FetchContent_Declare(
            JUCE
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.9
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(JUCE)
    endif()

    set(K3_ASSET_FILES
        fonts/Archivo-BoldItalic.ttf
        fonts/Archivo-SemiBoldItalic.ttf
        fonts/ArchivoCondensed-Bold.ttf
        fonts/ArchivoCondensed-BoldItalic.ttf
        fonts/ArchivoSemiCondensed-Bold.ttf
        fonts/JetBrainsMono-Medium.ttf
        fonts/Jost-Bold.ttf
        fonts/Jost-SemiBold.ttf
        fonts/Jost-Medium.ttf
        presets/Alan_M_K3_Bank_A.syx
        presets/Alan_M_K3_Bank_B.syx
    )

    juce_add_binary_data(K3Assets
        HEADER_NAME "K3BinaryData.h"
        NAMESPACE K3BinaryData
        SOURCES ${K3_ASSET_FILES}
    )
    set_target_properties(K3Assets PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(NOT MSVC)
        target_compile_options(K3Assets PRIVATE -iquote "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()

    set(K3_PLUGIN_SOURCES
        src/plugin/K3Params.h
        src/plugin/PluginProcessor.h
        src/plugin/PluginProcessor.cpp
        src/plugin/PluginEditor.h
        src/plugin/PluginEditor.cpp
        src/ui/K3Fonts.h
        src/ui/K3LedDisplay.h
        src/ui/K3LedDisplay.cpp
        src/ui/K3HardwarePanel.h
        src/ui/K3HardwarePanel.cpp
        src/ui/K3StudioDeck.h
        src/ui/K3StudioDeck.cpp
        src/ui/K3Keybed.h
        src/ui/K3Keybed.cpp
    )

    set(K3_FORMATS "" CACHE STRING "Plugin formats (default: VST3 Standalone; AU on macOS; LV2 on Linux)")
    if(K3_FORMATS)
        set(_formats ${K3_FORMATS})
    else()
        set(_formats VST3 Standalone)
        if(APPLE)
            list(APPEND _formats AU)
        elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            list(APPEND _formats LV2)
        endif()
    endif()

    if(OPENAM_K3_BUILD_PLUGIN)
        juce_add_plugin(OpenAM_K3
            PRODUCT_NAME "OpenAM-K3"
            COMPANY_NAME "Alan Marcero"
            COMPANY_WEBSITE "https://github.com/alanmarcero/OpenAM-K3"
            BUNDLE_ID "com.alanmarcero.openam-k3"
            PLUGIN_MANUFACTURER_CODE Amrc
            PLUGIN_CODE Ok3m
            LV2URI "https://github.com/alanmarcero/OpenAM-K3"
            IS_SYNTH TRUE
            NEEDS_MIDI_INPUT TRUE
            NEEDS_MIDI_OUTPUT TRUE
            IS_MIDI_EFFECT FALSE
            EDITOR_WANTS_KEYBOARD_FOCUS TRUE
            COPY_PLUGIN_AFTER_BUILD FALSE
            MICROPHONE_PERMISSION_ENABLED FALSE
            AU_MAIN_TYPE kAudioUnitType_MusicDevice
            VST3_CATEGORIES Instrument Synth
            FORMATS ${_formats}
            ICON_BIG "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.png"
        )
        target_sources(OpenAM_K3 PRIVATE ${K3_PLUGIN_SOURCES})
        target_include_directories(OpenAM_K3 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(OpenAM_K3 PUBLIC
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_VST3_CAN_REPLACE_VST2=0
            JUCE_REPORT_APP_USAGE=0
        )
        openam_k3_apply_flags(OpenAM_K3)
        target_link_libraries(OpenAM_K3
            PRIVATE
                k3_core
                K3Assets
                juce::juce_audio_utils
                juce::juce_audio_processors
                juce::juce_audio_formats
                juce::juce_gui_extra
                $<$<PLATFORM_ID:Linux>:atomic>
            PUBLIC
                juce::juce_recommended_config_flags
        )
        openam_configure_audio_drivers(OpenAM_K3)
        openam_attach_low_latency_standalone(OpenAM_K3 "${CMAKE_CURRENT_SOURCE_DIR}/src/suite/LowLatencyStandaloneApp.cpp")
        openam_add_clap_target(OpenAM_K3 "com.alanmarcero.openam-k3" instrument synthesizer polyphonic stereo)
        openam_sign_macos_bundles(OpenAM_K3)
    endif()

    set(K3_APP_DEFS
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_REPORT_APP_USAGE=0
        JUCE_STANDALONE_APPLICATION=1
        JucePlugin_Build_Standalone=0
        JucePlugin_Name="OpenAM-K3"
        JucePlugin_VersionString="${OPENAM_K3_VERSION}"
        JucePlugin_IsSynth=1
        JucePlugin_WantsMidiInput=1
        JucePlugin_ProducesMidiOutput=1
        JucePlugin_IsMidiEffect=0
        JucePlugin_EditorRequiresKeyboardFocus=1
    )

    if(OPENAM_K3_BUILD_SHOT)
        juce_add_console_app(OpenAMK3Shot PRODUCT_NAME "OpenAMK3Shot")
        target_sources(OpenAMK3Shot PRIVATE tools/render_screenshot.cpp ${K3_PLUGIN_SOURCES})
        target_include_directories(OpenAMK3Shot PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(OpenAMK3Shot PRIVATE ${K3_APP_DEFS})
        openam_k3_apply_flags(OpenAMK3Shot)
        target_link_libraries(OpenAMK3Shot PRIVATE
            k3_core
            K3Assets
            juce::juce_audio_utils
            juce::juce_audio_processors
            juce::juce_audio_formats
            juce::juce_gui_extra
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags
        )
        if(MSVC)
            target_link_options(OpenAMK3Shot PRIVATE /STACK:16777216)
        endif()
    endif()

    if(OPENAM_K3_BUILD_TESTS AND OPENAM_K3_BUILD_PLUGIN)
        juce_add_console_app(test_k3_ui PRODUCT_NAME "test_k3_ui")
        target_sources(test_k3_ui PRIVATE tests/test_k3_ui.cpp ${K3_PLUGIN_SOURCES})
        target_include_directories(test_k3_ui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(test_k3_ui PRIVATE ${K3_APP_DEFS} K3_PRESETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/presets")
        openam_k3_apply_flags(test_k3_ui)
        target_link_libraries(test_k3_ui PRIVATE
            k3_core
            K3Assets
            juce::juce_audio_utils
            juce::juce_audio_processors
            juce::juce_audio_formats
            juce::juce_gui_extra
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags
        )
        if(MSVC)
            target_link_options(test_k3_ui PRIVATE /STACK:16777216)
        endif()
        add_test(NAME test_k3_ui COMMAND test_k3_ui)
    endif()
endif()
