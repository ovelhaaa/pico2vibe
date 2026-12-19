cmake_minimum_required(VERSION 3.16)

project(univibe_desktop_tools CXX)

enable_testing()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(PICO2VIBE_ENABLE_BOUNDS_CHECK "Enable C++ standard library bounds assertions" OFF)
option(PICO2VIBE_ENABLE_ASAN_UBSAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

function(configure_desktop_tool_target target)
    target_compile_definitions(${target} PRIVATE VIBE_DESKTOP_ANALYSIS=1)
    if(PICO2VIBE_ENABLE_BOUNDS_CHECK)
        if(NOT MSVC)
            target_compile_definitions(${target} PRIVATE _GLIBCXX_ASSERTIONS)
        endif()
    endif()
    if(PICO2VIBE_ENABLE_ASAN_UBSAN)
        if(MSVC)
            message(WARNING "PICO2VIBE_ENABLE_ASAN_UBSAN flags in desktop_tools target GCC/Clang")
        else()
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/src"
        "${CMAKE_CURRENT_LIST_DIR}/../src"
    )
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

add_executable(univibe_cli
    src/main.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(univibe_cli)

add_executable(dsp_validate
    src/analysis_main.cpp
    src/processor.cpp
    src/wav_io.cpp
)

configure_desktop_tool_target(dsp_validate)
add_executable(vst_param_manifest
    src/vst_param_manifest.cpp
)
configure_desktop_tool_target(vst_param_manifest)

function(add_silence_test target)
    add_executable(${target}
        src/silence_test.cpp
        src/processor.cpp
        src/wav_io.cpp
    )
    configure_desktop_tool_target(${target})
endfunction()

add_silence_test(silence_invariant_active)
add_silence_test(silence_invariant_feedback_off)
target_compile_definitions(silence_invariant_feedback_off PRIVATE VIBE_DIAG_DISABLE_FEEDBACK=1)
add_silence_test(silence_invariant_modulation_frozen)
target_compile_definitions(silence_invariant_modulation_frozen PRIVATE VIBE_DIAG_FREEZE_MODULATION=1)

add_test(NAME silence_invariant_active COMMAND silence_invariant_active)
add_test(NAME silence_invariant_feedback_off COMMAND silence_invariant_feedback_off)
add_test(NAME silence_invariant_modulation_frozen COMMAND silence_invariant_modulation_frozen)

add_executable(phase_notch_test
    src/phase_notch_test.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(phase_notch_test)
target_compile_definitions(phase_notch_test PRIVATE VIBE_DIAG_FREEZE_MODULATION=1 VIBE_DIAG_DISABLE_FEEDBACK=1)
add_test(NAME phase_notch_test COMMAND phase_notch_test)

add_executable(block_size_invariance_test
    src/block_size_invariance_test.cpp
)
configure_desktop_tool_target(block_size_invariance_test)
add_test(NAME block_size_invariance_test COMMAND block_size_invariance_test)

add_executable(greybox_stage_test
    src/greybox_stage_test.cpp
)
configure_desktop_tool_target(greybox_stage_test)
add_test(NAME greybox_stage_test COMMAND greybox_stage_test)

add_executable(output_conditioner_test src/output_conditioner_test.cpp)
configure_desktop_tool_target(output_conditioner_test)
add_test(NAME output_conditioner_test COMMAND output_conditioner_test)

add_executable(optical_model_test src/optical_model_test.cpp)
configure_desktop_tool_target(optical_model_test)
add_test(NAME optical_model_test COMMAND optical_model_test)

add_executable(optical_analyze src/optical_analysis.cpp)
configure_desktop_tool_target(optical_analyze)

add_executable(notch_trajectory src/notch_trajectory.cpp)
configure_desktop_tool_target(notch_trajectory)

add_executable(nonlinear_analyze src/nonlinear_analyze.cpp)
configure_desktop_tool_target(nonlinear_analyze)
add_executable(nonlinear_test src/nonlinear_test.cpp)
configure_desktop_tool_target(nonlinear_test)
add_test(NAME nonlinear_test COMMAND nonlinear_test)
add_test(NAME nonlinear_analyzer_self_test COMMAND nonlinear_analyze --self-test)

add_executable(low_latency_analyze src/low_latency_analyze.cpp)
configure_desktop_tool_target(low_latency_analyze)

add_executable(aa_notch_trajectory src/aa_notch_trajectory.cpp)
configure_desktop_tool_target(aa_notch_trajectory)
add_executable(linear_wrapper_response src/linear_wrapper_response.cpp)
configure_desktop_tool_target(linear_wrapper_response)
add_test(NAME low_latency_state_test COMMAND low_latency_analyze "${CMAKE_CURRENT_BINARY_DIR}/low-latency-state" --state-only)
add_executable(low_latency_test src/low_latency_test.cpp)
configure_desktop_tool_target(low_latency_test)
add_test(NAME low_latency_extreme_test COMMAND low_latency_test)

add_executable(quality_silence_history_test src/quality_silence_history_test.cpp)
configure_desktop_tool_target(quality_silence_history_test)
add_test(NAME quality_silence_history_test COMMAND quality_silence_history_test)

add_executable(quality_transition_test src/quality_transition_test.cpp)
configure_desktop_tool_target(quality_transition_test)
add_test(NAME quality_transition_test COMMAND quality_transition_test)

option(PICO2VIBE_ENABLE_TSAN "Enable ThreadSanitizer for portable runtime sync tests" OFF)

add_executable(coherent_param_sync_test src/coherent_param_sync_test.cpp)
configure_desktop_tool_target(coherent_param_sync_test)
find_package(Threads REQUIRED)
target_link_libraries(coherent_param_sync_test PRIVATE Threads::Threads)
if(PICO2VIBE_ENABLE_TSAN)
    if(MSVC)
        message(WARNING "PICO2VIBE_ENABLE_TSAN is not supported on MSVC")
    else()
        target_compile_options(coherent_param_sync_test PRIVATE -fsanitize=thread -g -fno-omit-frame-pointer)
        target_link_options(coherent_param_sync_test PRIVATE -fsanitize=thread)
    endif()
endif()
add_test(NAME coherent_param_sync_test COMMAND coherent_param_sync_test)

add_executable(optical_telemetry_sync_test src/optical_telemetry_sync_test.cpp)
configure_desktop_tool_target(optical_telemetry_sync_test)
target_link_libraries(optical_telemetry_sync_test PRIVATE Threads::Threads)
if(PICO2VIBE_ENABLE_TSAN)
    if(MSVC)
        message(WARNING "PICO2VIBE_ENABLE_TSAN is not supported on MSVC")
    else()
        target_compile_options(optical_telemetry_sync_test PRIVATE -fsanitize=thread -g -fno-omit-frame-pointer)
        target_link_options(optical_telemetry_sync_test PRIVATE -fsanitize=thread)
    endif()
endif()
add_test(NAME optical_telemetry_sync_test COMMAND optical_telemetry_sync_test)

# M5 targets and automated regressions
add_executable(optical_id_tool src/optical_id_tool.cpp)
configure_desktop_tool_target(optical_id_tool)

add_executable(notch_branch_analysis src/notch_branch_analysis.cpp)
configure_desktop_tool_target(notch_branch_analysis)

add_executable(m5_audio_compare
    src/m5_audio_compare.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(m5_audio_compare)

add_executable(greybox_analog_reference_test src/greybox_analog_reference_test.cpp)
configure_desktop_tool_target(greybox_analog_reference_test)
add_test(NAME greybox_analog_reference_test COMMAND greybox_analog_reference_test)

add_executable(notch_branch_tracking_test src/notch_branch_tracking_test.cpp)
configure_desktop_tool_target(notch_branch_tracking_test)
add_test(NAME notch_branch_tracking_test COMMAND notch_branch_tracking_test)

add_executable(factory_analysis_profile_test src/factory_analysis_profile_test.cpp)
configure_desktop_tool_target(factory_analysis_profile_test)
add_test(NAME factory_analysis_profile_test COMMAND factory_analysis_profile_test)

add_executable(reference_processing_test
    src/reference_processing_test.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(reference_processing_test)
add_test(NAME reference_processing_test COMMAND reference_processing_test)

add_executable(studio_compatibility_test src/studio_compatibility_test.cpp)
configure_desktop_tool_target(studio_compatibility_test)
add_test(NAME studio_compatibility_test COMMAND studio_compatibility_test)

add_executable(optical_calibration_bounds_test src/optical_calibration_bounds_test.cpp)
configure_desktop_tool_target(optical_calibration_bounds_test)
add_test(NAME optical_calibration_bounds_test COMMAND optical_calibration_bounds_test)

# M5.1 scientific validation hardening tests
add_executable(audio_analysis_sample_rate_test
    src/audio_analysis_sample_rate_test.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(audio_analysis_sample_rate_test)
add_test(NAME audio_analysis_sample_rate_test COMMAND audio_analysis_sample_rate_test)

add_executable(audio_analysis_bounds_test
    src/audio_analysis_bounds_test.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(audio_analysis_bounds_test)
add_test(NAME audio_analysis_bounds_test COMMAND audio_analysis_bounds_test)

add_executable(calibration_manifest_test src/calibration_manifest_test.cpp)
configure_desktop_tool_target(calibration_manifest_test)
add_test(
    NAME calibration_manifest_test
    COMMAND calibration_manifest_test --manifest "${CMAKE_CURRENT_LIST_DIR}/calibrations/optical_calibrations.json"
)

add_executable(notch_cycle_coverage_test src/notch_cycle_coverage_test.cpp)
configure_desktop_tool_target(notch_cycle_coverage_test)
add_test(NAME notch_cycle_coverage_test COMMAND notch_cycle_coverage_test)

add_executable(notch_tracking_confidence_test src/notch_tracking_confidence_test.cpp)
configure_desktop_tool_target(notch_tracking_confidence_test)
add_test(NAME notch_tracking_confidence_test COMMAND notch_tracking_confidence_test)

add_executable(frozen_modulation_analysis_test src/frozen_modulation_analysis_test.cpp)
configure_desktop_tool_target(frozen_modulation_analysis_test)
add_test(NAME frozen_modulation_analysis_test COMMAND frozen_modulation_analysis_test)

add_executable(spectral_measurement_validation_test
    src/spectral_measurement_validation_test.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(spectral_measurement_validation_test)
add_test(NAME spectral_measurement_validation_test COMMAND spectral_measurement_validation_test)

add_executable(listening_pack_level_match_test
    src/listening_pack_level_match_test.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(listening_pack_level_match_test)
add_test(NAME listening_pack_level_match_test COMMAND listening_pack_level_match_test)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(
        NAME listening_pack_manifest_test
        COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_LIST_DIR}/scripts/test_listening_pack.py" --exe $<TARGET_FILE:m5_audio_compare>
        WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.."
    )

    set(analysis_checks "${CMAKE_CURRENT_LIST_DIR}/scripts/test_analysis_regressions.py")
    add_test(NAME analysis_topology_test
        COMMAND ${Python3_EXECUTABLE} "${analysis_checks}" topology $<TARGET_FILE:dsp_validate>)
    add_test(NAME optical_grid_write_test
        COMMAND ${Python3_EXECUTABLE} "${analysis_checks}" grid $<TARGET_FILE:optical_id_tool>)
    add_test(NAME notch_effective_transfer_test
        COMMAND ${Python3_EXECUTABLE} "${analysis_checks}" notches $<TARGET_FILE:notch_branch_analysis>)
endif()

# M5.2 B_REFIT production equivalence & freeze regression targets
add_executable(production_b_refit_equivalence_test
    src/production_b_refit_equivalence_test.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(production_b_refit_equivalence_test)
add_test(
    NAME production_b_refit_equivalence_test
    COMMAND production_b_refit_equivalence_test --manifest "${CMAKE_CURRENT_LIST_DIR}/../docs/regression/m5-2/golden-reference-manifest.json"
)

add_executable(m5_2_freeze_analyze
    src/m5_2_freeze_analyze.cpp
    src/processor.cpp
    src/wav_io.cpp
)
configure_desktop_tool_target(m5_2_freeze_analyze)

find_program(NODE_EXECUTABLE NAMES node nodejs)
if(NODE_EXECUTABLE)
    add_test(NAME listening_key_test
        COMMAND "${NODE_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/scripts/test_listening_key.cjs")
endif()
