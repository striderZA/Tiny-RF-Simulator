cmake_minimum_required(VERSION 3.20)

project(rf_simulator_tests LANGUAGES CXX)

set(TEST_SOURCES
    test_main.cpp
    test_node_graph_engine.cpp
    test_touchstone.cpp
    test_adc.cpp
    test_pfb.cpp
    test_pfb_channelizer_widget.cpp
    test_bench_dsp.cpp
    test_bench_groups.cpp
    test_ideal_filter.cpp
    test_component_registry.cpp
    test_component_library.cpp
    test_coax_cable_presets.cpp
    test_coax_cable_engine.cpp
    test_group.cpp
    test_project_file.cpp
    test_amplifier_sparam.cpp
    test_ideal_filter_sparam.cpp
    test_equalizer.cpp
    test_nonlinear_p1db.cpp
    test_amplifier_p1db.cpp
    test_layout_manager.cpp
)

if(WIN32)
    list(APPEND TEST_SOURCES test_session_state.cpp)
endif()

# Pure-DSP engine libraries shared by the main `tests` binary and the
# test_signal_domain group.
set(TEST_ENGINE_LIBS
    common
    simulator::signal_generator_engine
    simulator::amplifier_engine
    simulator::ideal_filter_engine
    simulator::splitter_engine
    simulator::mixer_engine
    simulator::spectrum_analyzer_engine
    simulator::touchstone_parser
    simulator::adc_engine
    simulator::node_graph_engine
    simulator::coax_cable_engine
    simulator::equalizer_engine
    simulator::attenuator_engine
    simulator::combiner_engine
    simulator::pfb_channelizer_engine
)

add_executable(tests ${TEST_SOURCES})

target_link_libraries(tests PRIVATE
    Catch2::Catch2WithMain
    ${TEST_ENGINE_LIBS}
    simulator::app
    simulator::layout
)
target_compile_definitions(tests PRIVATE PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

include(CTest)
include(Catch)
catch_discover_tests(tests)

# Registers a standalone test executable with the standard per-test boilerplate
# (Catch2 link, PROJECT_SOURCE_DIR compile definition, CTest registration).
function(add_standalone_test NAME)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;ARGS" ${ARGN})
    add_executable(${NAME} ${ARG_SOURCES})
    target_link_libraries(${NAME} PRIVATE ${ARG_LIBS} Catch2::Catch2WithMain)
    target_compile_definitions(${NAME} PRIVATE PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_test(NAME ${NAME} COMMAND ${NAME} ${ARG_ARGS} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endfunction()


# Test executables are grouped by subsystem: one executable per group, one ctest entry
# per group, and every Catch2 case keeps its name. A group links the union of its members'
# libraries. Naming:
#   test_<subsystem>          UI-free: links engine and model libraries only, never simulator::app
#   test_<subsystem>_app      links simulator::app (RfSimulatorApp, ImGui, or the app-level panels)
# A group is RUN_SERIAL when any member is: RfSimulatorApp writes the exe-relative app.ini and
# the extension trust store, so app-level groups must not overlap in ctest. The MinGW-w64
# registration ceiling (tests/AGENTS.md) applies per executable; verify each group's count.

# ---------------------------------------------------------------------------
# UI-free engine and model groups
# ---------------------------------------------------------------------------

add_standalone_test(test_amplifier
    SOURCES test_amp_file.cpp
            test_ampf_file.cpp
            test_amplifier_amp_file.cpp
            test_amplifier_ampf.cpp
            test_amplifier_intercept_coverage.cpp
            test_nonlinear_frequency_oip2.cpp
            test_nonlinear_frequency_oip3.cpp
    LIBS simulator::amplifier_engine simulator::node_graph_engine common
)

add_standalone_test(test_passive_components
    SOURCES test_attenuator.cpp
            test_digital_step_attenuator.cpp
            test_combiner.cpp
            test_splitter.cpp
            test_rf_switch.cpp
            test_rf_switch_2to1.cpp
    LIBS simulator::attenuator_engine simulator::digital_step_attenuator_engine
         simulator::combiner_engine simulator::splitter_engine
         simulator::rf_switch_engine simulator::rf_switch_2to1_engine
         simulator::node_graph_engine
    ARGS --skip-benchmarks
)

# Rewire pass characterization and scaling benchmark (its BENCHMARK cases run in CTest).
add_standalone_test(test_node_graph
    SOURCES test_node_graph_rewire.cpp
            test_node_layout.cpp
            test_graph_link_policy.cpp
    LIBS simulator::combiner_engine simulator::node_graph_engine common
)

add_standalone_test(test_pfb_channelizer
    SOURCES test_pfb_filter_design.cpp
            test_pfb_sampling_ratio.cpp
            test_pfb_channel_view.cpp
            test_pfb_channel_view_tones.cpp
            test_pfb_channel_view_reset.cpp
            test_pfb_channel_view_overview.cpp
            test_pfb_channel_view_layout.cpp
    LIBS simulator::pfb_channelizer_engine simulator::node_graph_engine
         simulator::power_meter_engine
)

# Opt-in M=2048 PFB recompute benchmark (issue #130). Built only on request
# (`--target bench_pfb_large`) and not registered with CTest: a K=64 recompute
# takes seconds, which would dominate the required check.
add_executable(bench_pfb_large EXCLUDE_FROM_ALL bench_pfb_large.cpp)
target_link_libraries(bench_pfb_large PRIVATE
    simulator::pfb_channelizer_engine simulator::node_graph_engine Catch2::Catch2WithMain)

# Signal sources and noise, ADC configuration, and the cross-engine numeric regressions.
add_standalone_test(test_signal_domain
    SOURCES test_signal_domain.cpp
            test_signal_generator_noise.cpp
            test_issue117_numeric_correctness.cpp
            test_adc_configuration.cpp
    LIBS ${TEST_ENGINE_LIBS}
)

add_standalone_test(test_spectrum_analyzer
    SOURCES test_spectrum_jitter.cpp
            test_spectrum_combined_grid.cpp
            test_spectrum_single_sided.cpp
            test_spectrum_single_sided_views.cpp
            test_spectrum_analyzer_snr.cpp
            test_issue239_rbw_vbw_bounds.cpp
            test_issue271_vbw_tone.cpp
    LIBS simulator::spectrum_analyzer_engine simulator::mixer_engine
         simulator::signal_generator_engine simulator::node_graph_engine
)

# UI-free analyzer view models: markers, measurement source, peak table, harmonics, and IM3.
add_standalone_test(test_spectrum_analyzer_models
    SOURCES test_spectrum_analyzer_markers.cpp
            test_spectrum_analyzer_marker_session.cpp
            test_spectrum_analyzer_measurement.cpp
            test_spectrum_analyzer_peak_table.cpp
            test_spectrum_analyzer_harmonics.cpp
            test_spectrum_analyzer_im3.cpp
    LIBS simulator::spectrum_analyzer_markers simulator::spectrum_analyzer_measurement
         simulator::spectrum_analyzer_peak_table simulator::spectrum_analyzer_harmonics
         simulator::spectrum_analyzer_im3
)

add_standalone_test(test_rf_budget
    SOURCES test_rf_budget.cpp
            test_rf_budget_stage.cpp
            test_rf_budget_cascade.cpp
    LIBS simulator::editor_services
)

# Test Flow (ATP) harness: one-shot boundary, flow-file sweeps and metrics, flow indices.
add_standalone_test(test_flow_harness
    SOURCES test_flow_boundary.cpp
            test_issue87_flow.cpp
            test_issue130_flow_indices.cpp
    LIBS simulator::test_flow simulator::editor_services common
         simulator::signal_generator_engine simulator::amplifier_engine
         simulator::attenuator_engine simulator::adc_engine
         simulator::pfb_channelizer_engine simulator::node_graph_engine
)

# Agent protocol framing and the MCP bridge (both protocol eras).
add_standalone_test(test_agent_protocol
    SOURCES test_agent_protocol.cpp
            test_mcp_bridge.cpp
    LIBS simulator::agent_protocol simulator::mcp_adapter
)

# UI-free AgentApi contracts and the loopback AgentServer.
add_standalone_test(test_agent_api
    SOURCES test_agent_api.cpp
            test_agent_library_create.cpp
            test_agent_api_moves.cpp
            test_agent_server.cpp
            test_agent_api_project.cpp
            test_agent_requirements.cpp
            test_agent_budget.cpp
    LIBS simulator::agent_api
)
target_include_directories(test_agent_api PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)

# Runs the built bridge as a separate process against an in-process UI-free AgentServer, covering
# packaged discovery, a stateful edit/read round trip, and reconnection after server restart.
add_standalone_test(test_agent_packaged_acceptance
    SOURCES test_agent_packaged_acceptance.cpp
    LIBS simulator::agent_api
)
target_include_directories(test_agent_packaged_acceptance PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)
target_compile_definitions(test_agent_packaged_acceptance PRIVATE
    RFSIM_MCP_EXECUTABLE="$<TARGET_FILE:rf-sim-mcp>"
)
add_dependencies(test_agent_packaged_acceptance rf-sim-mcp)

# Tutorial state (UI-free).
add_standalone_test(test_tutorial_state
    SOURCES test_tutorial_state.cpp
    LIBS simulator::tutorial
)

# Legacy sparam_path fallback for the amplifier, equalizer, and ideal filter.
add_standalone_test(test_sparam_legacy_key
    SOURCES test_sparam_legacy_key.cpp
    LIBS simulator::amplifier_engine simulator::equalizer_engine
         simulator::ideal_filter_engine simulator::signal_generator_engine
         simulator::node_graph_engine
)

# Process temp root (tests/test_temp_paths.h) is private to each test process.
add_standalone_test(test_temp_isolation
    SOURCES test_issue238_temp_isolation.cpp
)

if(WIN32)
    add_standalone_test(test_session_state_unicode
        SOURCES test_session_state_unicode.cpp
        LIBS common
    )
endif()

# ---------------------------------------------------------------------------
# App-linked groups (RfSimulatorApp, ImGui, or app-level panels)
# ---------------------------------------------------------------------------

# The git-status hang helper is a deterministic slow child process for test_git_status.
add_executable(test_git_status_hanging_git test_git_status_hanging_git.cpp)

# Project file load, save, and containment; the Git status of the project directory.
# test_path_containment.cpp carries both the containment cases and the external project data cases.
add_standalone_test(test_project
    SOURCES test_issue113_project_load.cpp
            test_recent_files_close_project.cpp
            test_project_json.cpp
            test_issue48_json_loader.cpp
            test_issue77_save_failure.cpp
            test_issue224_project_temp_links.cpp
            test_issue78_multi_output.cpp
            test_rf_switch_project.cpp
            test_path_containment.cpp
            test_git_status.cpp
    LIBS simulator::app simulator::touchstone_parser
)
target_compile_definitions(test_project PRIVATE
    GIT_STATUS_HANG_HELPER="$<TARGET_FILE:test_git_status_hanging_git>"
)
add_dependencies(test_project test_git_status_hanging_git)
set_tests_properties(test_project PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_power_meter
    SOURCES test_power_meter.cpp
            test_power_meter_app.cpp
    LIBS simulator::power_meter_engine simulator::app
)

# Headless-frame coverage of the Spectrum Analyzer level fields (Ref and Min level).
add_standalone_test(test_spectrum_analyzer_app
    SOURCES test_spectrum_analyzer_levels.cpp
    LIBS simulator::app
)

add_standalone_test(test_rf_budget_app
    SOURCES test_rf_budget_project.cpp
            test_rf_budget_widget.cpp
    LIBS simulator::app
)
set_tests_properties(test_rf_budget_app PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_agent_app
    SOURCES test_agent_app.cpp
            test_agent_position_read.cpp
            test_agent_project.cpp
    LIBS simulator::app
)
set_tests_properties(test_agent_app PROPERTIES RUN_SERIAL TRUE)

# Extension discovery, hardening, trust, and menu labels. External tool launch is POSIX-only.
set(TEST_EXTENSIONS_SOURCES
    test_extensions.cpp
    test_issue80_extension_hardening.cpp
    test_issue45_extension_trust.cpp
    test_issue130_extension_menu_labels.cpp
)
if(NOT WIN32)
    list(APPEND TEST_EXTENSIONS_SOURCES test_external_tool_launch.cpp)
endif()
add_standalone_test(test_extensions
    SOURCES ${TEST_EXTENSIONS_SOURCES}
    LIBS simulator::app simulator::agent_protocol
)
set_tests_properties(test_extensions PROPERTIES RUN_SERIAL TRUE)

# Test Flow runner panel: the RunFlow() snapshot boundary and the latched restoration failure.
add_standalone_test(test_flow_app
    SOURCES test_test_flow_widget.cpp
    LIBS simulator::app simulator::test_flow
)
set_tests_properties(test_flow_app PROPERTIES RUN_SERIAL TRUE)


# Library parts report declared files that fail to load. Standalone for the MinGW-w64
# registration ceiling.
add_standalone_test(test_component_library_load_status
    SOURCES test_component_library_load_status.cpp
    LIBS simulator::editor_services
)

add_standalone_test(test_network_analyzer
    SOURCES test_network_analyzer.cpp
    LIBS simulator::network_analyzer_engine simulator::network_analyzer_widget
         simulator::signal_generator_engine simulator::attenuator_engine
         simulator::amplifier_engine simulator::mixer_engine
         simulator::splitter_engine simulator::combiner_engine
         simulator::rf_switch_engine simulator::rf_switch_2to1_engine
         simulator::ideal_filter_engine
         simulator::node_graph_engine
         simulator::app
)

set_tests_properties(test_network_analyzer PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_sweep_response
    SOURCES test_sweep_response.cpp
    LIBS simulator::network_analyzer_engine
)

# Standalone executable for all new tests added by the component-library authoring UI
# plan (docs/superpowers/plans/2026-07-28-component-library-authoring-ui.md). Kept out
# of the main `tests` binary because this MinGW-w64 toolchain silently drops any
# TEST_CASE registered beyond a ceiling in tests.exe (verified 2026-08-09: 223
# registered of ~460+ in source; earlier docs said ~217). The release.yml Windows
# job guards this floor with `tests.exe --list-tests` count >= 223.
add_standalone_test(test_component_authoring
    SOURCES test_component_authoring.cpp
    LIBS simulator::app
)
# Standalone contract test for serialized component state metadata and array-path normalization.
add_standalone_test(test_component_params
    SOURCES test_component_params.cpp
    LIBS simulator::editor_services simulator::test_flow
)

add_standalone_test(test_issue37_pfb_input_removal
    SOURCES test_issue37_pfb_input_removal.cpp
    LIBS simulator::app
)
add_standalone_test(test_issue70_pfb_reconnect
    SOURCES test_issue70_pfb_reconnect.cpp
    LIBS simulator::app
)

add_standalone_test(test_issue42_multi_output
    SOURCES test_issue42_multi_output.cpp
    LIBS simulator::app
)

# PFB channel window titles keyed by engine id (app-level ImGui frame).
add_standalone_test(test_pfb_view_manager
    SOURCES test_pfb_view_manager.cpp
    LIBS simulator::app
)
set_tests_properties(test_pfb_view_manager PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_component_dispatch
    SOURCES test_component_dispatch.cpp
    LIBS simulator::app
)
# Issue #200 app-level swap side effects: the Network Analyzer and Power Meter pins follow the
# successor, and a PFB keeps its PFB Channels visibility. Constructs RfSimulatorApp, which
# writes the shared exe-relative app.ini, so run it serially.
add_standalone_test(test_component_swap_app
    SOURCES test_component_swap_app.cpp
    LIBS simulator::app
)
set_tests_properties(test_component_swap_app PROPERTIES RUN_SERIAL TRUE)
add_standalone_test(test_pfb_calculator
    SOURCES test_pfb_calculator.cpp
    LIBS simulator::app
)
# Standalone issue #79 coverage: component-library definitions are validated at
# load/upsert and rejected before they reach the insertion UI or engine factory;
# engine deserialization failures roll back; path-bearing parameters get the
# same containment as data_files entries. Kept outside tests.exe for the
# MinGW-w64 registration-ceiling reason above.
add_standalone_test(test_issue79_component_validation
    SOURCES test_issue79_component_validation.cpp
    LIBS simulator::app
)

# Standalone issue #116 coverage: collapsed subcircuit blocks render from a
# cached grid position, links between two different collapsed groups are drawn
# through their boundary pins, and the editor rejects duplicate-input and cyclic
# links. Kept outside tests.exe for the MinGW-w64 registration-ceiling reason
# above.
add_standalone_test(test_issue116_collapsed_groups
    SOURCES test_issue116_collapsed_groups.cpp
    LIBS simulator::app simulator::node_graph_widget
)
# Standalone: schematic symbol geometry. Every glyph stays in the shared 48x32 design box, small
# glyphs keep a 20 px size floor, and Unknown draws its own glyph. Kept outside tests.exe for the
# MinGW-w64 registration ceiling above.
add_standalone_test(test_schematic_symbols
    SOURCES test_schematic_symbols.cpp
    LIBS simulator::node_graph_widget
)
# Standalone: RF node chrome. The body is a filled box inside the node body, the frame is
# stroke-only over a transparent base, and the amber selection cue appears only while selected.
add_standalone_test(test_rf_node_body
    SOURCES test_rf_node_body.cpp
    LIBS simulator::node_graph_widget
)
# Standalone: connectors on the body axis. A headless probe of ImNodes' pin hit-test at each
# connector point (node_graph/AGENTS.md, Local Contracts).
add_standalone_test(test_rf_node_connectors
    SOURCES test_rf_node_connectors.cpp
    LIBS simulator::node_graph_widget
)

# Standalone app-level coverage for the node-hover SNR row: the onNodeHover
# callback carries the registry summary plus the analyzer's strongest-tone SNR
# for the node's first output, and reports "unavailable" when that output has no
# measurable tone. Kept outside tests.exe for the MinGW-w64 registration-ceiling
# reason above.
add_standalone_test(test_node_hover_snr
    SOURCES test_node_hover_snr.cpp
    LIBS simulator::app
)
# Constructs RfSimulatorApp, which writes the shared exe-relative app.ini, so run it serially.
set_tests_properties(test_node_hover_snr PROPERTIES RUN_SERIAL TRUE)

# Standalone, UI-free behavioral coverage for component/topology ownership.
add_standalone_test(test_circuit_runtime
    SOURCES test_circuit_runtime.cpp
    LIBS simulator::circuit_runtime simulator::signal_generator_engine
         simulator::amplifier_engine simulator::adc_engine
         simulator::pfb_channelizer_engine simulator::attenuator_engine
)

# Standalone, UI-free behavioral coverage for app-owned graph editor actions.
add_standalone_test(test_graph_editor_actions
    SOURCES test_graph_editor_actions.cpp
    LIBS simulator::app
)

# Editor command service (UI-free cases) plus app-level cases proving the test
# hooks, loader, and New share its side effects. Constructs RfSimulatorApp, so
# it shares the exe-relative app.ini and must run serially.
add_standalone_test(test_editor_commands
    SOURCES test_editor_commands.cpp
    LIBS simulator::app
)
set_tests_properties(test_editor_commands PROPERTIES RUN_SERIAL TRUE)

# Restore primitives with original ids. UI-free.
add_standalone_test(test_editor_history
    SOURCES test_editor_history.cpp
    LIBS simulator::app
)

# Standalone, UI-free coverage for the editor-services public build boundary.
add_standalone_test(test_editor_services_boundary
    SOURCES test_editor_services_boundary.cpp
    LIBS simulator::editor_services
)
set_target_properties(test_editor_services_boundary PROPERTIES FOLDER "Library")

# Standalone UI-free update check: version comparison and release-JSON parsing,
# the missing-tool message, and the threaded checker with an injected fetcher.
add_standalone_test(test_update_check
    SOURCES test_update_check.cpp
    LIBS simulator::editor_services
)
set_target_properties(test_update_check PROPERTIES FOLDER "Library")

# Standalone, UI-free coverage for the in-place library part swap (issue #200): id and link
# preservation, port/probe/instrument refusals, group and probe remapping, and the PFB link policy.
add_standalone_test(test_component_swap
    SOURCES test_component_swap.cpp
    LIBS simulator::editor_services
)

# Standalone UI-free validator/evaluator and draft-application coverage.
add_standalone_test(test_receiver_requirements
    SOURCES test_receiver_requirements.cpp
    LIBS simulator::app
)
# Standalone app/serializer persistence coverage; kept outside tests.exe for
# the MinGW-w64 registration ceiling.
add_standalone_test(test_receiver_requirements_project
    SOURCES test_receiver_requirements_project.cpp
    LIBS simulator::app
)
set_tests_properties(test_receiver_requirements_project PROPERTIES RUN_SERIAL TRUE)
# Standalone headless-frame coverage for the Receiver budget prediction table: it scrolls
# horizontally in a narrow dock.
add_standalone_test(test_receiver_requirements_widget
    SOURCES test_receiver_requirements_widget.cpp
    LIBS simulator::app
)
# Standalone real-engine coverage for the UI-free receiver measurement engine.
add_standalone_test(test_receiver_performance_measurements
    SOURCES test_receiver_performance_measurements.cpp
    LIBS simulator::app
    ARGS --skip-benchmarks
)

# Standalone issue #182 coverage: utils::inputDouble()/inputFrequency() show and
# keep a value outside their limits, log it once, and clamp only user edits
# (never against the edit's direction); includes the inspector amplifier-gain
# reproduction. Kept outside tests.exe for the MinGW-w64 registration ceiling.
add_standalone_test(test_issue182_bounded_inputs
    SOURCES test_issue182_bounded_inputs.cpp
    LIBS simulator::app simulator::core
)
# Standalone issue #174 compatibility contract for library field keys versus
# engine serialization keys, plus a serialize/deserialize fixed point for every
# registered engine. Kept out of tests.exe for the MinGW registration ceiling.
add_standalone_test(test_issue174_parameter_keys
    SOURCES test_issue174_parameter_keys.cpp
    LIBS simulator::app
)

# The Settings font picker's UI-free rules: monospaced-only, one entry per family, sorted, the
# saved choice falling back to Default when it is not installed, and the platform enumeration.
add_standalone_test(test_ui_font_model
    SOURCES test_ui_font_model.cpp
    LIBS simulator::ui_font_model
)

# The startup restore of a saved UI font: its own ImGui context, no backend, so the first-frame
# size path is covered (the UI test harness starts on Default).
if(WIN32)
    add_standalone_test(test_ui_font_startup
        SOURCES test_ui_font_startup.cpp
        LIBS simulator::app simulator::ui_font_model
    )
endif()

# The Settings font controller: the size debounce, the DPI scale, Default's reset, and (Windows) the
# persisted choice, its migration from a family-only preference, and the visible fallbacks.
add_standalone_test(test_ui_font_controller
    SOURCES test_ui_font_controller.cpp
    LIBS simulator::app simulator::ui_font_model
)