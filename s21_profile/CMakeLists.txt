cmake_minimum_required(VERSION 3.20)
project(s21_profile LANGUAGES CXX)

add_library(s21_profile_engine STATIC
    src/s21_profile_engine.cpp
)

target_include_directories(s21_profile_engine
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(s21_profile_engine
    PUBLIC common simulator::node_graph_engine simulator::touchstone_parser
)
add_library(simulator::s21_profile_engine ALIAS s21_profile_engine)
