cmake_minimum_required(VERSION 3.20)
project(filter_synthesis LANGUAGES CXX)

# ---- Synthesis engine (UI-free) ----
add_library(filter_synthesis STATIC src/filter_synthesis.cpp)
add_library(simulator::filter_synthesis ALIAS filter_synthesis)
target_include_directories(filter_synthesis PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(filter_synthesis PUBLIC common)
set_target_properties(filter_synthesis PROPERTIES FOLDER "Library")

if(NOT RFSIM_FTLC)
    # ---- Utility panel ----
    add_library(filter_synthesis_widget STATIC src/filter_synthesis_widget.cpp)
    add_library(simulator::filter_synthesis_widget ALIAS filter_synthesis_widget)
    target_include_directories(filter_synthesis_widget PUBLIC ${PROJECT_SOURCE_DIR}/include)
    target_link_libraries(filter_synthesis_widget
        PUBLIC
            simulator::filter_synthesis
            simulator::core
            implot
    )
    set_target_properties(filter_synthesis_widget PROPERTIES FOLDER "Widget")
endif()
