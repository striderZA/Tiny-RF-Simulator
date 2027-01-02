cmake_minimum_required(VERSION 3.20)

project(app LANGUAGES CXX)

# --------------------------------------------------
# UI-independent circuit runtime library
# --------------------------------------------------
add_library(circuit_runtime STATIC
    src/circuit_runtime.cpp
    src/component_registry.cpp
)
add_library(simulator::circuit_runtime ALIAS circuit_runtime)
target_include_directories(circuit_runtime PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(circuit_runtime
    PUBLIC
        common
        simulator::node_graph_engine
        simulator::logging_core
)

# --------------------------------------------------
# UI-free editor services library
# --------------------------------------------------
add_library(editor_services STATIC
    src/component_clipboard.cpp
    src/editor_commands.cpp
    src/editor_history.cpp
    src/process_capture.cpp
    src/update_check.cpp
    src/component_params.cpp
    src/component_provenance.cpp
    src/graph_editor_actions.cpp
    src/component_type_registry.cpp
    src/component_library.cpp
    src/receiver_requirements.cpp
    src/rf_budget.cpp
    src/rf_budget_stage.cpp
    src/rf_budget_cascade.cpp
    src/rf_budget_mismatch.cpp
    src/receiver_performance_measurement.cpp
    src/output_snr.cpp
    src/frequency_plan_project.cpp
    src/filter_library_export.cpp
)
add_library(simulator::editor_services ALIAS editor_services)
target_include_directories(editor_services PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(editor_services
    PUBLIC
        simulator::circuit_runtime
        simulator::signal_generator_engine
        simulator::amplifier_engine
        simulator::mixer_engine
        simulator::frequency_plan
        simulator::phase_noise
        simulator::filter_synthesis
        simulator::pfb_channelizer_engine
        simulator::spectrum_analyzer_engine
        simulator::splitter_engine
        simulator::adc_engine
        simulator::coax_cable_engine
        simulator::equalizer_engine
        simulator::s21_profile_engine
        simulator::ideal_filter_engine
        simulator::attenuator_engine
        simulator::antenna_engine
        simulator::digital_step_attenuator_engine
        simulator::combiner_engine
        simulator::circulator_engine
        simulator::coupler_engine
        simulator::phase_shifter_engine
        simulator::rf_switch_engine
        simulator::rf_switch_2to1_engine
        simulator::rf_switch_1to3_engine
        simulator::rf_switch_3to1_engine
        simulator::rf_switch_1to4_engine
        simulator::rf_switch_4to1_engine
        simulator::network_analyzer_engine
        simulator::logging_core
        simulator::mismatch_analysis
        simulator::touchstone_parser
        common
)
set_target_properties(editor_services PROPERTIES FOLDER "Library")

if(NOT RFSIM_FTLC)
# --------------------------------------------------
# UI-free font picker rules and platform font enumeration (no ImGui)
# --------------------------------------------------
if(WIN32)
    set(RFSIM_UI_FONT_SYSTEM_SOURCE src/ui_font_system_windows.cpp)
elseif(UNIX AND NOT APPLE)
    find_path(RFSIM_FONTCONFIG_INCLUDE_DIR fontconfig/fontconfig.h)
    find_library(RFSIM_FONTCONFIG_LIBRARY fontconfig)
    if(RFSIM_FONTCONFIG_INCLUDE_DIR AND RFSIM_FONTCONFIG_LIBRARY)
        set(RFSIM_UI_FONT_SYSTEM_SOURCE src/ui_font_system_fontconfig.cpp)
    else()
        message(WARNING "fontconfig headers or library not found: the Settings font list will offer only Default")
        set(RFSIM_UI_FONT_SYSTEM_SOURCE src/ui_font_system_none.cpp)
    endif()
else()
    set(RFSIM_UI_FONT_SYSTEM_SOURCE src/ui_font_system_none.cpp)
endif()
add_library(ui_font_model STATIC
    src/ui_font_model.cpp
    ${RFSIM_UI_FONT_SYSTEM_SOURCE}
)
add_library(simulator::ui_font_model ALIAS ui_font_model)
target_include_directories(ui_font_model PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
if(WIN32)
    target_link_libraries(ui_font_model PUBLIC gdi32 dwrite)
elseif(RFSIM_UI_FONT_SYSTEM_SOURCE STREQUAL "src/ui_font_system_fontconfig.cpp")
    target_include_directories(ui_font_model PRIVATE ${RFSIM_FONTCONFIG_INCLUDE_DIR})
    target_link_libraries(ui_font_model PRIVATE ${RFSIM_FONTCONFIG_LIBRARY})
endif()
set_target_properties(ui_font_model PROPERTIES FOLDER "Library")

# --------------------------------------------------
# App library
# --------------------------------------------------
add_library(app STATIC
    src/app.cpp
    src/design_dependencies.cpp
    src/file_dialog_service.cpp
    src/file_dialog_backend_pfd.cpp
    src/open_url.cpp
    src/git_status.cpp
    src/git_history_model.cpp
    src/git_overlay_model.cpp
    src/git_overlay_view.cpp
    src/git_history_widget.cpp
    src/app_agent_host.cpp
    src/agent_panel_widget.cpp
    src/inspector_panel.cpp
    src/antenna_widget.cpp
    src/library_browser_widget.cpp
    src/component_form_model.cpp
    src/component_form_widget.cpp
    src/extension_manifest.cpp
    src/extension_manager.cpp
    src/extension_trust_store.cpp
    src/external_tool_runner.cpp
    src/pfb_view_manager.cpp
    src/pfb_calculator_widget.cpp
    src/project_serializer.cpp
    src/test_flow_widget.cpp
    src/design_report.cpp
    src/receiver_requirements_widget.cpp
    src/rf_budget_widget.cpp
    src/ui_font_controller.cpp
    src/settings_panel_widget.cpp
)
add_library(simulator::app ALIAS app)

# --------------------------------------------------
# Include directories
# --------------------------------------------------
target_include_directories(app PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PROJECT_SOURCE_DIR}/include
    ${pfd_SOURCE_DIR}
)

# --------------------------------------------------
# Link dependencies
# --------------------------------------------------
target_link_libraries(app
    PUBLIC
        simulator::agent_api
        simulator::circuit_runtime
        simulator::editor_services
        simulator::core
        simulator::ui_tokens
        simulator::signal_generator_widget
        simulator::pfb_channelizer_widget
        simulator::spectrum_analyzer_widget
        simulator::spectrum_analyzer_engine
        simulator::network_analyzer_widget
        simulator::s_parameter_viewer_widget
        simulator::frequency_plan_widget
        simulator::filter_synthesis_widget
        simulator::filter_synthesis
        simulator::node_graph_engine
        simulator::power_meter_engine
        simulator::power_meter_widget
        simulator::node_graph_widget
        simulator::help_widget
        simulator::layout
        simulator::ui_font_model
        simulator::tutorial
        simulator::test_flow
        common
        simulator::settings_store
)
if(WIN32)
    target_link_libraries(app PRIVATE shell32)
endif()

set(app_git_revision_header "${CMAKE_CURRENT_BINARY_DIR}/app_git_revision.h")
add_custom_target(app_git_revision
    COMMAND ${CMAKE_COMMAND} "-DOUTPUT=${app_git_revision_header}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/WriteGitRevision.cmake"
    BYPRODUCTS "${app_git_revision_header}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    VERBATIM
)
add_dependencies(app app_git_revision)
target_include_directories(app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

target_compile_definitions(app PRIVATE
    PROJECT_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    APP_VERSION="${RFSIM_APP_VERSION}"
    APP_BUILD_CONFIG="$<CONFIG>"
)

# IDE organization
set_target_properties(app PROPERTIES FOLDER "Application")
endif()
