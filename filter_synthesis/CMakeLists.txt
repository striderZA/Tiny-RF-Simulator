cmake_minimum_required(VERSION 3.20)
project(filter_synthesis LANGUAGES CXX)

# ---- Synthesis engine (UI-free) ----
add_library(filter_synthesis STATIC src/filter_synthesis.cpp)
add_library(simulator::filter_synthesis ALIAS filter_synthesis)
target_include_directories(filter_synthesis PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(filter_synthesis PUBLIC common)
set_target_properties(filter_synthesis PROPERTIES FOLDER "Library")
