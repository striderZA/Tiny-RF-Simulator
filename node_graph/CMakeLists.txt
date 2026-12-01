cmake_minimum_required(VERSION 3.20)
project(node_graph LANGUAGES CXX)

# ---- Engine (pure data) ----
add_library(node_graph_engine STATIC
    src/node_graph_engine.cpp
    src/node_layout.cpp
    src/rewire.cpp
)

target_include_directories(node_graph_engine
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(node_graph_engine PUBLIC common simulator::logging_core)

add_library(simulator::node_graph_engine ALIAS node_graph_engine)

# ---- UI Widget ----
add_library(node_graph_widget STATIC
    src/node_graph_widget.cpp
    src/node_graph_widget_groups.cpp
    src/node_graph_widget_layout.cpp
    src/node_graph_widget_tooltips.cpp
    src/schematic_symbols.cpp
)

target_include_directories(node_graph_widget
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(node_graph_widget
    PUBLIC
        simulator::node_graph_engine
        imnodes
        simulator::core
)

add_library(simulator::node_graph_widget ALIAS node_graph_widget)

# Precompiled header (vendor headers only, see CONTRIBUTING.md "Build speed").
# The TUs of this library need IMGUI_DEFINE_MATH_OPERATORS (previously defined
# at the top of two of them); the macro lives as a PRIVATE compile definition
# so the PCH and every TU compile uniformly with it. It is PRIVATE: nothing
# downstream may inherit it. The in-file defines were removed; this
# definition is the single source.
target_precompile_headers(node_graph_widget PRIVATE
    <imgui.h>
    <imnodes.h>
)
target_compile_definitions(node_graph_widget PRIVATE IMGUI_DEFINE_MATH_OPERATORS)
