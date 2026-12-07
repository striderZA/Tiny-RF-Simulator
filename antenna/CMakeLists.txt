cmake_minimum_required(VERSION 3.20)
project(antenna LANGUAGES CXX)

add_library(antenna_engine
    src/antenna_engine.cpp
)

target_include_directories(antenna_engine PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(antenna_engine
    PUBLIC common
    PUBLIC simulator::node_graph_engine
)

add_library(simulator::antenna_engine ALIAS antenna_engine)
