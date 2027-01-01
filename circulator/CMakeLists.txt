cmake_minimum_required(VERSION 3.20)
project(circulator LANGUAGES CXX)

# ---- Engine (DSP) ----
add_library(circulator_engine STATIC
    src/circulator_engine.cpp
    src/isolator_engine.cpp
)

target_include_directories(circulator_engine
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(circulator_engine
    PUBLIC common simulator::node_graph_engine simulator::logging_core)
add_library(simulator::circulator_engine ALIAS circulator_engine)
