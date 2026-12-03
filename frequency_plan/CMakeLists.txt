cmake_minimum_required(VERSION 3.20)
project(frequency_plan LANGUAGES CXX)

# ---- Planning engine (UI-free) ----
add_library(frequency_plan STATIC src/frequency_plan.cpp)
add_library(simulator::frequency_plan ALIAS frequency_plan)
target_include_directories(frequency_plan PUBLIC ${PROJECT_SOURCE_DIR}/include)
set_target_properties(frequency_plan PROPERTIES FOLDER "Library")
