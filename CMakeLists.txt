cmake_minimum_required(VERSION 3.22)

project(CrayVocalFxStudio VERSION 0.1.0 LANGUAGES C CXX)

option(CRAY_BUILD_PLUGIN "Build the VST3 and the tests that need JUCE" ON)
option(CRAY_BUILD_TESTS "Build the automated tests" ON)
set(CRAY_SANITIZER "" CACHE STRING "Clang/GCC sanitizers for the core tests, e.g. thread or address,undefined")
set(JUCE_DIR "" CACHE PATH "Optional local copy of JUCE 8.0.6. Downloaded if empty")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static runtime: the plugin works on computers without the Visual C++ Redistributable.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(MSVC)
    add_compile_options(/utf-8 /MP)
endif()

if(CRAY_SANITIZER)
    add_compile_options(-fsanitize=${CRAY_SANITIZER} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${CRAY_SANITIZER})
endif()

if(CRAY_BUILD_TESTS)
    enable_testing()
endif()

# ----------------------------------------------------------------------------------------------
# Capture core: standard C++17 only, no JUCE. It builds and tests in seconds.

find_package(Threads REQUIRED)

add_library(cray_core STATIC
    Source/Capture/CaptureEngine.cpp
    Source/Capture/CaptureEngine.h
    Source/Capture/CaptureManager.cpp
    Source/Capture/CaptureManager.h
    Source/Capture/CaptureMetadata.cpp
    Source/Capture/CaptureMetadata.h
    Source/Capture/CaptureStream.h
    Source/Capture/CircularAudioBuffer.cpp
    Source/Capture/CircularAudioBuffer.h
    Source/Capture/LockFree.h
    Source/Capture/TransportTracker.cpp
    Source/Capture/TransportTracker.h
    Source/Storage/RegionStorage.h)

target_include_directories(cray_core PUBLIC Source)
target_link_libraries(cray_core PUBLIC Threads::Threads)

if(MSVC)
    target_compile_options(cray_core PRIVATE /W4 /permissive-)
else()
    target_compile_options(cray_core PRIVATE -Wall -Wextra)
endif()

if(CRAY_BUILD_TESTS)
    add_executable(cray_core_tests
        Tests/TestFramework.h
        Tests/TestFramework.cpp
        Tests/TestHelpers.h
        Tests/CoreMain.cpp
        Tests/CircularBufferTests.cpp
        Tests/TransportTests.cpp
        Tests/CaptureTests.cpp
        Tests/RegionTests.cpp)

    target_link_libraries(cray_core_tests PRIVATE cray_core)

    set(CRAY_CORE_SUITES buffer buffer_full_size transport capture regions)

    # This file replaces operator new to count allocations, and so does ThreadSanitizer. They cannot
    # be linked together; every other configuration runs these tests.
    if(NOT CRAY_SANITIZER MATCHES "thread")
        target_sources(cray_core_tests PRIVATE Tests/RealtimeSafetyTests.cpp)
        list(APPEND CRAY_CORE_SUITES realtime)
    endif()

    foreach(suite IN LISTS CRAY_CORE_SUITES)
        # Ten minutes of audio under a sanitizer needs more memory and time than it is worth.
        if(suite STREQUAL "buffer_full_size" AND CRAY_SANITIZER)
            continue()
        endif()

        add_test(NAME core.${suite} COMMAND cray_core_tests ${suite})
        set_tests_properties(core.${suite} PROPERTIES TIMEOUT 300)
    endforeach()
endif()

if(NOT CRAY_BUILD_PLUGIN)
    return()
endif()

# ----------------------------------------------------------------------------------------------
# JUCE

if(JUCE_DIR)
    add_subdirectory("${JUCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)
else()
    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG        8.0.6
        GIT_SHALLOW    TRUE)
    FetchContent_MakeAvailable(JUCE)
endif()

# ----------------------------------------------------------------------------------------------
# Plugin

set(CRAY_PLUGIN_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Plugin/PluginEditor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Plugin/PluginEditor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Plugin/PluginProcessor.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Plugin/PluginProcessor.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Storage/WavRegionStorage.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/Storage/WavRegionStorage.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/UI/CapturePanel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/UI/CapturePanel.h
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/UI/CrayLookAndFeel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Source/UI/CrayLookAndFeel.h)

set(CRAY_JUCE_DEFINITIONS
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_STRICT_REFCOUNTEDPOINTER=1)

juce_add_plugin(CrayVocalFx
    PRODUCT_NAME "CRAY LDR - VOCAL FX STUDIO"
    COMPANY_NAME "CRAY LDR"
    BUNDLE_ID "com.crayldr.vocalfxstudio"
    PLUGIN_MANUFACTURER_CODE CrLd
    PLUGIN_CODE CrVf
    FORMATS VST3
    VST3_CATEGORIES Fx Tools
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(CrayVocalFx PRIVATE
    ${CRAY_PLUGIN_SOURCES}
    Source/Plugin/PluginEntry.cpp)

target_compile_definitions(CrayVocalFx PUBLIC
    ${CRAY_JUCE_DEFINITIONS}
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(CrayVocalFx
    PRIVATE
        cray_core
        juce::juce_audio_utils
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

# The folder where juce_add_plugin leaves the finished bundle.
set(CRAY_VST3_PATH
    "${CMAKE_CURRENT_BINARY_DIR}/CrayVocalFx_artefacts/$<CONFIG>/VST3/CRAY LDR - VOCAL FX STUDIO.vst3")

# The component keeps JUCE's own install rules out of the distribution folder.
install(DIRECTORY "${CRAY_VST3_PATH}" DESTINATION VST3 COMPONENT CrayVst3)

# ----------------------------------------------------------------------------------------------
# Tests that need JUCE

if(CRAY_BUILD_TESTS)
    juce_add_console_app(cray_plugin_tests PRODUCT_NAME "cray_plugin_tests")

    target_sources(cray_plugin_tests PRIVATE
        ${CRAY_PLUGIN_SOURCES}
        Tests/TestFramework.cpp
        Tests/WindowsFileLock.cpp
        Tests/PluginTests.cpp)

    target_compile_definitions(cray_plugin_tests PRIVATE ${CRAY_JUCE_DEFINITIONS})

    target_link_libraries(cray_plugin_tests PRIVATE
        cray_core
        juce::juce_audio_utils
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

    add_test(NAME plugin.processor COMMAND cray_plugin_tests processor)
    add_test(NAME plugin.storage COMMAND cray_plugin_tests storage)
    add_test(NAME plugin.editor COMMAND cray_plugin_tests editor)
    set_tests_properties(plugin.processor plugin.storage plugin.editor PROPERTIES TIMEOUT 300)
    set_tests_properties(plugin.editor PROPERTIES
        ENVIRONMENT "CRAY_SNAPSHOT_DIR=${CMAKE_CURRENT_BINARY_DIR}/snapshots")

    # Loads the finished .vst3 through a real VST3 host, as a DAW would.
    juce_add_console_app(cray_vst3_host_test PRODUCT_NAME "cray_vst3_host_test")
    target_sources(cray_vst3_host_test PRIVATE Tests/Vst3HostTest.cpp)
    target_compile_definitions(cray_vst3_host_test PRIVATE ${CRAY_JUCE_DEFINITIONS} JUCE_PLUGINHOST_VST3=1)

    target_link_libraries(cray_vst3_host_test PRIVATE
        juce::juce_audio_utils
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

    add_dependencies(cray_vst3_host_test CrayVocalFx_VST3)
    add_test(NAME vst3.host COMMAND cray_vst3_host_test "${CRAY_VST3_PATH}")
    set_tests_properties(vst3.host PROPERTIES TIMEOUT 300)
endif()
