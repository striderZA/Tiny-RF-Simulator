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
    test_bench_adc.cpp
    test_adc_decimation_filter.cpp
    test_adc_decimation_noise.cpp
    test_adc_dynamic_range.cpp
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
    test_s21_profile.cpp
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
    simulator::antenna_engine
    simulator::ideal_filter_engine
    simulator::splitter_engine
    simulator::mixer_engine
    simulator::spectrum_analyzer_engine
    simulator::touchstone_parser
    simulator::adc_engine
    simulator::node_graph_engine
    simulator::coax_cable_engine
    simulator::equalizer_engine
    simulator::s21_profile_engine
    simulator::attenuator_engine
    simulator::combiner_engine
    simulator::pfb_channelizer_engine
)

if(NOT RFSIM_FTLC)
    add_executable(tests ${TEST_SOURCES})

    target_link_libraries(tests PRIVATE
        Catch2::Catch2WithMain
        ${TEST_ENGINE_LIBS}
        simulator::app
        simulator::layout
    )
    target_compile_definitions(tests PRIVATE PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endif()

include(CTest)
if(NOT RFSIM_FTLC)
    include(Catch)
    catch_discover_tests(tests)
endif()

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
# libraries. Naming: a group is named for its subsystem. A name ending `_app` marks the
# app-linked split of a subsystem whose UI-free tests sit in a sibling group (test_editor_app
# beside test_editor_services). App linkage is read from each group's LIBS line, not from its
# name: test_project, test_power_meter, and others link simulator::app with no suffix.
# A group is RUN_SERIAL when any member is: RfSimulatorApp writes the exe-relative app.ini and
# the extension trust store, so app-level groups must not overlap in ctest. The MinGW-w64
# registration ceiling (tests/AGENTS.md) applies per executable; verify each group's count.

# ---------------------------------------------------------------------------
# UI-free engine and model groups
# ---------------------------------------------------------------------------

# TRS-69: stable per-component GUIDs (generation, sanitation gate, fallback).
if(RFSIM_FTLC)
    set(RFSIM_COMPONENT_GUID_LIBS simulator::editor_services common)
else()
    set(RFSIM_COMPONENT_GUID_LIBS simulator::app common)
endif()
add_standalone_test(test_component_guid
    SOURCES test_component_guid.cpp
    LIBS ${RFSIM_COMPONENT_GUID_LIBS}
)

add_standalone_test(test_amplifier
    SOURCES test_amp_file.cpp
            test_ampf_file.cpp
            test_amplifier_amp_file.cpp
            test_amplifier_ampf.cpp
            test_amplifier_ampm.cpp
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
            test_splitter4.cpp
            test_combiner4.cpp
            test_antenna.cpp
            test_rf_switch.cpp
            test_rf_switch_2to1.cpp
            test_rf_switch_1to3.cpp
            test_rf_switch_3to1.cpp
            test_rf_switch_1to4.cpp
            test_rf_switch_4to1.cpp
            test_circulator.cpp
            test_coupler.cpp
            test_phase_shifter.cpp
    LIBS simulator::attenuator_engine simulator::digital_step_attenuator_engine
         simulator::combiner_engine simulator::splitter_engine
         simulator::circulator_engine simulator::coupler_engine
         simulator::phase_shifter_engine
         simulator::antenna_engine
         simulator::rf_switch_engine simulator::rf_switch_2to1_engine
         simulator::rf_switch_1to3_engine simulator::rf_switch_3to1_engine
         simulator::rf_switch_1to4_engine simulator::rf_switch_4to1_engine
         simulator::node_graph_engine
    ARGS --skip-benchmarks
)


# Rewire pass characterization and scaling benchmark (its BENCHMARK cases run in CTest).
add_standalone_test(test_node_graph
    SOURCES test_node_graph_rewire.cpp
            test_node_layout.cpp
            test_graph_link_policy.cpp
            test_graph_link_policy_antenna.cpp
    LIBS simulator::combiner_engine simulator::node_graph_engine common
)

add_standalone_test(test_pfb_channelizer
    SOURCES test_pfb_filter_design.cpp
            test_pfb_coefficient_export.cpp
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
            test_adc_quantization.cpp
            test_adc_spurs_clipping.cpp
            test_amplifier_phase.cpp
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
            test_band_power.cpp
            test_spectrum_analyzer_channel_power.cpp
            test_spectrum_analyzer_occupied_bandwidth.cpp
    LIBS simulator::spectrum_analyzer_markers simulator::spectrum_analyzer_measurement
         simulator::spectrum_analyzer_peak_table simulator::spectrum_analyzer_harmonics
         simulator::spectrum_analyzer_im3 simulator::spectrum_analyzer_channel_power
         simulator::spectrum_analyzer_occupied_bandwidth
)

# UI-free editor services. test_editor_services_boundary checks that no UI include path is
# visible to this executable, so nothing here may link simulator::app.
add_standalone_test(test_editor_services
    SOURCES test_component_library_load_status.cpp
            test_component_params.cpp
            test_component_swap.cpp
            test_update_check.cpp
            test_circuit_runtime.cpp
            test_editor_services_boundary.cpp
    LIBS simulator::editor_services simulator::test_flow simulator::circuit_runtime
         simulator::signal_generator_engine simulator::amplifier_engine
         simulator::adc_engine simulator::pfb_channelizer_engine
         simulator::attenuator_engine simulator::antenna_engine
)
set_target_properties(test_editor_services PROPERTIES FOLDER "Library")

add_standalone_test(test_rf_budget
    SOURCES test_rf_budget.cpp
            test_rf_budget_stage.cpp
            test_rf_budget_cascade.cpp
            test_rf_budget_mismatch.cpp
    LIBS simulator::editor_services
)

# Mismatch-aware 2-port S-parameter cascade math, data loading, and noise tables.
add_standalone_test(test_mismatch_analysis
    SOURCES test_mismatch_analysis.cpp
    LIBS simulator::mismatch_analysis simulator::touchstone_parser
)

# Test Flow (ATP) harness: one-shot boundary, flow-file sweeps and metrics, flow indices.
add_standalone_test(test_flow_harness
    SOURCES test_flow_boundary.cpp
            test_flow_cascade_metrics.cpp
            test_flow_monte_carlo.cpp
            test_flow_monte_carlo_rows.cpp
            test_flow_monte_carlo_schema.cpp
            test_flow_monte_carlo_schema_author.cpp
            test_flow_monte_carlo_runner.cpp
            test_flow_sensitivity.cpp
            test_flow_statistics.cpp
            test_issue87_flow.cpp
            test_issue130_flow_indices.cpp
    LIBS simulator::test_flow simulator::editor_services common
         simulator::signal_generator_engine simulator::amplifier_engine
         simulator::attenuator_engine simulator::adc_engine
         simulator::spectrum_analyzer_engine simulator::pfb_channelizer_engine
         simulator::node_graph_engine
)

# Frequency planning: the UI-free image/half-IF/spur calculations.
add_standalone_test(test_frequency_plan
    SOURCES test_frequency_plan.cpp
    LIBS simulator::frequency_plan
)

# Phase noise: the UI-free L(f) mask, integration, jitter, SNR, and reciprocal mixing.
add_standalone_test(test_phase_noise
    SOURCES test_phase_noise.cpp
            test_phase_noise_mixing.cpp
    LIBS simulator::phase_noise
)

# Filter synthesis: lowpass/highpass/bandpass ladders across all families, order selection, and S2P text.
add_standalone_test(test_filter_synthesis
    SOURCES test_filter_synthesis.cpp
    LIBS simulator::filter_synthesis simulator::touchstone_parser
)

if(NOT RFSIM_FTLC)
    # Frequency Planner panel: a headless frame, the table, and the CSV export.
    add_standalone_test(test_frequency_plan_widget
        SOURCES test_frequency_plan_widget.cpp
                test_phase_noise_widget.cpp
        LIBS simulator::frequency_plan_widget
    )

    # Filter Designer panel: a headless frame, the metrics, the order hint, and the export request.
    add_standalone_test(test_filter_synthesis_widget
        SOURCES test_filter_synthesis_widget.cpp
        LIBS simulator::filter_synthesis_widget
    )

    # Git History panel: the summary table and status line survive later frames,
    # and a project change resets the panel even while it was closed.
    add_standalone_test(test_git_history_widget
        SOURCES test_git_history_widget.cpp
        LIBS simulator::app
    )

    # Git overlay diff model and drawing (TRS-68).
    add_standalone_test(test_git_overlay_model
        SOURCES test_git_overlay_model.cpp
        LIBS simulator::app
    )
    add_standalone_test(test_git_overlay_view
        SOURCES test_git_overlay_view.cpp
        LIBS simulator::app
    )
endif()

# Shared phase-unwrap, group-delay, and flatness math (common/group_delay.h).
add_standalone_test(test_group_delay
    SOURCES test_group_delay.cpp
    LIBS common
)

# Schematic SVG exporter: positions from the snapshot, topological fallback,
# escaping, accents, probes, groups, highlight. UI-free.
add_standalone_test(test_schematic_export
    SOURCES test_schematic_export.cpp
    LIBS simulator::node_graph_engine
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
            test_agent_planning.cpp
    LIBS simulator::agent_api
)
target_include_directories(test_agent_api PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)

if(NOT RFSIM_FTLC)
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
endif()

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

if(WIN32 AND NOT RFSIM_FTLC)
    add_standalone_test(test_session_state_unicode
        SOURCES test_session_state_unicode.cpp
        LIBS common
    )
endif()

add_standalone_test(test_settings_store
    SOURCES test_settings_store.cpp
    LIBS simulator::settings_store
)

if(NOT RFSIM_FTLC)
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
            test_project_container.cpp
            test_viewport_persistence.cpp
            test_project_json.cpp
            test_issue48_json_loader.cpp
            test_issue77_save_failure.cpp
            test_issue224_project_temp_links.cpp
            test_issue78_multi_output.cpp
            test_rf_switch_project.cpp
            test_path_containment.cpp
            test_git_status.cpp
            test_git_history.cpp
    LIBS simulator::app simulator::touchstone_parser
)
target_compile_definitions(test_project PRIVATE
    GIT_STATUS_HANG_HELPER="$<TARGET_FILE:test_git_status_hanging_git>"
)
add_dependencies(test_project test_git_status_hanging_git)
set_tests_properties(test_project PROPERTIES RUN_SERIAL TRUE)

# Node editor: collapsed subcircuit rendering, schematic symbols, RF node chrome, connector hit
# tests, the node-hover SNR row, the probed-antenna readout line, and multi-output pin routing.
add_standalone_test(test_node_editor
    SOURCES test_issue116_collapsed_groups.cpp
            test_schematic_symbols.cpp
            test_rf_node_body.cpp
            test_rf_node_connectors.cpp
            test_rotated_pin_labels.cpp
            test_node_hover_snr.cpp
            test_issue42_multi_output.cpp
    LIBS simulator::app simulator::node_graph_widget
         simulator::signal_generator_engine simulator::antenna_engine
)
set_tests_properties(test_node_editor PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_pfb_channelizer_app
    SOURCES test_issue37_pfb_input_removal.cpp
            test_issue70_pfb_reconnect.cpp
            test_pfb_view_manager.cpp
            test_pfb_calculator.cpp
    LIBS simulator::app
)
set_tests_properties(test_pfb_channelizer_app PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_power_meter
    SOURCES test_power_meter.cpp
            test_power_meter_app.cpp
    LIBS simulator::power_meter_engine simulator::app
)
# test_power_meter_app.cpp constructs RfSimulatorApp, which writes the shared exe-relative app.ini.
set_tests_properties(test_power_meter PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_network_analyzer
    SOURCES test_network_analyzer.cpp
            test_sweep_response.cpp
    LIBS simulator::network_analyzer_engine simulator::network_analyzer_widget
         simulator::signal_generator_engine simulator::attenuator_engine
         simulator::amplifier_engine simulator::mixer_engine
         simulator::splitter_engine simulator::combiner_engine
         simulator::rf_switch_engine simulator::rf_switch_2to1_engine
         simulator::rf_switch_3to1_engine
         simulator::rf_switch_4to1_engine
         simulator::ideal_filter_engine
         simulator::node_graph_engine
         simulator::app
)
set_tests_properties(test_network_analyzer PROPERTIES RUN_SERIAL TRUE)

# S-Parameter Viewer: headless-frame coverage of adding two components, component and
# per-S-parameter visibility toggles, and stable trace identity and colour.
add_standalone_test(test_sparameter_viewer
    SOURCES test_sparameter_viewer.cpp
    LIBS simulator::s_parameter_viewer_widget simulator::amplifier_engine
         simulator::node_graph_engine
)

# App dialog-service wiring for the S-Parameter Viewer's arbitrary-file source.
add_standalone_test(test_sparameter_viewer_app
    SOURCES test_sparameter_viewer_app.cpp
    LIBS simulator::app
)
set_tests_properties(test_sparameter_viewer_app PROPERTIES RUN_SERIAL TRUE)

# Headless-frame coverage of the Spectrum Analyzer level fields (Ref and Min level) and the
# plot legend's stable trace identity.
add_standalone_test(test_spectrum_analyzer_app
    SOURCES test_spectrum_analyzer_levels.cpp
            test_spectrum_analyzer_legend.cpp
    LIBS simulator::app
)

add_standalone_test(test_component_library
    SOURCES test_component_authoring.cpp
            test_component_dispatch.cpp
            test_issue79_component_validation.cpp
            test_issue174_parameter_keys.cpp
            test_filter_library_export.cpp
    LIBS simulator::app
)
# test_component_dispatch.cpp constructs RfSimulatorApp, which writes the shared exe-relative app.ini.
set_tests_properties(test_component_library PROPERTIES RUN_SERIAL TRUE)

# Editor commands, history, graph editor actions, the library part swap, and inspector input bounds.
add_standalone_test(test_editor_app
    SOURCES test_editor_commands.cpp
            test_editor_history.cpp
            test_graph_editor_actions.cpp
            test_component_swap_app.cpp
            test_issue182_bounded_inputs.cpp
    LIBS simulator::app simulator::core
)
set_tests_properties(test_editor_app PROPERTIES RUN_SERIAL TRUE)

# TRS-95: role-specific TX/RX antenna surfaces, drawn in headless ImGui frames.
add_standalone_test(test_antenna_widget
    SOURCES test_antenna_widget.cpp
    LIBS simulator::app simulator::core
)

add_standalone_test(test_s21_profile_widget
    SOURCES test_s21_profile_widget.cpp
    LIBS simulator::app simulator::core
)

add_standalone_test(test_receiver_requirements
    SOURCES test_receiver_requirements.cpp
            test_receiver_requirements_project.cpp
            test_receiver_requirements_widget.cpp
            test_receiver_performance_measurements.cpp
    LIBS simulator::app
    ARGS --skip-benchmarks
)
set_tests_properties(test_receiver_requirements PROPERTIES RUN_SERIAL TRUE)

add_standalone_test(test_rf_budget_app
    SOURCES test_rf_budget_project.cpp
            test_rf_budget_widget.cpp
    LIBS simulator::app
)
set_tests_properties(test_rf_budget_app PROPERTIES RUN_SERIAL TRUE)

# Frequency Planner project section, undo state, and design-report integration.
add_standalone_test(test_frequency_plan_project
    SOURCES test_frequency_plan_project.cpp
    LIBS simulator::app
)
set_tests_properties(test_frequency_plan_project PROPERTIES RUN_SERIAL TRUE)

# Design-review report writer: escaping, NaN/infinity, section presence, CSV, and file output.
add_standalone_test(test_design_report
    SOURCES test_design_report.cpp
    LIBS simulator::app
)

add_standalone_test(test_agent_app
    SOURCES test_agent_app.cpp
            test_agent_app_async_dialog.cpp
            test_agent_position_read.cpp
            test_agent_project.cpp
    LIBS simulator::app
)
set_tests_properties(test_agent_app PROPERTIES RUN_SERIAL TRUE)
target_compile_definitions(test_agent_app PRIVATE APP_BUILD_CONFIG="$<CONFIG>")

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

# UI font picker: UI-free model, controller, and (Windows) the startup restore path.
set(TEST_UI_FONT_SOURCES
    test_ui_font_model.cpp
    test_ui_font_controller.cpp
)
if(WIN32)
    list(APPEND TEST_UI_FONT_SOURCES test_ui_font_startup.cpp)
endif()
add_standalone_test(test_ui_font
    SOURCES ${TEST_UI_FONT_SOURCES}
    LIBS simulator::app simulator::ui_font_model
)

# Test Flow runner panel: the RunFlow() snapshot boundary and the latched restoration failure.
add_standalone_test(test_flow_app
    SOURCES test_test_flow_widget.cpp test_test_flow_results.cpp
    LIBS simulator::app simulator::test_flow
)
set_tests_properties(test_flow_app PROPERTIES RUN_SERIAL TRUE)
endif()
