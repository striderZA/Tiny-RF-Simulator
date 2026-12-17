cmake_minimum_required(VERSION 3.20)
project(rf_switch LANGUAGES CXX)

# ---- Engine (DSP) ----
add_library(rf_switch_engine STATIC
    src/rf_switch_engine.cpp
    src/rf_switch_engine_base.cpp
)

target_include_directories(rf_switch_engine
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(rf_switch_engine PUBLIC common simulator::node_graph_engine
                      simulator::touchstone_parser PRIVATE simulator::logging_core)
add_library(simulator::rf_switch_engine ALIAS rf_switch_engine)
