cmake_minimum_required(VERSION 3.20)
project(test_flow LANGUAGES CXX)

add_library(test_flow STATIC
    src/flow_author.cpp
    src/flow_boundary.cpp
    src/flow_cascade_metrics.cpp
    src/flow_metrics.cpp
    src/flow_monte_carlo.cpp
    src/flow_monte_carlo_validate.cpp
    src/flow_params.cpp
    src/flow_sample_math.cpp
    src/flow_sensitivity.cpp
    src/flow_statistics.cpp
    src/flow_statistics_export.cpp
    src/flow_result.cpp
    src/flow_runner.cpp
)
add_library(simulator::test_flow ALIAS test_flow)

target_include_directories(test_flow PUBLIC ${PROJECT_SOURCE_DIR}/include)

# GUI-free by contract: no simulator::app, ImGui, implot, or imnodes. Context-aware
# cascade metrics reuse the UI-free analyzer/receiver/SA engines, which need the
# UI-free editor services and circuit runtime to clone a chain in a scratch registry.
target_link_libraries(test_flow
    PUBLIC
        common
        simulator::node_graph_engine
        simulator::power_meter_engine
    PRIVATE
        simulator::circuit_runtime
        simulator::editor_services
        simulator::network_analyzer_engine
        simulator::spectrum_analyzer_channel_power
        simulator::spectrum_analyzer_engine
        simulator::spectrum_analyzer_harmonics
        simulator::spectrum_analyzer_im3
        simulator::spectrum_analyzer_occupied_bandwidth
        simulator::touchstone_parser
)
set_target_properties(test_flow PROPERTIES FOLDER "Library")
