cmake_minimum_required(VERSION 3.20)
project(frequency_plan LANGUAGES CXX)

# ---- Planning engine (UI-free) ----
add_library(frequency_plan STATIC src/frequency_plan.cpp)
add_library(simulator::frequency_plan ALIAS frequency_plan)
target_include_directories(frequency_plan PUBLIC ${PROJECT_SOURCE_DIR}/include)
set_target_properties(frequency_plan PROPERTIES FOLDER "Library")

if(NOT RFSIM_FTLC)
    # ---- Utility panel ----
    add_library(frequency_plan_widget STATIC src/frequency_plan_widget.cpp)
    add_library(simulator::frequency_plan_widget ALIAS frequency_plan_widget)
    target_include_directories(frequency_plan_widget PUBLIC ${PROJECT_SOURCE_DIR}/include)
    target_link_libraries(frequency_plan_widget
        PUBLIC
            simulator::frequency_plan
            simulator::phase_noise
            simulator::core
            implot
    )
    set_target_properties(frequency_plan_widget PROPERTIES FOLDER "Widget")
endif()
