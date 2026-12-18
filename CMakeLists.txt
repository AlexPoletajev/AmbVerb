cmake_minimum_required(VERSION 3.22)

project(AmbVerb VERSION 1.0.0 LANGUAGES C CXX)

if (APPLE)
    enable_language(OBJC)
    enable_language(OBJCXX)
endif()

include(FetchContent)

if (POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(
    JUCE
    URL https://github.com/juce-framework/JUCE/archive/refs/tags/8.0.15.tar.gz
    URL_HASH SHA256=0eafd736286c6e7bb6958d79fce18d42cb654b8e231890d327b7cece379bd156
    TLS_VERIFY TRUE
)

FetchContent_MakeAvailable(JUCE)

set(AMBVERB_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/AmbVerb/Source")
set(AMBVERB_MATRIX_DIR "${CMAKE_CURRENT_SOURCE_DIR}/AmbVerb/RotationMatrices")

option(AMBVERB_STEREO_COMPATIBILITY
    "Expose a stereo bus and encode/decode it around the 16-channel DSP core"
    OFF)
option(AMBVERB_SPATIAL_STEREO
    "Expose stereo I/O around a seventh-order scene with two virtual microphones"
    OFF)
if (AMBVERB_SPATIAL_STEREO AND AMBVERB_STEREO_COMPATIBILITY)
    message(FATAL_ERROR "Choose either Spatial Stereo or the legacy stereo build")
endif()
set(default_workers 0)
if (AMBVERB_SPATIAL_STEREO AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    set(default_workers 2)
endif()
set(AMBVERB_DSP_WORKERS ${default_workers} CACHE STRING "Convolution workers per seventh-order room on macOS (0, 1 or 2)")
set_property(CACHE AMBVERB_DSP_WORKERS PROPERTY STRINGS 0 1 2)
if (NOT AMBVERB_DSP_WORKERS MATCHES "^[0-2]$")
    message(FATAL_ERROR "AMBVERB_DSP_WORKERS must be 0, 1 or 2")
endif()
if (AMBVERB_DSP_WORKERS AND (NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR AMBVERB_STEREO_COMPATIBILITY))
    message(FATAL_ERROR "Convolution workers require the native macOS build")
endif()
set(AMBVERB_DEFAULT_ORDER 3 CACHE STRING "Initial native Ambisonics bus order (1-7)")
if (NOT AMBVERB_DEFAULT_ORDER MATCHES "^[1-7]$")
    message(FATAL_ERROR "AMBVERB_DEFAULT_ORDER must be an integer from 1 to 7")
endif()
# New stereo builds should be usable alongside the original third-order plug-in.
# Preserve explicit overrides and warn about directories carrying old cache values.
if (AMBVERB_SPATIAL_STEREO)
    set(AMBVERB_PRODUCT_NAME "AmbVerb Spatial Stereo")
    set(AMBVERB_BUNDLE_ID "com.alexanderpoletajev.ambverb.spatialstereo")
    set(AMBVERB_PLUGIN_CODE "AvSp")
    set(AMBVERB_DEFAULT_ORDER 7)
elseif (AMBVERB_STEREO_COMPATIBILITY)
    set(AMBVERB_PRODUCT_NAME "AmbVerb Stereo" CACHE STRING "Displayed plug-in product name")
    set(AMBVERB_BUNDLE_ID "com.alexanderpoletajev.ambverb.stereo" CACHE STRING "Plug-in bundle identifier")
    set(AMBVERB_PLUGIN_CODE "AvSt" CACHE STRING "Four-character plug-in code")
    if (AMBVERB_PLUGIN_CODE STREQUAL "S0i0" OR
        AMBVERB_BUNDLE_ID STREQUAL "com.alexanderpoletajev.ambverb" OR
        AMBVERB_PRODUCT_NAME STREQUAL "AmbVerb")
        message(WARNING "Stereo build shares an identifier with native AmbVerb. Use a fresh build directory for side-by-side testing.")
    endif()
else()
    set(AMBVERB_PRODUCT_NAME "AmbVerb" CACHE STRING "Displayed plug-in product name")
    set(AMBVERB_BUNDLE_ID "com.alexanderpoletajev.ambverb" CACHE STRING "Plug-in bundle identifier")
    set(AMBVERB_PLUGIN_CODE "S0i0" CACHE STRING "Four-character plug-in code")
    if (AMBVERB_PLUGIN_CODE STREQUAL "AvSt" OR
        AMBVERB_BUNDLE_ID STREQUAL "com.alexanderpoletajev.ambverb.stereo" OR
        AMBVERB_PRODUCT_NAME STREQUAL "AmbVerb Stereo")
        message(WARNING "Native build shares an identifier with AmbVerb Stereo. Use a fresh build directory for side-by-side testing.")
    endif()
endif()

# Preserve the existing native LV2 identity and keep separately named builds distinct.
if (NOT AMBVERB_PLUGIN_CODE MATCHES "^[A-Za-z0-9][A-Za-z0-9][A-Za-z0-9][A-Za-z0-9]$")
    message(FATAL_ERROR "AMBVERB_PLUGIN_CODE must contain four ASCII letters or digits")
endif()
set(AMBVERB_LV2_URI "https://github.com/AlexPoletajev/AmbVerb")
if (NOT AMBVERB_PLUGIN_CODE STREQUAL "S0i0")
    string(APPEND AMBVERB_LV2_URI "/plugins/${AMBVERB_PLUGIN_CODE}")
endif()
message(STATUS "AmbVerb identity: ${AMBVERB_PRODUCT_NAME} | ${AMBVERB_BUNDLE_ID} | ${AMBVERB_PLUGIN_CODE} | ${AMBVERB_LV2_URI}")

set(AMBVERB_FORMATS VST3 Standalone)

if (APPLE)
    list(APPEND AMBVERB_FORMATS AU)
elseif (UNIX)
    list(APPEND AMBVERB_FORMATS LV2)
endif()

juce_add_binary_data(AmbVerbData
    NAMESPACE BinaryData
    SOURCES
        "${AMBVERB_MATRIX_DIR}/Rxz7_1"
        "${AMBVERB_MATRIX_DIR}/Rxz7_2"
        "${AMBVERB_MATRIX_DIR}/Ryz7_1"
        "${AMBVERB_MATRIX_DIR}/Ryz7_2"
)

juce_add_plugin(AmbVerb
    COMPANY_NAME "Alexander Poletajev"
    BUNDLE_ID "${AMBVERB_BUNDLE_ID}"
    PLUGIN_MANUFACTURER_CODE Manu
    PLUGIN_CODE "${AMBVERB_PLUGIN_CODE}"
    LV2URI "${AMBVERB_LV2_URI}"
    FORMATS ${AMBVERB_FORMATS}
    PRODUCT_NAME "${AMBVERB_PRODUCT_NAME}"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Reverb
)

if (APPLE)
    # A host can link its own JUCE. Keep its C++ globals (in particular
    # String storage) and our copy separate even with default ObjC++
    # visibility. Export only the format entry points from each bundle.
    target_link_options(AmbVerb_VST3 PRIVATE
        "LINKER:-exported_symbol,_bundleEntry"
        "LINKER:-exported_symbol,_bundleExit"
        "LINKER:-exported_symbol,_GetPluginFactory")
    target_link_options(AmbVerb_AU PRIVATE
        "LINKER:-exported_symbol,_$<TARGET_PROPERTY:AmbVerb,JUCE_AU_EXPORT_PREFIX>Factory"
        "LINKER:-exported_symbol,_JuceAUFactory")
endif()

# JUCE checks the bundle before generating moduleinfo.json. A fresh
# non-Xcode build needs another check after the resource is in place.
if (CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
    add_custom_command(TARGET AmbVerb_VST3 POST_BUILD
        COMMAND "${CMAKE_COMMAND}" "-Dsrc=$<TARGET_BUNDLE_DIR:AmbVerb_VST3>"
            -P "${JUCE_CMAKE_UTILS_DIR}/checkBundleSigning.cmake"
        COMMAND /usr/bin/codesign --verify --strict "$<TARGET_BUNDLE_DIR:AmbVerb_VST3>"
        VERBATIM)
endif()

juce_generate_juce_header(AmbVerb)

target_sources(AmbVerb
    PRIVATE
        "${AMBVERB_SOURCE_DIR}/CompilationFlags.h"
        "${AMBVERB_SOURCE_DIR}/PortableDsp.hpp"
        "${AMBVERB_SOURCE_DIR}/EarlyReflections.cpp"
        "${AMBVERB_SOURCE_DIR}/EarlyReflections.hpp"
        "${AMBVERB_SOURCE_DIR}/FeedbackDelayNetwork.cpp"
        "${AMBVERB_SOURCE_DIR}/FeedbackDelayNetwork.hpp"
        "${AMBVERB_SOURCE_DIR}/PluginEditor.cpp"
        "${AMBVERB_SOURCE_DIR}/PluginEditor.h"
        "${AMBVERB_SOURCE_DIR}/PluginLookAndFeel.hpp"
        "${AMBVERB_SOURCE_DIR}/RoomResponse.hpp"
        "${AMBVERB_SOURCE_DIR}/ResponsePlot.hpp"
        "${AMBVERB_SOURCE_DIR}/RoomField.hpp"
        "${AMBVERB_SOURCE_DIR}/ResponseView.hpp"
        "${AMBVERB_SOURCE_DIR}/PluginProcessor.cpp"
        "${AMBVERB_SOURCE_DIR}/PluginProcessor.h"
        "${AMBVERB_SOURCE_DIR}/PartitionedConvolution.hpp"
        "${AMBVERB_SOURCE_DIR}/ReverbEngine.hpp"
)

target_compile_features(AmbVerb PRIVATE cxx_std_17)

target_compile_definitions(AmbVerb
    PUBLIC
        JUCE_WEB_BROWSER=0
        JUCE_USE_CURL=0
        JUCE_VST3_CAN_REPLACE_VST2=0
        AMBVERB_DEFAULT_ORDER=${AMBVERB_DEFAULT_ORDER}
)

if (AMBVERB_SPATIAL_STEREO)
    target_sources(AmbVerb PRIVATE
        "${AMBVERB_SOURCE_DIR}/SpatialScene.hpp"
        "${AMBVERB_SOURCE_DIR}/SpatialStereo.hpp"
        "${AMBVERB_SOURCE_DIR}/SpatialView.hpp")
    target_compile_definitions(AmbVerb PUBLIC AMBVERB_SPATIAL_STEREO=1)
elseif (AMBVERB_STEREO_COMPATIBILITY)
    target_compile_definitions(AmbVerb PUBLIC AMBVERB_STEREO_COMPATIBILITY=1)
endif()

if (AMBVERB_DSP_WORKERS)
    target_compile_definitions(AmbVerb PUBLIC AMBVERB_DSP_WORKERS=${AMBVERB_DSP_WORKERS})
endif()

target_link_libraries(AmbVerb
    PRIVATE
        AmbVerbData
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags
)

function(ambverb_processor_tool target source)
    juce_add_console_app(${target} PRODUCT_NAME "${target}")
    # Use the plug-in's JUCE configuration and already compiled modules. The
    # plug-in exports JUCE_STANDALONE_APPLICATION as a public definition.
    get_target_property(definitions ${target} COMPILE_DEFINITIONS)
    list(REMOVE_ITEM definitions JUCE_STANDALONE_APPLICATION=1)
    set_property(TARGET ${target} PROPERTY COMPILE_DEFINITIONS "${definitions}")
    target_sources(${target} PRIVATE "Tests/${source}")
    target_include_directories(${target} PRIVATE
        "${AMBVERB_SOURCE_DIR}" "$<TARGET_PROPERTY:AmbVerb,INCLUDE_DIRECTORIES>")
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_link_libraries(${target} PRIVATE AmbVerb AmbVerbData)
    add_dependencies(${target} AmbVerb)
endfunction()

if (AMBVERB_STEREO_COMPATIBILITY)
    ambverb_processor_tool(AmbVerbStereoSmoke StereoCompatibilityMain.cpp)
endif()

include(CTest)

if (BUILD_TESTING)
    add_test(
        NAME AmbVerbRotationMatrixData
        COMMAND "${CMAKE_COMMAND}"
            "-DMATRIX_DIR=${AMBVERB_MATRIX_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ValidateRotationMatrices.cmake"
    )

    if (AMBVERB_SPATIAL_STEREO)
        ambverb_processor_tool(AmbVerbProcessorChecks SpatialStereoMain.cpp)
    else()
        ambverb_processor_tool(AmbVerbProcessorChecks ProcessorChecks.cpp)
    endif()
    add_test(NAME AmbVerbProcessor COMMAND AmbVerbProcessorChecks)

    juce_add_console_app(AmbVerbVst3HostTest PRODUCT_NAME "AmbVerb VST3 Host Test")
    target_sources(AmbVerbVst3HostTest PRIVATE Tests/Vst3HostMain.cpp)
    target_compile_features(AmbVerbVst3HostTest PRIVATE cxx_std_17)
    target_compile_definitions(AmbVerbVst3HostTest PRIVATE
        JUCE_PLUGINHOST_VST3=1 JUCE_USE_CURL=0 JUCE_WEB_BROWSER=0)
    target_link_libraries(AmbVerbVst3HostTest PRIVATE juce::juce_audio_processors)
    add_dependencies(AmbVerbVst3HostTest AmbVerb_VST3)
    get_target_property(vst3_path AmbVerb_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
    set(host_order ${AMBVERB_DEFAULT_ORDER})
    if (AMBVERB_SPATIAL_STEREO)
        set(host_order 0)
        target_compile_definitions(AmbVerbVst3HostTest PRIVATE AMBVERB_SPATIAL_STEREO=1)
    elseif (AMBVERB_STEREO_COMPATIBILITY)
        set(host_order 0)
    endif()
    add_test(NAME AmbVerbVst3Host COMMAND AmbVerbVst3HostTest "${vst3_path}" ${host_order})

    juce_add_console_app(AmbVerbPartitionedConvolutionTest
        PRODUCT_NAME "AmbVerb Partitioned Convolution Test"
    )

    target_sources(AmbVerbPartitionedConvolutionTest
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Tests/PartitionedConvolutionMain.cpp"
    )

    target_include_directories(AmbVerbPartitionedConvolutionTest
        PRIVATE
            "${AMBVERB_SOURCE_DIR}"
    )

    target_compile_features(AmbVerbPartitionedConvolutionTest PRIVATE cxx_std_17)

    target_compile_definitions(AmbVerbPartitionedConvolutionTest
        PRIVATE
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
    )

    # This standalone test also exercises worker stalls and teardown in
    # the standard macOS test build, independently of the plug-in setting.
    if (CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        target_compile_definitions(AmbVerbPartitionedConvolutionTest PRIVATE
            AMBVERB_DSP_WORKERS=2 AMBVERB_PARALLEL_TEST=1)
    endif()

    target_link_libraries(AmbVerbPartitionedConvolutionTest
        PRIVATE
            juce::juce_dsp
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_warning_flags
    )

    add_test(
        NAME AmbVerbPartitionedConvolution
        COMMAND AmbVerbPartitionedConvolutionTest
    )

    if (AMBVERB_SPATIAL_STEREO)
        # Native bus benchmarks and reference audio expect HOA or the W/Y fold-down.
        return()
    endif()
    ambverb_processor_tool(AmbVerbDspBenchmark DspBenchmarkMain.cpp)
    set(AMBVERB_BENCHMARK_ARTIFACT_DIR
        "${CMAKE_CURRENT_BINARY_DIR}/DspBenchmark")

    add_custom_target(AmbVerbRunDspBenchmark
        COMMAND "$<TARGET_FILE:AmbVerbDspBenchmark>"
            --json "${AMBVERB_BENCHMARK_ARTIFACT_DIR}/benchmark-$<CONFIG>.json"
        DEPENDS AmbVerbDspBenchmark
        USES_TERMINAL
        COMMENT "Running AmbVerb DSP benchmark"
    )

    if (AMBVERB_STEREO_COMPATIBILITY)
        add_test(NAME AmbVerbStereo COMMAND AmbVerbStereoSmoke)
    else()
        ambverb_processor_tool(AmbVerbAudioRegression AudioRegressionMain.cpp)
        set(AMBVERB_AUDIO_REFERENCE_DIR
            "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ReferenceAudio")
        set(AMBVERB_AUDIO_ARTIFACT_DIR
            "${CMAKE_CURRENT_BINARY_DIR}/AudioRegression")

        add_custom_target(AmbVerbCaptureAudioReference
            COMMAND "$<TARGET_FILE:AmbVerbAudioRegression>"
                --capture "${AMBVERB_AUDIO_REFERENCE_DIR}"
            DEPENDS AmbVerbAudioRegression
            USES_TERMINAL
            COMMENT "Capturing AmbVerb audio regression reference WAV files"
        )

        if (EXISTS "${AMBVERB_AUDIO_REFERENCE_DIR}/manifest.json")
            add_test(
                NAME AmbVerbAudioRegressionTest
                COMMAND AmbVerbAudioRegression
                    --compare "${AMBVERB_AUDIO_REFERENCE_DIR}"
                    --artifacts "${AMBVERB_AUDIO_ARTIFACT_DIR}/current"
            )
        else()
            add_test(
                NAME AmbVerbAudioBaselineCandidate
                COMMAND AmbVerbAudioRegression
                    --capture "${AMBVERB_AUDIO_ARTIFACT_DIR}/baseline-candidate"
            )
        endif()
    endif()
endif()
