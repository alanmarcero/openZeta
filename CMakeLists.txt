# openZeta: 6-Oscillator FFT-Bandlimited Waveshaping Synthesizer (VST3 / AU / LV2 / CLAP / Standalone)
cmake_minimum_required(VERSION 3.22)

if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS deployment target")
    if(NOT CMAKE_OSX_ARCHITECTURES)
        set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS architectures")
    endif()
endif()
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8)
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" OPENZETA_VERSION LIMIT_COUNT 1)
string(STRIP "${OPENZETA_VERSION}" OPENZETA_VERSION)

project(openZeta VERSION ${OPENZETA_VERSION} LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(OpenAMSuite)
include(CTest)

option(OPENZETA_BUILD_PLUGIN "Build JUCE VST3 / AU / LV2 / CLAP / Standalone plugin" ON)
option(OPENZETA_BUILD_TESTS  "Build CTest DSP, .fxb, and UI test suites" ON)
option(OPENZETA_BUILD_SHOT   "Build headless OpenZetaShot screenshot & bank tool" ON)
set(OPENZETA_JUCE_DIR "" CACHE PATH "Optional local JUCE 8 source directory")

function(openzeta_apply_flags TARGET_NAME)
    if(MSVC)
        target_compile_options(${TARGET_NAME} PRIVATE /O2 /fp:precise /W3 /wd4244 /wd4267 /Zc:lambda)
    else()
        # Use -iquote so root VERSION never shadows libc++ <version> on case-insensitive APFS.
        target_compile_options(${TARGET_NAME} PRIVATE
            -iquote "${CMAKE_CURRENT_SOURCE_DIR}"
            -O3
            -Wall -Wextra -Wshadow)
    endif()
endfunction()

# Pure C++17 DSP core (zero JUCE dependency)
add_library(zeta_core STATIC
    src/dsp/ZetaTypes.cpp
    src/dsp/ZetaFft.cpp
    src/dsp/ZetaWavetable.cpp
    src/dsp/ZetaFilter.cpp
    src/dsp/ZetaMod.cpp
    src/dsp/ZetaFx.cpp
    src/dsp/ZetaEngine.cpp
)
set_target_properties(zeta_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(zeta_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
openzeta_apply_flags(zeta_core)

if(OPENZETA_BUILD_TESTS)
    add_executable(test_zeta_dsp tests/test_zeta_dsp.cpp)
    target_link_libraries(test_zeta_dsp PRIVATE zeta_core)
    openzeta_apply_flags(test_zeta_dsp)
    add_test(NAME test_zeta_dsp COMMAND test_zeta_dsp)
endif()

if(OPENZETA_BUILD_PLUGIN OR OPENZETA_BUILD_SHOT)
    if(OPENZETA_JUCE_DIR AND EXISTS "${OPENZETA_JUCE_DIR}/CMakeLists.txt")
        message(STATUS "[openZeta] Using local JUCE at: ${OPENZETA_JUCE_DIR}")
        add_subdirectory("${OPENZETA_JUCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)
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

    juce_add_binary_data(OpenZetaData
        HEADER_NAME "ZetaBinaryData.h"
        NAMESPACE ZetaBinaryData
        SOURCES
            fonts/Archivo-BoldItalic.ttf
            fonts/Archivo-SemiBoldItalic.ttf
            fonts/ArchivoCondensed-Bold.ttf
            fonts/ArchivoCondensed-BoldItalic.ttf
            fonts/ArchivoSemiCondensed-Bold.ttf
            fonts/JetBrainsMono-Medium.ttf
            fonts/Jost-Bold.ttf
            fonts/Jost-Medium.ttf
            fonts/Jost-SemiBold.ttf
            fonts/OFL-Archivo.txt
            fonts/OFL-JetBrainsMono.txt
            fonts/OFL-Jost.txt
            presets/Alan_M_Zeta_Bank_A.fxb
    )
    set_target_properties(OpenZetaData PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(NOT MSVC)
        target_compile_options(OpenZetaData PRIVATE -iquote "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()

    set(OPENZETA_PLUGIN_SOURCES
        src/preset/ZetaFxb.h
        src/preset/ZetaFxb.cpp
        src/plugin/ZetaParams.h
        src/plugin/ZetaParams.cpp
        src/plugin/PluginProcessor.h
        src/plugin/PluginProcessor.cpp
        src/plugin/PluginEditor.h
        src/plugin/PluginEditor.cpp
        src/ui/ZetaTheme.h
        src/ui/ZetaWidgets.h
        src/ui/ZetaWidgets.cpp
    )

    set(_formats VST3 Standalone)
    if(APPLE)
        list(APPEND _formats AU)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND _formats LV2)
    endif()

    if(OPENZETA_BUILD_PLUGIN)
        juce_add_plugin(openZeta
            PRODUCT_NAME "openZeta"
            COMPANY_NAME "Alan Marcero"
            COMPANY_WEBSITE "https://github.com/alanmarcero/openZeta"
            BUNDLE_ID "com.alanmarcero.openzeta"
            PLUGIN_MANUFACTURER_CODE Amrc
            PLUGIN_CODE Ozet
            LV2URI "https://github.com/alanmarcero/openZeta"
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
        target_sources(openZeta PRIVATE ${OPENZETA_PLUGIN_SOURCES})
        target_include_directories(openZeta PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(openZeta PUBLIC
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_VST3_CAN_REPLACE_VST2=0
            JUCE_REPORT_APP_USAGE=0
        )
        openzeta_apply_flags(openZeta)
        target_link_libraries(openZeta
            PRIVATE
                zeta_core
                OpenZetaData
                juce::juce_audio_utils
                juce::juce_audio_processors
                juce::juce_audio_formats
                juce::juce_gui_extra
                $<$<PLATFORM_ID:Linux>:atomic>
            PUBLIC
                juce::juce_recommended_config_flags
        )
        openam_configure_audio_drivers(openZeta)
        openam_attach_low_latency_standalone(openZeta "${CMAKE_CURRENT_SOURCE_DIR}/src/suite/LowLatencyStandaloneApp.cpp")
        openam_add_clap_target(openZeta "com.alanmarcero.openzeta" instrument synthesizer polyphonic stereo)
        openam_sign_macos_bundles(openZeta)
    endif()

    set(OPENZETA_APP_DEFS
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        JUCE_REPORT_APP_USAGE=0
        JUCE_STANDALONE_APPLICATION=1
        JucePlugin_Build_Standalone=0
        JUCE_MODAL_LOOPS_PERMITTED=1
        JucePlugin_Name="openZeta"
        JucePlugin_VersionString="${OPENZETA_VERSION}"
        JucePlugin_IsSynth=1
        JucePlugin_WantsMidiInput=1
        JucePlugin_ProducesMidiOutput=1
        JucePlugin_IsMidiEffect=0
        JucePlugin_EditorRequiresKeyboardFocus=1
    )

    if(OPENZETA_BUILD_SHOT)
        juce_add_console_app(OpenZetaShot PRODUCT_NAME "OpenZetaShot")
        target_sources(OpenZetaShot PRIVATE tools/render_screenshot.cpp ${OPENZETA_PLUGIN_SOURCES})
        target_include_directories(OpenZetaShot PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(OpenZetaShot PRIVATE ${OPENZETA_APP_DEFS})
        openzeta_apply_flags(OpenZetaShot)
        target_link_libraries(OpenZetaShot PRIVATE
            zeta_core
            OpenZetaData
            juce::juce_audio_utils
            juce::juce_audio_processors
            juce::juce_audio_formats
            juce::juce_gui_extra
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags
        )
    endif()

    if(OPENZETA_BUILD_TESTS AND OPENZETA_BUILD_PLUGIN)
        juce_add_console_app(test_zeta_plugin PRODUCT_NAME "test_zeta_plugin")
        target_sources(test_zeta_plugin PRIVATE tests/test_zeta_plugin.cpp ${OPENZETA_PLUGIN_SOURCES})
        target_include_directories(test_zeta_plugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(test_zeta_plugin PRIVATE ${OPENZETA_APP_DEFS})
        openzeta_apply_flags(test_zeta_plugin)
        target_link_libraries(test_zeta_plugin PRIVATE
            zeta_core
            OpenZetaData
            juce::juce_audio_utils
            juce::juce_audio_processors
            juce::juce_audio_formats
            juce::juce_gui_extra
            $<$<PLATFORM_ID:Linux>:atomic>
            juce::juce_recommended_config_flags
        )
        add_test(NAME test_zeta_plugin COMMAND test_zeta_plugin)
    endif()
endif()
