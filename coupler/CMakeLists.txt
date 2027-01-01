cmake_minimum_required(VERSION 3.20)
project(coupler LANGUAGES CXX)

# ---- Engine (DSP) ----
add_library(coupler_engine STATIC
    src/coupler_engine.cpp
)

target_include_directories(coupler_engine
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(coupler_engine
    PUBLIC common simulator::node_graph_engine simulator::logging_core)
add_library(simulator::coupler_engine ALIAS coupler_engine)
