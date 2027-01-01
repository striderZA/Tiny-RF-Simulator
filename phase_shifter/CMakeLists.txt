cmake_minimum_required(VERSION 3.20)
project(phase_shifter LANGUAGES CXX)

# ---- Engine (DSP) ----
add_library(phase_shifter_engine STATIC
    src/phase_shifter_engine.cpp
)

target_include_directories(phase_shifter_engine
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(phase_shifter_engine
    PUBLIC common simulator::node_graph_engine simulator::logging_core)
add_library(simulator::phase_shifter_engine ALIAS phase_shifter_engine)
