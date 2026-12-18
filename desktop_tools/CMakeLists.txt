cmake_minimum_required(VERSION 3.16)

project(univibe_desktop_tools CXX)

enable_testing()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

function(configure_desktop_tool_target target)
    target_compile_definitions(${target} PRIVATE VIBE_DESKTOP_ANALYSIS=1)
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
