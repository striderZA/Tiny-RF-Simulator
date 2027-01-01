cmake_minimum_required(VERSION 3.20)
project(s_parameter_viewer LANGUAGES CXX)

# ---- Trace model (UI-free) ----
add_library(s_parameter_viewer_model STATIC src/s_parameter_viewer_model.cpp
                                            src/s_parameter_viewer_markers.cpp)
add_library(simulator::s_parameter_viewer_model ALIAS s_parameter_viewer_model)
target_include_directories(s_parameter_viewer_model PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(s_parameter_viewer_model PUBLIC simulator::touchstone_parser)
set_target_properties(s_parameter_viewer_model PROPERTIES FOLDER "Library")

if(NOT RFSIM_FTLC)
    # ---- Panel widget ----
    add_library(s_parameter_viewer_widget STATIC src/s_parameter_viewer_widget.cpp)
    add_library(simulator::s_parameter_viewer_widget ALIAS s_parameter_viewer_widget)
    target_include_directories(s_parameter_viewer_widget PUBLIC ${PROJECT_SOURCE_DIR}/include)
    target_link_libraries(s_parameter_viewer_widget
        PUBLIC
            simulator::s_parameter_viewer_model
            simulator::core
            implot
    )
    set_target_properties(s_parameter_viewer_widget PROPERTIES FOLDER "Widget")
endif()
