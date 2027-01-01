cmake_minimum_required(VERSION 3.20)
project(node_graph LANGUAGES CXX)

# ---- Engine (pure data) ----
add_library(node_graph_engine STATIC
    src/node_graph_engine.cpp
    src/node_layout.cpp
    src/rewire.cpp
    src/schematic_export.cpp
)

target_include_directories(node_graph_engine
    PUBLIC ${PROJECT_SOURCE_DIR}/include
)

target_link_libraries(node_graph_engine PUBLIC common simulator::logging_core simulator::ui_tokens)

add_library(simulator::node_graph_engine ALIAS node_graph_engine)

if(NOT RFSIM_FTLC)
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
endif()
