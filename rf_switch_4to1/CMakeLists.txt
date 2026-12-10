cmake_minimum_required(VERSION 3.20)
project(rf_switch_4to1 LANGUAGES CXX)

add_library(rf_switch_4to1_engine STATIC src/rf_switch_4to1_engine.cpp)
target_include_directories(rf_switch_4to1_engine PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(rf_switch_4to1_engine PUBLIC common simulator::node_graph_engine
                      simulator::logging_core)
add_library(simulator::rf_switch_4to1_engine ALIAS rf_switch_4to1_engine)
