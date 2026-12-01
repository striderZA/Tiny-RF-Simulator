# Main `tests` binary plus the two pooled standalone test binaries.
#
# The MinGW-w64 Catch2 registration ceiling that once forced one executable per
# feature no longer reproduces: verified 2026-12-01 on MinGW-w64 GCC 16.2.0, an
# lld-linked and a GNU ld.bfd-linked `tests` binary both register and discover
# every TEST_CASE of the main sources (301 registered cases; an older
# grep-based check counted tag lines, not case names), far above the 227
# ceiling that MINGW_TEST_CASE_FLOOR guarded. Former standalone
# executables are consolidated into two pools:
#
#   test_pool_core - engine and service coverage that does not link simulator::app
#   test_pool_app  - app-linked coverage; it constructs RfSimulatorApp, which
#                    writes the exe-relative app.ini, so every discovered case
#                    runs with RUN_SERIAL (TEST_PROPERTIES)
#
# A few sources stay standalone: the __has_include guards in the agent-API,
# agent-protocol, editor-services-boundary, MCP-bridge, and git-status tests
# pin their target's include/link surface, which pooling would change;
# test_git_status carries its own hanging-git helper target; and
# test_external_project_data shares test_path_containment.cpp under
# TEST_EXTERNAL_PROJECT_DATA_ONLY. Same-name TEST_CASE_METHOD fixtures in
# different pool members were renamed with a per-file suffix (see the
# *_<basename> types).

# Pure-DSP engine libraries shared by the main `tests` binary and the
# test_pool_core pooled binary.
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


set(test_pool_core_SOURCES
    test_attenuator.cpp
    test_digital_step_attenuator.cpp
    test_combiner.cpp
    test_splitter.cpp
    test_issue238_temp_isolation.cpp
    test_node_graph_rewire.cpp
    test_node_layout.cpp
    test_graph_link_policy.cpp
    test_sparam_legacy_key.cpp
    test_amp_file.cpp
    test_ampf_file.cpp
    test_nonlinear_frequency_oip3.cpp
    test_nonlinear_frequency_oip2.cpp
    test_amplifier_ampf.cpp
    test_amplifier_amp_file.cpp
    test_amplifier_intercept_coverage.cpp
    test_component_library_load_status.cpp
    test_rf_switch.cpp
    test_rf_switch_2to1.cpp
    test_sweep_response.cpp
    test_power_meter.cpp
    test_component_params.cpp
    test_tutorial_state.cpp
    test_signal_domain.cpp
    test_signal_generator_noise.cpp
    test_adc_configuration.cpp
    test_pfb_filter_design.cpp
    test_pfb_sampling_ratio.cpp
    test_pfb_channel_view.cpp
    test_pfb_channel_view_tones.cpp
    test_pfb_channel_view_reset.cpp
    test_pfb_channel_view_overview.cpp
    test_pfb_channel_view_layout.cpp
    test_issue87_flow.cpp
    test_issue130_flow_indices.cpp
    test_spectrum_jitter.cpp
    test_spectrum_combined_grid.cpp
    test_spectrum_single_sided.cpp
    test_spectrum_single_sided_views.cpp
    test_spectrum_analyzer_markers.cpp
    test_spectrum_analyzer_marker_session.cpp
    test_spectrum_analyzer_measurement.cpp
    test_spectrum_analyzer_peak_table.cpp
    test_spectrum_analyzer_harmonics.cpp
    test_spectrum_analyzer_im3.cpp
    test_schematic_symbols.cpp
    test_rf_node_body.cpp
    test_rf_node_connectors.cpp
    test_issue117_numeric_correctness.cpp
    test_spectrum_analyzer_snr.cpp
    test_issue239_rbw_vbw_bounds.cpp
    test_issue271_vbw_tone.cpp
    test_flow_boundary.cpp
    test_circuit_runtime.cpp
    test_update_check.cpp
    test_component_swap.cpp
    test_rf_budget.cpp
    test_rf_budget_stage.cpp
    test_rf_budget_cascade.cpp
    test_agent_library_create.cpp
    test_agent_server.cpp
    test_ui_font_model.cpp
)

if(WIN32)
    list(APPEND test_pool_core_SOURCES test_session_state_unicode.cpp)
endif()

add_executable(test_pool_core ${test_pool_core_SOURCES})
target_link_libraries(test_pool_core PRIVATE
    Catch2::Catch2WithMain
    ${TEST_ENGINE_LIBS}
    common
    simulator::adc_engine
    simulator::agent_api
    simulator::amplifier_engine
    simulator::attenuator_engine
    simulator::circuit_runtime
    simulator::combiner_engine
    simulator::digital_step_attenuator_engine
    simulator::editor_services
    simulator::equalizer_engine
    simulator::ideal_filter_engine
    simulator::mixer_engine
    simulator::network_analyzer_engine
    simulator::node_graph_engine
    simulator::node_graph_widget
    simulator::pfb_channelizer_engine
    simulator::power_meter_engine
    simulator::rf_switch_2to1_engine
    simulator::rf_switch_engine
    simulator::signal_generator_engine
    simulator::spectrum_analyzer_engine
    simulator::spectrum_analyzer_harmonics
    simulator::spectrum_analyzer_im3
    simulator::spectrum_analyzer_markers
    simulator::spectrum_analyzer_measurement
    simulator::spectrum_analyzer_peak_table
    simulator::splitter_engine
    simulator::test_flow
    simulator::touchstone_parser
    simulator::tutorial
    simulator::ui_font_model
)

target_compile_definitions(test_pool_core PRIVATE PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

set(test_pool_app_SOURCES
    test_rf_switch_project.cpp
    test_network_analyzer.cpp
    test_power_meter_app.cpp
    test_component_authoring.cpp
    test_extensions.cpp
    test_issue37_pfb_input_removal.cpp
    test_issue70_pfb_reconnect.cpp
    test_issue42_multi_output.cpp
    test_pfb_view_manager.cpp
    test_component_dispatch.cpp
    test_path_containment.cpp
    test_issue48_json_loader.cpp
    test_component_swap_app.cpp
    test_pfb_calculator.cpp
    test_issue79_component_validation.cpp
    test_issue77_save_failure.cpp
    test_issue224_project_temp_links.cpp
    test_issue78_multi_output.cpp
    test_issue80_extension_hardening.cpp
    test_issue45_extension_trust.cpp
    test_issue113_project_load.cpp
    test_project_json.cpp
    test_issue116_collapsed_groups.cpp
    test_issue130_extension_menu_labels.cpp
    test_spectrum_analyzer_levels.cpp
    test_node_hover_snr.cpp
    test_test_flow_widget.cpp
    test_graph_editor_actions.cpp
    test_editor_commands.cpp
    test_editor_history.cpp
    test_receiver_requirements.cpp
    test_receiver_requirements_project.cpp
    test_receiver_requirements_widget.cpp
    test_rf_budget_project.cpp
    test_rf_budget_widget.cpp
    test_receiver_performance_measurements.cpp
    test_issue182_bounded_inputs.cpp
    test_issue174_parameter_keys.cpp
    test_agent_app.cpp
    test_agent_position_read.cpp
    test_agent_project.cpp
    test_ui_font_controller.cpp
)

if(WIN32)
    list(APPEND test_pool_app_SOURCES test_ui_font_startup.cpp)
endif()

if(NOT WIN32)
    list(APPEND test_pool_app_SOURCES test_external_tool_launch.cpp)
endif()

add_executable(test_pool_app ${test_pool_app_SOURCES})
target_link_libraries(test_pool_app PRIVATE
    Catch2::Catch2WithMain
    simulator::agent_protocol
    simulator::amplifier_engine
    simulator::app
    simulator::attenuator_engine
    simulator::combiner_engine
    simulator::core
    simulator::ideal_filter_engine
    simulator::mixer_engine
    simulator::network_analyzer_engine
    simulator::network_analyzer_widget
    simulator::node_graph_engine
    simulator::node_graph_widget
    simulator::rf_switch_2to1_engine
    simulator::rf_switch_engine
    simulator::signal_generator_engine
    simulator::splitter_engine
    simulator::test_flow
    simulator::touchstone_parser
    simulator::ui_font_model
)

target_compile_definitions(test_pool_app PRIVATE PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_include_directories(test_pool_core PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)


# Registers a standalone test executable with the standard per-test boilerplate
# (Catch2 link, PROJECT_SOURCE_DIR compile definition, CTest registration).
function(add_standalone_test NAME)
    cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;ARGS" ${ARGN})
    add_executable(${NAME} ${ARG_SOURCES})
    target_link_libraries(${NAME} PRIVATE ${ARG_LIBS} Catch2::Catch2WithMain)
    target_compile_definitions(${NAME} PRIVATE PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_test(NAME ${NAME} COMMAND ${NAME} ${ARG_ARGS} WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endfunction()

# Separate target shares test_path_containment.cpp under TEST_EXTERNAL_PROJECT_DATA_ONLY so the
# project-data cases compile once per suite while retaining the existing containment suite.
add_standalone_test(test_external_project_data
    SOURCES test_path_containment.cpp
    LIBS simulator::app simulator::touchstone_parser
)
target_compile_definitions(test_external_project_data PRIVATE TEST_EXTERNAL_PROJECT_DATA_ONLY=1)
set_tests_properties(test_external_project_data PROPERTIES RUN_SERIAL TRUE)

# Opt-in M=2048 PFB recompute benchmark (issue #130). Built only on request
# (`--target bench_pfb_large`) and not registered with CTest: a K=64 recompute
# takes seconds, which would dominate the required check.
add_executable(bench_pfb_large EXCLUDE_FROM_ALL bench_pfb_large.cpp)
target_link_libraries(bench_pfb_large PRIVATE
    simulator::pfb_channelizer_engine simulator::node_graph_engine Catch2::Catch2WithMain)

# TRS-18: Open Recent persistence and Close Project save-target safety.
add_standalone_test(test_recent_files_close_project
    SOURCES test_recent_files_close_project.cpp
    LIBS simulator::app
)
set_tests_properties(test_recent_files_close_project PROPERTIES RUN_SERIAL TRUE)

# Standalone, UI-free coverage for the editor-services public build boundary.
add_standalone_test(test_editor_services_boundary
    SOURCES test_editor_services_boundary.cpp
    LIBS simulator::editor_services
)
# Standalone, UI-free agent protocol framing and error-shape contract tests.
add_standalone_test(test_agent_protocol
    SOURCES test_agent_protocol.cpp
    LIBS simulator::agent_protocol
)
# Standalone, UI-free behavioral contract tests for the AgentApi read surface, with the
# private-API include path its sources need.
add_standalone_test(test_agent_api
    SOURCES test_agent_api.cpp
    LIBS simulator::agent_api
)
target_include_directories(test_agent_api PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)
# Standalone UI-free MCP library-authoring coverage: persisted definitions, validation, discovery,
# and circuit placement through the Agent API.
add_standalone_test(test_agent_library_create
    SOURCES test_agent_library_create.cpp
    LIBS simulator::agent_api
)
target_include_directories(test_agent_library_create PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)
# Standalone, UI-free circuit_edit move and editor-space position contracts, with the
# private-API include path its sources need.
add_standalone_test(test_agent_api_moves
    SOURCES test_agent_api_moves.cpp
    LIBS simulator::agent_api
)
target_include_directories(test_agent_api_moves PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)
# Standalone real-loopback coverage for AgentServer transport, authentication,
# UI-thread pumping, modal parking, endpoint ownership, and shutdown.
add_standalone_test(test_agent_server
    SOURCES test_agent_server.cpp
    LIBS simulator::agent_api
)
# Standalone, UI- and simulator-free coverage for both MCP protocol eras.
add_standalone_test(test_mcp_bridge
    SOURCES test_mcp_bridge.cpp
    LIBS simulator::mcp_adapter
)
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


# Standalone app-level agent host coverage: checkpoint lifecycle and trimming
# (newest 20 kept), component auto-layout placement, explicit positions, and
# activity logging (newest 50 kept, "Agent:" prefix). Constructs RfSimulatorApp
# through AgentFixture (ImGuiFixture), so it shares the exe-relative app.ini
# and must run serially.
add_standalone_test(test_agent_app
    SOURCES test_agent_app.cpp
    LIBS simulator::app
)
# Standalone, UI-free contracts for the project_save and project_load tools: path and overwrite
# rules, the unsaved-changes and epoch guards, the test-flow latch, and host outcome mapping.
add_standalone_test(test_agent_api_project
    SOURCES test_agent_api_project.cpp
    LIBS simulator::agent_api
)
target_include_directories(test_agent_api_project PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)

# Standalone, UI-free coverage for the requirements_get and requirements_edit tools: host
# routing, checkpoint and revision behavior, the argument-check order, and invalid data.
add_standalone_test(test_agent_requirements
    SOURCES test_agent_requirements.cpp
    LIBS simulator::agent_api
)
# Standalone, UI-free coverage for the requirements_get and requirements_edit tools: host
# routing, checkpoint and revision behavior, the argument-check order, and invalid data.
target_include_directories(test_agent_requirements PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)

# Standalone, UI-free coverage for the budget_get, budget_cascade, and budget_edit tools: verdict
# encoding, paging and check order, checkpoint and revision behavior, and the protocol size cap.
add_standalone_test(test_agent_budget
    SOURCES test_agent_budget.cpp
    LIBS simulator::agent_api
)
# Standalone, UI-free coverage for the budget_get, budget_cascade, and budget_edit tools: verdict
# encoding, paging and check order, checkpoint and revision behavior, and the protocol size cap.
target_include_directories(test_agent_budget PRIVATE ${CMAKE_SOURCE_DIR}/agent/api/src)

# Standalone app-level project_save and project_load round trips through RfSimulatorApp: real
# .rfsim files, the GUI save and load paths, checkpoint clearing, and reset-on-failure.
add_standalone_test(test_agent_project
    SOURCES test_agent_project.cpp
    LIBS simulator::app
)
# Standalone tests for the active circuit project's Git branch, commit, and working-tree status.
add_standalone_test(test_git_status
    SOURCES test_git_status.cpp
    LIBS simulator::app
)

# The fake Git process gives the status timeout regression a deterministic slow child.
add_executable(test_git_status_hanging_git test_git_status_hanging_git.cpp)
add_dependencies(test_git_status test_git_status_hanging_git)
target_compile_definitions(test_git_status PRIVATE
    GIT_STATUS_HANG_HELPER="$<TARGET_FILE:test_git_status_hanging_git>"
)

include(CTest)
include(Catch)
catch_discover_tests(test_pool_core WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTIES SKIP_RETURN_CODE 4)
catch_discover_tests(test_pool_app WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTIES RUN_SERIAL TRUE SKIP_RETURN_CODE 4)
