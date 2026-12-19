juce_add_plugin(Pico2VibePlugin
  VERSION "0.9.0"
  COMPANY_NAME "pico2vibe"
  DESCRIPTION "Optical vibe with chorus and vibrato"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
  PLUGIN_MANUFACTURER_CODE P2vb
  PLUGIN_CODE P2vc
  FORMATS VST3
  PRODUCT_NAME "pico2vibe")

juce_generate_juce_header(Pico2VibePlugin)

target_sources(Pico2VibePlugin
  PRIVATE
    PluginEditor.cpp
    PluginProcessor.cpp
    ui/LumniVibeLookAndFeel.cpp
    ui/OpticalChamberComponent.cpp
    ui/RackPanelComponent.cpp
    ui/RotaryControlComponent.cpp
    ui/StereoMeterComponent.cpp)

target_include_directories(Pico2VibePlugin
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/src)

juce_add_binary_data(LumniVibeAssets
  HEADER_NAME "LumniVibeBinaryData.h"
  NAMESPACE lumnivibe::assets
  SOURCES
    assets/optical_chamber_off.png
    assets/optical_chamber_on.png)

set_target_properties(LumniVibeAssets PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

target_link_libraries(Pico2VibePlugin
  PRIVATE
    LumniVibeAssets
    juce::juce_audio_utils
    juce::juce_dsp
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags)

target_compile_definitions(Pico2VibePlugin
  PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

if(MINGW)
  # Keep MinGW-built Windows x64 VST3 bundles self-contained (no libgcc/libstdc++/libwinpthread DLL deps).
  target_link_options(Pico2VibePlugin_VST3 PRIVATE
    -static-libgcc
    -static-libstdc++
    -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic)
endif()

if(BUILD_TESTING)
  add_executable(Pico2VibePluginTests
    PluginSmokeTest.cpp)

  target_include_directories(Pico2VibePluginTests
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}
      ${CMAKE_CURRENT_BINARY_DIR}/Pico2VibePlugin_artefacts/JuceLibraryCode
      ${JUCE_MODULES_DIR})

  target_link_libraries(Pico2VibePluginTests
    PRIVATE
      Pico2VibePlugin)

  add_test(NAME juce_plugin_smoke_test COMMAND Pico2VibePluginTests)

  function(add_m4_juce_test target_name source_file register_ctest)
    add_executable(${target_name} ${source_file})
    target_include_directories(${target_name}
      PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests
        ${CMAKE_CURRENT_BINARY_DIR}/Pico2VibePlugin_artefacts/JuceLibraryCode
        ${JUCE_MODULES_DIR})
    target_link_libraries(${target_name}
      PRIVATE
        Pico2VibePlugin)
    if(${register_ctest})
      add_test(NAME ${target_name} COMMAND ${target_name})
    endif()
  endfunction()

  add_m4_juce_test(host_sync_invariance_test tests/HostSyncInvarianceTest.cpp ON)
  add_m4_juce_test(host_phase_convergence_test tests/HostPhaseConvergenceTest.cpp ON)
  add_m4_juce_test(host_transport_discontinuity_test tests/HostTransportDiscontinuityTest.cpp ON)
  add_m4_juce_test(preset_transition_test tests/PresetTransitionTest.cpp ON)
  add_m4_juce_test(mono_layout_test tests/MonoLayoutTest.cpp ON)
  add_m4_juce_test(bypass_transition_test tests/BypassTransitionTest.cpp ON)
  add_m4_juce_test(automation_stress_test tests/AutomationStressTest.cpp ON)
  add_m4_juce_test(state_restore_stress_test tests/StateRestoreStressTest.cpp ON)
  add_m4_juce_test(realtime_allocation_test tests/RealtimeAllocationTest.cpp ON)
  add_m4_juce_test(production_calibration_test tests/ProductionCalibrationTest.cpp ON)
  target_include_directories(production_calibration_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
  add_m4_juce_test(optical_telemetry_test tests/OpticalTelemetryTest.cpp ON)
  target_include_directories(optical_telemetry_test PRIVATE ${CMAKE_SOURCE_DIR}/src)
  add_m4_juce_test(optical_telemetry_capture tests/OpticalTelemetryCapture.cpp OFF)
  target_include_directories(optical_telemetry_capture PRIVATE ${CMAKE_SOURCE_DIR}/src)
  add_m4_juce_test(m4_benchmark tests/M4Benchmark.cpp OFF)
endif()
